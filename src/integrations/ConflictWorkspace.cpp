#include "SyncController.h"
#include "core/appcontroller.h"
#include "core/cardmodel.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>

namespace {
namespace model=betterflash::model;
constexpr int pageSize=100;
constexpr qint64 maxDraftBytes=16*1024*1024;
static_assert(maxDraftBytes>model::maxSyncBatchBytes);

bool validTarget(const QVariantMap &target)
{
    const QString type=target.value("entity").toString();
    return (type=="card"||type=="deck")&&model::validUuid(target.value("id").toString());
}

qint64 number(const QVariant &value)
{
    return QJsonValue::fromVariant(value).toInteger(-1);
}

bool validVersion(const QVariantMap &version,const QVariantMap &target)
{
    if (!model::validUuid(version.value("deviceId").toString())||number(version.value("seq"))<=0
        ||!model::utcInstant(version.value("createdAt").toString())||!version.contains("record")) return false;
    for (const QString &key : {QStringLiteral("record"),QStringLiteral("lastRecord")}) {
        if (version.value(key).isNull()) continue;
        const QVariantMap record=version.value(key).toMap();
        if (record.value("id")!=target.value("id")) return false;
        if (target.value("entity")=="card" ? !model::cardFromMap(record) : !model::deckFromMap(record)) return false;
    }
    return true;
}

QVariantMap targetFields(const QVariantMap &row)
{
    QVariantMap target{{"entity",row.value("entity")},{"id",row.value("id")}};
    if (number(row.value("seq"))>0) target.insert("seq",row.value("seq"));
    return target;
}
}

QString SyncController::newRecordId() const { return model::uuid(); }

void SyncController::clearWorkspaceRequest()
{
    m_workspaceRequest.clear();
    m_workspacePages.clear();
    m_workspaceKind.clear();
    m_submittedDrafts.clear();
}

void SyncController::loadWorkspace(const QString &status,const QVariantMap &target,const int offset)
{
    if (m_busy) return;
    if ((status!="open"&&status!="resolved")||offset!=0||(!target.isEmpty()&&!validTarget(target))) {
        m_workspaceError="Choose an open or resolved record and refresh the list.";
        emit changed();
        return;
    }
    m_workspaceError.clear();
    m_workspaceRequest={{"status",status},{"offset",0},{"limit",pageSize}};
    if (!target.isEmpty()) m_workspaceRequest.insert("target",targetFields(target));
    synchronize();
}

void SyncController::previewHistory(const QVariantMap &target,const QVariantMap &result)
{
    if (m_busy||!validTarget(target)) return;
    m_workspaceError.clear();
    m_workspaceRequest={{"status","open"},{"offset",0},{"limit",pageSize},
                        {"target",targetFields(target)},{"preview",result}};
    synchronize();
}

void SyncController::submitWorkspace(const QString &kind,const qint64 cursor,const QVariantList &items)
{
    if (m_busy) return;
    if ((kind!="resolve"&&kind!="reopen")||items.isEmpty()||items.size()>100||cursor<0||cursor!=number(m_workspace.value("cursor"))) {
        m_workspaceError="Refresh the conflicts and review your selection before confirming.";
        emit changed();
        return;
    }
    const QVariantMap operation{{"kind",kind},{"cursor",cursor},{"items",items},{"batchId",model::uuid()}};
    if (QJsonDocument::fromVariant(operation).toJson(QJsonDocument::Compact).size()>model::maxSyncBatchBytes) {
        m_workspaceError="The resolution exceeds the sync batch size. Select fewer conflicts or shorten the drafted text.";
        emit changed();
        return;
    }
    if (kind=="resolve") {
        for (const QVariant &entry:items) {
            const QVariantMap item=entry.toMap();
            if (!validTarget(item)) {
                m_workspaceError="A selected record has an invalid identifier. Refresh the list.";
                m_submittedDrafts.clear();
                emit changed();
                return;
            }
            const QString key=item.value("entity").toString()+"/"+item.value("id").toString();
            const QString path=draftPath(key);
            if (!path.isEmpty() && QFileInfo::exists(path) && !readDraft(key).isEmpty())
                m_submittedDrafts.append(path);
        }
    }
    m_workspaceKind=kind;
    m_workspaceError.clear();
    m_workspaceRequest={{"status",kind=="resolve"?"open":"resolved"},{"offset",0},{"limit",pageSize},{"operation",operation}};
    synchronize();
}

void SyncController::receiveWorkspace(const QVariantMap &page)
{
    Q_ASSERT(browsing());
    const auto reject=[this](const QString &reason) {
        fail("SYNC_WORKSPACE",reason+" Refresh the list and review your draft before confirming.");
    };
    const qint64 cursor=number(page.value("cursor")),total=number(page.value("total")),offset=number(page.value("offset"));
    const QVariantList rows=page.value("rows").toList();
    if (offset<0 || offset>model::maxCollectionRecords) {
        reject("The server returned an invalid page offset.");return;
    }
    const qint64 end=offset+rows.size();
    if (cursor<0||total<0||total>model::maxCollectionRecords||offset!=number(m_workspaceRequest.value("offset"))
        ||page.value("status")!=m_workspaceRequest.value("status")||page.value("rows").metaType().id()!=QMetaType::QVariantList
        ||rows.size()>pageSize||end>total||(end<total&&rows.isEmpty())
        ||page.value("hasMore").metaType().id()!=QMetaType::Bool||page.value("hasMore").toBool()!=(end<total)) {
        reject("The server returned inconsistent conflict pagination.");return;
    }
    if (offset==0) {
        const QVariantMap requested=m_workspaceRequest.value("target").toMap();
        const QVariantMap detail=page.value("detail").toMap();
        if (requested.isEmpty()!=detail.isEmpty() || requested.value("entity")!=detail.value("entity")
            || requested.value("id")!=detail.value("id")
            || (requested.contains("seq") && number(requested.value("seq"))!=number(detail.value("seq")))) {
            reject("The selected conflict no longer matches the request.");return;
        }
        if (!m_workspaceRequest.contains("detailOffset")) {
            m_workspacePages=page;
            m_workspacePages.insert("deviceId",m_batch.value("deviceId"));
            m_workspacePages.insert("collectionId",m_collectionId);
        } else {
            QVariantMap prior=m_workspacePages.take("detail").toMap();
            if (cursor!=number(m_workspacePages.value("cursor")) || total!=number(m_workspacePages.value("total"))
                || prior.value("revision")!=detail.value("revision") || targetFields(prior)!=targetFields(detail)) {
                reject("The competing versions changed while loading.");return;
            }
            for (const QString &key:{QStringLiteral("versions"),QStringLiteral("copies")}) {
                QVariantList parts=prior.take(key).toList();
                parts.append(detail.value(key).toList());
                prior.insert(key,parts);
            }
            m_workspacePages.insert("detail",prior);
        }
        if (page.contains("nextDetailOffset")) {
            const qint64 next=number(page.value("nextDetailOffset"));
            const qint64 previous=m_workspaceRequest.value("detailOffset").toLongLong();
            if (next<=previous || next>model::maxCollectionRecords || requested.isEmpty()
                || next-previous!=detail.value("versions").toList().size()+detail.value("copies").toList().size()) {
                reject("The server returned an invalid version page.");return;
            }
            m_workspaceRequest.insert("detailOffset",next);
            m_phase=Phase::Uploading;
            postBatch();
            return;
        }
        m_workspacePages.remove("nextDetailOffset");
        m_workspaceRequest.remove("detailOffset");
    } else if (cursor!=number(m_workspacePages.value("cursor"))||total!=number(m_workspacePages.value("total"))) {
        reject("Conflicts changed while loading the list.");return;
    }
    for (const QVariant &entry:rows) {
        const QVariantMap row=entry.toMap();
        if (!validTarget(row)||number(row.value("seq"))<=0||number(row.value("seq"))>cursor) {
            reject("A conflict row has an invalid identity.");return;
        }
    }
    if (offset>0) {
        QVariantList accumulated=m_workspacePages.take("rows").toList();
        accumulated.append(rows);
        m_workspacePages.insert("rows",accumulated);
    }
    if (end<total) {
        m_workspaceRequest.insert("offset",end);
        m_workspaceRequest.remove("target");
        m_workspaceRequest.remove("preview");
        m_phase=Phase::Uploading;
        postBatch();
        return;
    }
    const QVariantMap detail=m_workspacePages.value("detail").toMap();
    QSet<QString> records;
    bool found=detail.isEmpty();
    const QVariantList allRows=m_workspacePages.value("rows").toList();
    for (const QVariant &entry:allRows) {
        const QVariantMap row=entry.toMap();
        const QString key=row.value("entity").toString()+"/"+row.value("id").toString()
            +(page.value("status")=="resolved" ? "/"+row.value("seq").toString() : QString());
        if (records.contains(key) || row.value("revision").toString().size()!=64) {
            reject("The conflict list contains a duplicate or invalid revision.");return;
        }
        records.insert(key);
        if (targetFields(row)==targetFields(detail) && row.value("revision")==detail.value("revision")) found=true;
    }
    if (!found) {reject("The conflict detail does not match the list.");return;}
    if (!detail.isEmpty()) {
        const QVariantList versions=detail.value("versions").toList();
        if (!validTarget(detail)||versions.isEmpty()) {reject("The selected conflict has no valid versions.");return;}
        for (const QVariant &version:versions)
            if (!validVersion(version.toMap(),detail)) {reject("The server returned an invalid version.");return;}
        if (!detail.value("ancestor").isNull()&&!validVersion(detail.value("ancestor").toMap(),detail)) {
            reject("The common ancestor is invalid.");return;
        }
    }
    m_workspacePages.insert("hasMore",false);
    m_workspace=std::move(m_workspacePages);
    resetPending();
    m_syncOutcome=m_conflictPaused?"conflicts":"idle";
    m_status.clear();
    scheduleConflictCheck(300000);
    scheduleAutoSync(300000);
    emit changed();
}

QString SyncController::draftDirectory() const
{
    const QString collection=m_workspace.value("collectionId").toString();
    if (!model::validUuid(collection)) return {};
    return QFileInfo(m_app->storagePath()).absoluteDir().filePath("resolution-drafts/"+collection);
}

QString SyncController::draftPath(const QString &key) const
{
    const QString path=draftDirectory();
    if (path.isEmpty()||key.isEmpty()) return {};
    return QDir(path).filePath(QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(),QCryptographicHash::Sha256).toHex())+".json");
}

bool SyncController::draftFailure(const QString &message)
{
    m_draftError=message;
    emit draftChanged();
    return false;
}

QVariantMap SyncController::readDraft(const QString &key)
{
    const QString path=draftPath(key);
    if (path.isEmpty()) return {};
    QFile file(path);
    if (!file.exists()) return {};
    if (QFileInfo(file).isSymLink()||!file.open(QIODevice::ReadOnly)) {
        (void)draftFailure("Cannot open local draft "+path+": "+file.errorString()+". Check file access.");
        return {};
    }
    QJsonParseError error;
    const QJsonDocument doc=QJsonDocument::fromJson(file.read(maxDraftBytes+1),&error);
    if (file.size()>maxDraftBytes||!doc.isObject()||doc.object().value("key").toString()!=key||!doc.object().value("draft").isObject()) {
        (void)draftFailure("Invalid local draft "+path+". Preserve the file before resetting it. "+error.errorString());
        return {};
    }
    return doc.object().value("draft").toObject().toVariantMap();
}

bool SyncController::saveDraft(const QString &key,const QVariantMap &draft)
{
    const QString path=draftPath(key);
    if (path.isEmpty()) return draftFailure("Open the collection's conflict browser before saving a draft.");
    if (m_submittedDrafts.contains(path)) return draftFailure("Wait for the current resolution to finish before changing its draft.");
    if (draft.isEmpty()) {
        QFile file(path);
        if (file.exists()&&!file.remove()) return draftFailure("Cannot remove draft "+path+": "+file.errorString());
    } else {
        if (QFileInfo::exists(path) && readDraft(key).isEmpty()) return false;
        const auto bytes=QJsonDocument::fromVariant(QVariantMap{{"key",key},{"draft",draft}}).toJson(QJsonDocument::Compact);
        if (bytes.size()>maxDraftBytes) return draftFailure("Draft exceeds 16 MiB. Shorten the text before leaving this resolution.");
        if (QFileInfo(draftDirectory()).isSymLink() || !QDir().mkpath(draftDirectory())
            || !QFile::setPermissions(draftDirectory(),QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner))
            return draftFailure("Cannot create "+draftDirectory()+". Check available storage and permissions.");
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly)||!file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)
            ||file.write(bytes)!=bytes.size()||!file.commit())
            return draftFailure("Cannot save local draft "+path+": "+file.errorString()+". Check available storage and permissions.");
    }
    m_draftError.clear();
    emit draftChanged();
    return true;
}

bool SyncController::restartDrafts()
{
    if (!m_submittedDrafts.isEmpty()) return draftFailure("Wait for the current resolution to finish before resetting drafts.");
    const QString path=draftDirectory();
    if (path.isEmpty()) return draftFailure("Open a collection before restarting its resolution session.");
    const QDir dir(path);
    if (QFileInfo(path).isSymLink()) return draftFailure("Cannot reset a linked draft directory: "+path);
    for (const QString &name:dir.entryList({"*.json"},QDir::Files|QDir::NoSymLinks)) {
        QFile file(dir.filePath(name));
        if (!file.remove()) return draftFailure("Cannot remove "+file.fileName()+": "+file.errorString());
    }
    m_draftError.clear();
    emit draftChanged();
    return true;
}
