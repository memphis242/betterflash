#include "core/DiagnosticLog.h"
#include "SyncController.h"
#include "MediaStore.h"
#include "core/appcontroller.h"
#include "core/mediabackup.h"
#include "core/syncprotocol.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSet>
#include <QRegularExpression>
#include <QtConcurrent>
#include <cassert>
#include <cmath>
#include <optional>

namespace {
inline constexpr qsizetype maxSyncImages = 64;
inline constexpr qint64 maxResponseBytes = 32 * 1024 * 1024;
static_assert(betterflash::model::maxMediaBytes >= betterflash::model::maxImageBytes);

qint64 reviewClockOffset(const QVariant &sample, const qint64 sent, const qint64 received, const qint64 elapsed) {
    constexpr qint64 maximumOffset = 24 * 60 * 60 * 1000;
    const qint64 server = QJsonValue::fromVariant(sample).toInteger(-1);
    // Ignore slow samples, wall-clock jumps during the request and network jitter.
    if (server <= 0 || elapsed > 5000 || qAbs(received - sent - elapsed) > 250) return 0;
    const qint64 midpoint = sent + elapsed / 2;
    if (server < midpoint - maximumOffset || server > midpoint + maximumOffset) return 0;
    const qint64 offset = server - midpoint;
    return qAbs(offset) > qMax<qint64>(1000, elapsed / 2) ? offset : 0;
}

QString recovery(const int status, const QByteArray &body, const QString &fallback) {
    const QString code = QJsonDocument::fromJson(body.left(16384)).object()
        .value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString();
    if (code == QStringLiteral("NEWER_PROPOSAL"))
        return QStringLiteral("This record changed after the displayed versions. Refresh the conflict and keep the latest changes or recover a separate copy.");
    if (code == QStringLiteral("CONFLICT_CHANGED"))
        return QStringLiteral("The master ledger changed. Refresh the conflict list before deciding.");
    if (code == QStringLiteral("STORAGE_FULL"))
        return QStringLiteral("Server storage is full. Free space on the server and retry. Keep your local collection.");
    if (code == QStringLiteral("STORAGE_QUOTA"))
        return QStringLiteral("The account reached its storage limit. Ask the administrator to raise the database or attachment limit, then retry.");
    if (code == QStringLiteral("DESTINATION_NOT_EMPTY"))
        return QStringLiteral("The destination received other changes. Choose an empty account for this collection.");
    if (code == QStringLiteral("COLLECTION_MISMATCH"))
        return QStringLiteral("This account has a different collection. Restore the original account or server backup before syncing.");
    switch (status) {
    case 0: return QStringLiteral("Cannot reach the sync service. Check the VPN, server address and TLS certificate, then retry.");
    case 429:
    case 503: return QStringLiteral("Sync is temporarily unavailable. Wait a few seconds and retry. If this persists, check server readiness and logs.");
    case 507: return QStringLiteral("Server storage is full. Free space on the server and retry. Keep your local collection.");
    case 500: return QStringLiteral("The server could not finish this operation. Check the request ID in Details against the server log before retrying.");
    case 426: return QStringLiteral("Upgrade the sync server and all devices to compatible versions before retrying.");
    default: return fallback;
    }
}

QString normalizedEndpoint(const QString &endpoint) {
    const QString value = endpoint.trimmed();
    if (value.isEmpty()) return {};
    QUrl url(value);
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty()
        || url.hasQuery() || url.hasFragment()) return {};
    const bool local = url.host() == QStringLiteral("127.0.0.1") || url.host() == QStringLiteral("localhost");
    if (url.scheme() != QStringLiteral("https") && !(local && url.scheme() == QStringLiteral("http"))) return {};
    QString path = url.path();
    while (path.endsWith(QLatin1Char('/'))) path.chop(1);
    if (!path.endsWith(QStringLiteral("/v1/sync"))) path += QStringLiteral("/v1/sync");
    url.setPath(path);
    return url.toString();
}

QString lastSyncKey(const QString &endpoint) {
    const QByteArray scope = QCryptographicHash::hash(endpoint.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("sync/lastSyncByEndpoint/") + QString::fromLatin1(scope);
}

QString scopedSyncKey(const QString &endpoint, const QString &name) {
    const QByteArray scope = QCryptographicHash::hash(endpoint.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("sync/") + name + QLatin1Char('/') + QString::fromLatin1(scope);
}

bool transientFailure(const int status, const QNetworkReply::NetworkError error) {
    if (status == 429 || status == 502 || status == 503 || status == 504) return true;
    if (status != 0) return false;
    switch (error) {
    case QNetworkReply::ConnectionRefusedError:
    case QNetworkReply::RemoteHostClosedError:
    case QNetworkReply::HostNotFoundError:
    case QNetworkReply::TimeoutError:
    case QNetworkReply::TemporaryNetworkFailureError:
    case QNetworkReply::NetworkSessionFailedError:
        return true;
    default:
        return false;
    }
}

std::optional<qint64> responseCount(const QVariant &value, const qint64 fallback = 0) {
    if (!value.isValid()) return fallback;
    switch (value.metaType().id()) {
    case QMetaType::Int: case QMetaType::UInt: case QMetaType::LongLong:
    case QMetaType::ULongLong: case QMetaType::Double: break;
    default: return std::nullopt;
    }
    const double count = value.toDouble();
    if (!std::isfinite(count) || count < 0 || count > 1000000000 || std::floor(count) != count) return std::nullopt;
    return static_cast<qint64>(count);
}

bool validReview(const QVariantMap &response, const QVariantMap &request) {
    const QVariantMap page=response.value("conflictReview").toMap();
    const QString status=request.value("status").toString();
    const auto count=responseCount(response.value("conflictSummary").toMap().value(status),-1);
    const auto offset=responseCount(page.value("offset"),-1);
    const qint64 cursor=response.value("cursor").toLongLong();
    const auto position=[](const QVariant &value) {
        return QJsonValue::fromVariant(value).toInteger(-1);
    };
    const QVariantMap target=request.value("target").toMap();
    if (!count || *count<0 || !offset || *offset<0 || *offset>qMax<qint64>(0,*count-1)
        || (target.isEmpty()&&*offset!=qMin(request.value("offset").toLongLong(),qMax<qint64>(0,*count-1)))
        || (!target.isEmpty()&&(target.value("entity")!=page.value("entity")||target.value("id")!=page.value("id")))
        || page.value("status").toString()!=status || position(page.value("cursor"))!=cursor) return false;
    if (!*count) return !page.contains("seq");
    const QString entity=page.value("entity").toString();
    const QString id=page.value("id").toString();
    const qint64 seq=position(page.value("seq"));
    if ((entity!="deck" && entity!="card") || !betterflash::model::validUuid(id) || seq<=0 || seq>cursor) return false;
    for (const QString &side:{QStringLiteral("earlier"),QStringLiteral("incoming")}) {
        const QVariantMap version=page.value(side).toMap();
        const qint64 versionSeq=position(version.value("seq"));
        if (versionSeq<=0 || (side=="earlier" ? versionSeq>=seq : versionSeq!=seq)
            || !betterflash::model::validUuid(version.value("deviceId").toString())
            || !betterflash::model::utcInstant(version.value("createdAt").toString()) || !version.contains("record")) return false;
        if (version.value("record").isNull()) continue;
        const QVariantMap record=version.value("record").toMap();
        if (record.value("id").toString()!=id || (entity=="card" ? !betterflash::model::cardFromMap(record)
                                                               : !betterflash::model::deckFromMap(record))) return false;
    }
    if (status=="resolved") {
        const QString choice=page.value("choice").toString();
        const bool copy=choice=="earlier" || choice=="incoming";
        if (!copy && choice!="workspace" && choice!="keep" && choice!="use-earlier" && choice!="use-incoming"
            && choice!="merge-earlier" && choice!="merge-incoming") return false;
        if (copy && !betterflash::model::validUuid(page.value("copyId").toString())) return false;
        if (!betterflash::model::utcInstant(page.value("decidedAt").toString())) return false;
    }
    return true;
}

std::expected<QStringList, QString> mediaReferences(const QVariantList &events, const bool wrapped) {
    QList<struct betterflash::model::Card> cards;
    for (const QVariant &value : events) {
        const QVariantMap event = wrapped ? value.toMap().value(QStringLiteral("event")).toMap() : value.toMap();
        const QString type = event.value(QStringLiteral("type")).toString();
        const QVariantMap payload = event.value(QStringLiteral("payload")).toMap();
        QVariantList records;
        if (type == QStringLiteral("card.upsert")) records.append(payload.value(QStringLiteral("card")));
        else if (type == QStringLiteral("history.apply")) {
            for (const QVariant &entry : payload.value(QStringLiteral("changes")).toList()) {
                const QVariantMap change = entry.toMap();
                if (change.value(QStringLiteral("entity")) == QStringLiteral("card")
                    && change.value(QStringLiteral("after")).metaType().id() == QMetaType::QVariantMap)
                    records.append(change.value(QStringLiteral("after")));
            }
        }
        for (const QVariant &record : records) {
            const auto card = betterflash::model::cardFromMap(record.toMap());
            if (!card) return std::unexpected(card.error());
            cards.append(*card);
        }
    }
    const auto names = betterflash::model::mediaReferences(cards);
    if (!names) return std::unexpected(names.error());
    if (names->size() > maxSyncImages)
        return std::unexpected(QStringLiteral("A sync page references more than 64 images. Shorten the affected card or update the server."));
    return names;
}
}
SyncController::SyncController(AppController *app, const QString &mediaDirectory, QObject *parent)
    : QObject(parent), m_app(app), m_mediaDirectory(mediaDirectory) {
    Q_ASSERT(m_app);
    m_endpoint = m_settings.value(QStringLiteral("sync/endpoint")).toString();
    m_requireManualSync = m_settings.value(preferenceKey(QStringLiteral("resetNeedsManual")), false).toBool();
    m_lastSync = m_settings.value(lastSyncKey(m_endpoint)).toString();
    m_alwaysManual = m_settings.value(preferenceKey(QStringLiteral("alwaysManual")),
        !m_settings.value(QStringLiteral("sync/automatic"),true).toBool()).toBool();
    m_autoReady = m_settings.value(stateKey(QStringLiteral("automaticReady")), false).toBool();
    m_conflictPaused = m_settings.value(stateKey(QStringLiteral("conflictPaused")), false).toBool();
    m_localResolutionPending = m_settings.value(stateKey(QStringLiteral("localResolutionPending")), false).toBool();
    m_pollCollectionId = m_settings.value(stateKey(QStringLiteral("collectionId"))).toString();
    m_openConflictCount = m_settings.value(stateKey(QStringLiteral("openConflicts")), 0).toLongLong();
    m_autoSyncTimer.setSingleShot(true);
    connect(&m_autoSyncTimer, &QTimer::timeout, this, [this] {
        if (!autoSync() || m_conflictPaused || m_automaticFailure || QGuiApplication::applicationState() != Qt::ApplicationActive) return;
        if (m_busy || !m_review.isEmpty() || !hasToken() || normalizedEndpoint(m_endpoint).isEmpty()) {
            scheduleAutoSync(60000);
            return;
        }
        m_startingAutomatic = true;
        synchronize();
        m_startingAutomatic = false;
    });
    m_conflictCheckTimer.setSingleShot(true);
    connect(&m_conflictCheckTimer, &QTimer::timeout, this, &SyncController::checkConflictStatus);
    m_successTimer.setSingleShot(true);
    connect(&m_successTimer, &QTimer::timeout, this, [this] {
        if (m_syncOutcome == QStringLiteral("success")) { m_syncOutcome = QStringLiteral("idle"); emit changed(); }
    });
    m_outageTimer.setSingleShot(true);
    connect(&m_outageTimer, &QTimer::timeout, this, [this] {
        updateOutageClock(false);
        if (m_outageInProgress && m_outageActiveMs >= 1800000) {
            m_outageReminder = true;
            emit changed();
        } else updateOutageClock(true);
    });
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive) {
            scheduleAutoSync(3000);
            scheduleConflictCheck(300000);
            updateOutageClock(true);
        } else {
            m_autoSyncTimer.stop();
            m_conflictCheckTimer.stop();
            updateOutageClock(false);
        }
    });
    scheduleAutoSync(3000);
    configureCredentials();
    connect(m_app, &AppController::syncBatchReady, this, &SyncController::handleBatch);
    connect(m_app, &AppController::syncBatchReady, this, [this](const QVariantMap &batch) {
        if (m_pollLookupRequestId.isEmpty() || batch.value(QStringLiteral("requestId")).toString() != m_pollLookupRequestId) return;
        m_pollLookupRequestId.clear();
        const QString identity = batch.value(QStringLiteral("collectionId")).toString();
        if (!m_conflictPaused || !betterflash::model::validUuid(identity)) return;
        m_pollCollectionId = identity;
        m_settings.setValue(stateKey(QStringLiteral("collectionId")), identity);
        scheduleConflictCheck(1);
    });
    connect(m_app, &AppController::syncResponseApplied, this, &SyncController::finishApply);
    connect(m_app, &AppController::syncConnectionReset, this, [this](const QString &requestId, const QString &error) {
        if (!m_resetting || requestId != m_resetRequestId) return;
        Q_ASSERT(m_busy);
        if (!error.isEmpty()) {
            m_settings.setValue(QStringLiteral("sync/endpoint"), m_resetEndpoint);
            m_settings.sync();
            const bool restored = m_settings.status() == QSettings::NoError;
            m_endpoint = restored ? m_resetEndpoint : QString();
            m_status.clear();
            m_error = error + (restored
                ? QStringLiteral(" The previous server address was restored. Automatic sync remains paused until a manual sync succeeds.")
                : QStringLiteral(" The previous server address could not be restored in settings. Check settings storage, then re-enter it."));
            m_syncOutcome = QStringLiteral("error");
            m_errorDetail.clear();
            m_resetEndpoint.clear();
            m_resetRequestId.clear();
            emit configurationChanged();
            m_resetting = false;
            m_busy = false;
            emit changed();
            return;
        }
        QString credentialWarning;
        const QString storageState = m_credentials->storageState();
        if (storageState == QStringLiteral("environment")) {
            credentialWarning = QStringLiteral("SYNC_TOKEN_ENVIRONMENT: The old sync token is supplied by the environment. Remove BETTERFLASH_SYNC_TOKEN and BETTERFLASH_SYNC_ENDPOINT from the environment before restarting if it should no longer be used.");
        } else if (storageState != QStringLiteral("missing") && storageState != QStringLiteral("removed")) {
            m_credentials->clear();
            const bool finished = m_credentials->finishPending();
            if (!finished || m_credentials->storageState() != QStringLiteral("removed"))
                credentialWarning = QStringLiteral("SYNC_TOKEN_REMOVE: The connection was reset, but the old token may remain in secure storage. Reopen the old server address and use Clear token, or remove the credential from the system keyring. %1").arg(m_credentials->status().left(320));
        }
        for (const QString &name : {QStringLiteral("automaticReady"), QStringLiteral("conflictPaused"),
                                    QStringLiteral("localResolutionPending"), QStringLiteral("collectionId"),
                                    QStringLiteral("openConflicts")}) {
            m_settings.remove(scopedSyncKey(m_app->storagePath() + QLatin1Char('\n') + m_resetEndpoint, name));
        }
        m_settings.remove(lastSyncKey(m_resetEndpoint));
        m_settings.sync();
        if (m_settings.status() != QSettings::NoError) {
            if (!credentialWarning.isEmpty()) credentialWarning += QLatin1Char(' ');
            credentialWarning += QStringLiteral("SYNC_SETTINGS_WRITE: The connection was reset, but old sync settings could not be removed. Check settings storage permissions.");
        }
        m_resetEndpoint.clear();
        m_resetRequestId.clear();
        m_lastSync.clear();
        m_outageInProgress = false;
        updateOutageClock(false);
        m_outageActiveMs = 0;
        m_outageReminder = false;
        m_autoReady = false;
        m_conflictPaused = false;
        m_conflictResolvedRemotely = false;
        m_localResolutionPending = false;
        m_openConflictCount = 0;
        m_automaticFailure = false;
        m_pollCollectionId.clear();
        m_review.clear();
        m_workspace.clear();
        m_workspaceError.clear();
        m_syncOutcome = QStringLiteral("idle");
        m_status = QStringLiteral("Sync connection reset. Save a server address and token, then synchronize manually.");
        m_error = credentialWarning;
        m_errorDetail.clear();
        configureCredentials();
        emit configurationChanged();
        m_resetting = false;
        m_busy = false;
        emit changed();
        emit connectionReset();
    });
    connect(m_app, &AppController::syncNoticesChanged, this, &SyncController::setSyncNotices);
    setSyncNotices(m_app->syncNotices());
    scheduleConflictCheck(300000);
    connect(m_app, &AppController::syncBatchFailedForRequest, this, [this](const QString &requestId, const QString &code, const QString &message) {
        if (!m_pollLookupRequestId.isEmpty() && requestId == m_pollLookupRequestId) {
            m_pollLookupRequestId.clear();
            m_automaticFailure = true;
            m_error = code + QStringLiteral(": ") + message;
            emit changed();
            return;
        }
        if (active(requestId, Phase::Preparing)) fail(code, message);
    });
}
QString SyncController::stateKey(const QString &name) const {
    return scopedSyncKey(m_app->storagePath() + QLatin1Char('\n') + m_endpoint, name);
}
QString SyncController::preferenceKey(const QString &name) const {
    return scopedSyncKey(m_app->storagePath(), name);
}
void SyncController::scheduleAutoSync(const int delayMs) {
    if (autoSync() && !m_conflictPaused && !m_automaticFailure
        && QGuiApplication::applicationState() == Qt::ApplicationActive)
        m_autoSyncTimer.start(delayMs);
}
void SyncController::setAutoSync(const bool enabled) {
    if (m_resetting) return;
    if (m_alwaysManual == !enabled) return;
    m_alwaysManual = !enabled;
    m_settings.setValue(preferenceKey(QStringLiteral("alwaysManual")), !enabled);
    m_autoSyncTimer.stop();
    m_retryDelayMs = 60000;
    if (enabled) scheduleAutoSync(3000);
    emit configurationChanged();
}
void SyncController::updateOutageClock(const bool activeState) {
    if (m_outageActiveTimer.isValid()) {
        m_outageActiveMs += m_outageActiveTimer.elapsed();
        m_outageActiveTimer.invalidate();
    }
    m_outageTimer.stop();
    if (activeState && m_outageInProgress && !m_outageReminder
        && QGuiApplication::applicationState() == Qt::ApplicationActive) {
        m_outageActiveTimer.start();
        m_outageTimer.start(static_cast<int>(qMax<qint64>(1, 1800000 - m_outageActiveMs)));
    }
}
void SyncController::scheduleConflictCheck(const int delayMs) {
    if (m_conflictPaused && !m_automaticFailure && !m_conflictResolvedRemotely && !m_localResolutionPending
        && QGuiApplication::applicationState() == Qt::ApplicationActive)
        m_conflictCheckTimer.start(delayMs);
}
void SyncController::pauseForConflicts(const qint64 count) {
    Q_ASSERT(count > 0);
    m_conflictPaused = true;
    m_conflictResolvedRemotely = false;
    m_localResolutionPending = false;
    m_openConflictCount = count;
    if (!m_busy && m_error.isEmpty()) m_syncOutcome = QStringLiteral("conflicts");
    m_autoSyncTimer.stop();
    m_settings.setValue(stateKey(QStringLiteral("conflictPaused")), true);
    m_settings.setValue(stateKey(QStringLiteral("localResolutionPending")), false);
    m_settings.setValue(stateKey(QStringLiteral("openConflicts")), count);
    scheduleConflictCheck(300000);
}
void SyncController::checkConflictStatus() {
    if (!m_conflictPaused || m_conflictResolvedRemotely || m_localResolutionPending || m_automaticFailure
        || QGuiApplication::applicationState() != Qt::ApplicationActive) return;
    if (m_busy || m_pollReply || !m_pollLookupRequestId.isEmpty() || !hasToken() || normalizedEndpoint(m_endpoint).isEmpty()) {
        scheduleConflictCheck(300000);
        return;
    }
    if (!betterflash::model::validUuid(m_pollCollectionId)) {
        m_pollLookupRequestId = betterflash::model::uuid();
        m_app->requestSyncIdentity(m_pollLookupRequestId);
        return;
    }
    QUrl url(m_endpoint);
    QString path = url.path();
    path.chop(4);
    url.setPath(path + QStringLiteral("info"));
    const QString expectedEndpoint = m_endpoint;
    const QString expectedCollection = m_pollCollectionId;
    m_pollReply = m_network.get(request(url));
    QNetworkReply *const reply = m_pollReply;
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64 total) {
        if (received > 16384 || total > 16384) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, expectedEndpoint, expectedCollection] {
        if (m_pollReply != reply) { reply->deleteLater(); return; }
        m_pollReply = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto networkError = reply->error();
        const QByteArray body = reply->read(16385);
        const QString detail = responseDetail(reply, body);
        reply->deleteLater();
        if (m_endpoint != expectedEndpoint || !m_conflictPaused) return;
        if (networkError != QNetworkReply::NoError || status != 200) {
            if (transientFailure(status, networkError)) {
                m_outageInProgress = true;
                updateOutageClock(true);
            } else {
                m_automaticFailure = true;
                m_error = QStringLiteral("SYNC_STATUS_%1: %2").arg(status).arg(recovery(status, body,
                    status == 401 || status == 403 ? QStringLiteral("Check your sync access token.")
                    : QStringLiteral("The conflict status check failed. Check the server response and retry.")));
                m_errorDetail = detail;
                emit changed();
            }
            scheduleConflictCheck(300000);
            return;
        }
        m_outageInProgress = false;
        updateOutageClock(false);
        m_outageActiveMs = 0;
        m_outageReminder = false;
        const QJsonDocument document = QJsonDocument::fromJson(body);
        const QVariantMap info = document.object().toVariantMap();
        const auto open = responseCount(info.value(QStringLiteral("conflictSummary")).toMap().value(QStringLiteral("open")), -1);
        if (body.size() > 16384 || !document.isObject() || info.value(QStringLiteral("collectionId")).toString() != expectedCollection
            || !open || *open < 0) {
            m_automaticFailure = true;
            m_error = QStringLiteral("SYNC_STATUS_RESPONSE: The conflict status response has an invalid collection identity or conflict count. Check the server and sync manually.");
            m_errorDetail = detail;
            emit changed();
            return;
        }
        m_openConflictCount = *open;
        m_conflictResolvedRemotely = *open == 0;
        m_settings.setValue(stateKey(QStringLiteral("openConflicts")), *open);
        emit changed();
        scheduleConflictCheck(300000);
    });
}
void SyncController::configureCredentials() {
    if (m_credentials) m_credentials->deleteLater();
    const QString scope = QString::fromLatin1(QCryptographicHash::hash(m_endpoint.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
    const QString environmentEndpoint = normalizedEndpoint(qEnvironmentVariable("BETTERFLASH_SYNC_ENDPOINT"));
    const bool boundEnvironment = !environmentEndpoint.isEmpty() && environmentEndpoint == normalizedEndpoint(m_endpoint);
    m_credentials = new SecretStore(QStringLiteral("sync-") + scope,
        boundEnvironment ? QStringLiteral("BETTERFLASH_SYNC_TOKEN") : QString(), this);
    connect(m_credentials, &SecretStore::changed, this, &SyncController::keyChanged);
    emit keyChanged();
}
void SyncController::setEndpoint(const QString &endpoint) {
    (void)saveEndpoint(endpoint);
}
bool SyncController::saveEndpoint(const QString &endpoint) {
    const QString value = normalizedEndpoint(endpoint);
    if (!endpoint.trimmed().isEmpty() && value.isEmpty()) {
        m_error = QStringLiteral("SYNC_ENDPOINT: Use an HTTPS server address without credentials, query parameters, or a fragment. HTTP is allowed on localhost.");
        m_errorDetail.clear();
        emit changed();
        return false;
    }
    if (m_endpoint == value) {
        if (m_error.startsWith(QStringLiteral("SYNC_ENDPOINT:"))) {
            m_error.clear();
            emit changed();
        }
        return true;
    }
    if (rejectAccountChangeDuringApply()) return false;
    if (!m_credentials->finishPending()) {
        m_error = QStringLiteral("KEYRING_PENDING: Finish the pending credential change before switching endpoints.");
        emit changed();
        return false;
    }
    if (rejectAccountChangeDuringApply()) return false;
    cancel();
    if (m_busy) {
        const QString error = QStringLiteral("SYNC_BUSY: Wait for the current sync to finish before changing the endpoint.");
        reportAccountChangeBlocked(error);
        return false;
    }
    m_autoSyncTimer.stop();
    m_pollLookupRequestId.clear();
    if (m_pollReply) { m_pollReply->disconnect(this); m_pollReply->abort(); m_pollReply->deleteLater(); m_pollReply = nullptr; }
    m_conflictCheckTimer.stop();
    m_status.clear();
    m_review.clear();
    m_workspace.clear();
    m_workspaceError.clear();
    m_endpoint = value;
    m_settings.setValue(QStringLiteral("sync/endpoint"), value);
    m_lastSync = m_settings.value(lastSyncKey(value)).toString();
    m_alwaysManual = m_settings.value(preferenceKey(QStringLiteral("alwaysManual")),
        !m_settings.value(QStringLiteral("sync/automatic"),true).toBool()).toBool();
    m_autoReady = m_settings.value(stateKey(QStringLiteral("automaticReady")), false).toBool();
    m_conflictPaused = m_settings.value(stateKey(QStringLiteral("conflictPaused")), false).toBool();
    m_localResolutionPending = m_settings.value(stateKey(QStringLiteral("localResolutionPending")), false).toBool();
    m_pollCollectionId = m_settings.value(stateKey(QStringLiteral("collectionId"))).toString();
    m_openConflictCount = m_settings.value(stateKey(QStringLiteral("openConflicts")), 0).toLongLong();
    m_conflictResolvedRemotely = false;
    m_automaticFailure = false;
    m_syncOutcome = m_conflictPaused ? QStringLiteral("conflicts") : QStringLiteral("idle");
    m_successTimer.stop();
    m_outageInProgress = false;
    updateOutageClock(false);
    m_outageActiveMs = 0;
    m_outageReminder = false;
    m_error.clear();
    m_errorDetail.clear();
    configureCredentials();
    scheduleConflictCheck(300000);
    emit configurationChanged();
    emit changed();
    return true;
}
void SyncController::reportAccountChangeBlocked(const QString &error) {
    if (m_error == error) return;
    m_error = error;
    if (m_reportingAccountChange) return;
    m_reportingAccountChange = true;
    emit changed();
    m_reportingAccountChange = false;
}
bool SyncController::rejectAccountChangeDuringApply() {
    if (m_resetting) {
        reportAccountChangeBlocked(QStringLiteral("SYNC_RESETTING: Wait for the sync connection reset to finish."));
        return true;
    }
    if (!m_busy || m_phase != Phase::Applying) return false;
    const QString error = QStringLiteral("SYNC_FINALIZING: Wait for saved sync changes to finish applying before changing the endpoint or credentials.");
    reportAccountChangeBlocked(error);
    return true;
}
void SyncController::setToken(const QString &token) {
    if (rejectAccountChangeDuringApply()) return;
    cancel();
    if (m_busy) {
        const QString error = QStringLiteral("SYNC_BUSY: Wait for the current sync to finish before changing credentials.");
        reportAccountChangeBlocked(error);
        return;
    }
    m_pollLookupRequestId.clear();
    if (m_pollReply) { m_pollReply->disconnect(this); m_pollReply->abort(); m_pollReply->deleteLater(); m_pollReply = nullptr; }
    closeConflictReview();
    m_credentials->setKey(token);
    m_automaticFailure = false;
    scheduleConflictCheck(300000);
    scheduleAutoSync(3000);
    emit changed();
}
QString SyncController::storeTransferredToken(const QString &expectedEndpoint, const QString &token) {
    static const QRegularExpression transferredTokenPattern(QStringLiteral("\\A[A-Za-z0-9_-]{43}\\z"));
    const QString expected = normalizedEndpoint(expectedEndpoint);
    if (expected.isEmpty() || expected != m_endpoint) {
        return QStringLiteral("SYNC_TRANSFER_ENDPOINT: The sync server changed or is invalid. Reopen Receive token for the current server and retry.");
    }
    if (!transferredTokenPattern.match(token).hasMatch()) {
        return QStringLiteral("SYNC_TRANSFER_TOKEN: The received token is invalid. Request a new token from the sync server utility and try again.");
    }
    if (m_busy || m_pollReply || !m_pollLookupRequestId.isEmpty()) {
        return QStringLiteral("SYNC_BUSY: Wait for the current sync or conflict check to finish, then receive the token again.");
    }

    const QString storageState = m_credentials->storageState();
    if (storageState == QStringLiteral("environment")) {
        return QStringLiteral("SYNC_TOKEN_ENVIRONMENT: This server uses a read-only environment token. Remove that setting and restart before receiving another token.");
    }
    if (m_credentials->hasKey()) {
        return QStringLiteral("SYNC_TOKEN_EXISTS: A token is already stored for this server. Clear it in Sync settings before receiving a replacement.");
    }
    if (storageState == QStringLiteral("loading") || storageState == QStringLiteral("saving")
        || storageState == QStringLiteral("removing")) {
        return QStringLiteral("SYNC_TOKEN_STORAGE_BUSY: Secure storage is still loading or saving. Wait for it to finish, then retry.");
    }
    if (storageState != QStringLiteral("missing") && storageState != QStringLiteral("removed")) {
        return QStringLiteral("SYNC_TOKEN_STORAGE_STATE: Secure storage is not ready to receive a token. Resolve the credential storage status in Sync settings, then retry.");
    }
    if (!m_credentials->setKeyPersistently(token)) {
        return QStringLiteral("SYNC_TOKEN_SAVE: Secure storage did not confirm that the token was saved. %1").arg(m_credentials->status().replace(token, QStringLiteral("[redacted]")).left(320));
    }

    m_autoSyncTimer.stop();
    m_automaticFailure = false;
    scheduleConflictCheck(300000);
    emit changed();
    return {};
}
void SyncController::clearToken() {
    if (rejectAccountChangeDuringApply()) return;
    cancel();
    if (m_busy) {
        const QString error = QStringLiteral("SYNC_BUSY: Wait for the current sync to finish before changing credentials.");
        reportAccountChangeBlocked(error);
        return;
    }
    m_autoSyncTimer.stop();
    m_pollLookupRequestId.clear();
    if (m_pollReply) { m_pollReply->disconnect(this); m_pollReply->abort(); m_pollReply->deleteLater(); m_pollReply = nullptr; }
    closeConflictReview();
    m_credentials->clear();
}
QNetworkRequest SyncController::request(const QUrl &url) const {
    QNetworkRequest result(url);
    result.setRawHeader("Authorization", "Bearer " + m_credentials->key().toUtf8());
    result.setRawHeader("X-BetterFlash-Protocol", "5");
    if (!m_collectionId.isEmpty()) result.setRawHeader("X-BetterFlash-Collection", m_collectionId.toUtf8());
    result.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    result.setTransferTimeout(30000);
    return result;
}
QUrl SyncController::mediaUrl(const QString &name) const {
    QUrl url(m_endpoint);
    QString path = url.path();
    path.chop(4);
    url.setPath(path + QStringLiteral("media/") + name);
    return url;
}
bool SyncController::active(const QString &requestId, const Phase phase) const {
    return m_busy && m_requestId == requestId && m_phase == phase;
}
void SyncController::resetPending() {
    m_requestId.clear();
    m_reviewRequest.clear();
    clearWorkspaceRequest();
    m_phase = Phase::Idle;
    m_busy = false;
    m_cancelRequested = false;
    if (m_reply) {
        QNetworkReply *const reply = m_reply;
        m_reply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    m_batch.clear();
    m_collectionId.clear();
    m_response.clear();
    m_uploads.clear();
    m_downloads.clear();
    m_downloadedBytes = 0;
}
QString SyncController::responseDetail(const QNetworkReply *reply, const QByteArray &body) const {
    Q_ASSERT(reply);
    QString response = QString::fromUtf8(body);
    QString network = reply->errorString();
    const QString credential = m_credentials->key();
    if (!credential.isEmpty()) {
        response.replace(credential, QStringLiteral("[redacted]"));
        network.replace(credential, QStringLiteral("[redacted]"));
    }
    if (auto *const log = DiagnosticLog::instance()) {
        response = log->redact(response);
        network = log->redact(network);
    }
    const bool truncated = response.size() > 16000 || body.size() > 16000;
    const QString id = QString::fromLatin1(reply->rawHeader("X-Request-ID"));
    static const QRegularExpression requestId(QStringLiteral("^[a-f0-9]{32}$"));
    if (requestId.match(id).hasMatch()) network = QStringLiteral("Request ID: ") + id + QLatin1Char('\n') + network;
    return QStringLiteral("Endpoint: %1\nHTTP status: %2\nNetwork: %3\nResponse body%4:\n%5")
        .arg(reply->url().toString(QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment))
        .arg(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt())
        .arg(network.left(1000), truncated ? QStringLiteral(" (truncated)") : QString(),
             response.isEmpty() ? QStringLiteral("(empty)") : response.left(16000));
}
void SyncController::fail(const QString &code, const QString &message, const QString &detail,
                          const int httpStatus, const bool transientNetwork) {
    if (!m_workspaceRequest.isEmpty() || !m_workspaceKind.isEmpty()) {
        m_workspaceError = code + ": " + message;
        if (browsing()) {
            resetPending();
            m_status = m_workspaceError;
            m_syncOutcome = m_conflictPaused ? "conflicts" : "idle";
            scheduleConflictCheck(300000);
            scheduleAutoSync(300000);
            emit changed();
            return;
        }
    }
    const bool automatic = m_operationAutomatic;
    resetPending();
    m_status = QStringLiteral("Sync interrupted. Your local changes are saved.");
    if (automatic && transientNetwork) {
        m_error.clear(); m_errorDetail.clear();
        m_syncOutcome = QStringLiteral("idle");
        m_outageInProgress = true;
        updateOutageClock(true);
        scheduleAutoSync(m_retryDelayMs);
        m_retryDelayMs = qMin(m_retryDelayMs * 2, 900000);
    } else {
        m_error = code + QStringLiteral(": ") + message;
        m_errorDetail = detail;
        m_syncOutcome = QStringLiteral("error");
        if (transientNetwork) {
            scheduleAutoSync(m_retryDelayMs);
            scheduleConflictCheck(300000);
        } else if (automatic || autoSync() || httpStatus == 401 || httpStatus == 403) {
            m_automaticFailure = true;
            m_autoSyncTimer.stop();
            m_conflictCheckTimer.stop();
        }
    }
    emit changed();
}
void SyncController::cancel() {
    if (m_resetting) return;
    if (m_busy && m_phase == Phase::Applying) {
        if (m_cancelRequested) return;
        m_cancelRequested = true;
        m_status = QStringLiteral("Finalizing saved sync changes before stopping.");
        m_error.clear(); m_errorDetail.clear();
        emit changed();
        return;
    }
    const bool wasBusy = m_busy;
    resetPending();
    if (wasBusy) {
        scheduleAutoSync(300000);
        m_status = QStringLiteral("Sync canceled. Your local changes are saved.");
        m_error.clear(); m_errorDetail.clear();
        m_syncOutcome = m_conflictPaused ? QStringLiteral("conflicts") : QStringLiteral("idle");
        emit changed();
    }
}
void SyncController::resetConnection() {
    if (m_resetting) return;
    if (m_busy) {
        reportAccountChangeBlocked(QStringLiteral("SYNC_BUSY: Wait for the current sync operation to finish before resetting the connection."));
        return;
    }
    if (m_app->reviewing() || m_app->startupReviewActive()) {
        reportAccountChangeBlocked(QStringLiteral("SYNC_RESET_REVIEW: Finish the current review before resetting sync."));
        return;
    }
    m_resetting = true;
    m_busy = true;
    m_autoSyncTimer.stop();
    m_conflictCheckTimer.stop();
    m_successTimer.stop();
    m_pollLookupRequestId.clear();
    if (m_pollReply) {
        m_pollReply->disconnect(this);
        m_pollReply->abort();
        m_pollReply->deleteLater();
        m_pollReply = nullptr;
    }
    m_resetEndpoint = m_endpoint;
    m_settings.setValue(preferenceKey(QStringLiteral("resetNeedsManual")), true);
    m_settings.setValue(QStringLiteral("sync/endpoint"), QString());
    m_settings.sync();
    m_requireManualSync = true;
    if (m_settings.status() != QSettings::NoError) {
        m_error = QStringLiteral("SYNC_SETTINGS_WRITE: Could not disconnect the sync server in application settings. Check settings storage permissions and retry.");
        m_syncOutcome = QStringLiteral("error");
        m_errorDetail.clear();
        m_resetEndpoint.clear();
        m_resetting = false;
        m_busy = false;
        emit configurationChanged();
        emit changed();
        return;
    }
    m_endpoint.clear();
    m_error.clear();
    m_errorDetail.clear();
    m_syncOutcome = QStringLiteral("idle");
    m_status = QStringLiteral("Resetting the sync connection.");
    m_resetRequestId = betterflash::model::uuid();
    emit configurationChanged();
    emit changed();
    m_app->resetSyncConnection(m_resetRequestId);
}
void SyncController::reviewRecordConflict(const QString &entity, const QString &id) {
    if (m_busy || (entity!="card"&&entity!="deck") || !betterflash::model::validUuid(id)) return;
    m_reviewRequest={{"status","open"},{"offset",0},{"target",QVariantMap{{"entity",entity},{"id",id}}}};
    synchronize();
}
void SyncController::reviewConflicts(const QString &status, const qint64 offset) {
    if (m_busy || offset<0 || (status!="open" && status!="resolved")) return;
    m_reviewRequest={{"status",status},{"offset",offset}};
    synchronize();
}
void SyncController::resolveConflict(const QString &choice, const QVariantMap &edits) {
    if (m_busy || m_review.value("status")!="open" || !m_review.contains("seq")) return;
    const bool merge=choice=="merge-earlier" || choice=="merge-incoming";
    const bool copy=choice=="earlier" || choice=="incoming";
    if (!merge && !copy && choice!="keep" && choice!="use-earlier" && choice!="use-incoming") return;
    if (merge==edits.isEmpty()) return;
    const QString side=choice.section('-',-1);
    if ((merge || copy) && m_review.value(side).toMap().value("record").toMap().isEmpty()) return;
    QVariantMap decision{{"choice",choice}};
    if (merge) decision.insert("edits",edits);
    for (const QString &key:{QStringLiteral("seq"),QStringLiteral("id"),QStringLiteral("entity"),QStringLiteral("cursor")})
        decision.insert(key,m_review.value(key));
    m_reviewRequest={{"status","open"},{"offset",m_review.value("offset")},{"decision",decision}};
    synchronize();
}
void SyncController::closeConflictReview() {
    if (browsing()) cancel();
    m_workspace.clear();
    m_workspaceError.clear();
    m_review.clear();
    m_reviewRequest.clear();
    emit changed();
}
void SyncController::synchronize() {
    if (m_busy) return;
    m_autoSyncTimer.stop();
    m_pollLookupRequestId.clear();
    if (m_pollReply) { m_pollReply->disconnect(this); m_pollReply->abort(); m_pollReply->deleteLater(); m_pollReply = nullptr; }
    m_operationAutomatic = m_startingAutomatic;
    m_operationReview = !m_reviewRequest.isEmpty() || !m_workspaceRequest.isEmpty();
    m_operationDecision = m_reviewRequest.contains(QStringLiteral("decision")) || !m_workspaceKind.isEmpty();
    m_successTimer.stop();
    m_syncOutcome = QStringLiteral("working");
    m_error.clear(); m_errorDetail.clear();
    if (normalizedEndpoint(m_endpoint).isEmpty()) {
        fail(QStringLiteral("SYNC_ENDPOINT"), QStringLiteral("Set an HTTPS server URL without credentials, query parameters, or a fragment in Sync settings. HTTP is allowed on localhost.")); return;
    }
    if (!hasToken()) { fail(QStringLiteral("SYNC_TOKEN"), QStringLiteral("Add your server's access token in Sync settings.")); return; }
    m_busy = true;
    m_rounds = 0;
    m_reviewClockOffsetMs = 0;
    beginBatch();
}
void SyncController::beginBatch() {
    assert(m_busy);
    assert(!m_reply);
    if (++m_rounds > 10000) { fail(QStringLiteral("SYNC_LIMIT"), QStringLiteral("This sync exceeded its batch limit. Try again to continue.")); return; }
    m_requestId = betterflash::model::uuid();
    m_phase = Phase::Preparing;
    m_batch.clear();
    m_response.clear();
    m_downloadedBytes = 0;
    m_status = QStringLiteral("Preparing saved changes.");
    const QString requestId = m_requestId;
    emit changed();
    if (!active(requestId, Phase::Preparing)) return;
    if (browsing()) m_app->requestSyncIdentity(requestId);
    else m_app->requestSyncBatch(requestId);
}
void SyncController::handleBatch(const QVariantMap &batch) {
    const QString requestId = batch.value(QStringLiteral("requestId")).toString();
    if (!active(requestId, Phase::Preparing)) return;
    if (batch.contains(QStringLiteral("syncNotices"))) setSyncNotices(batch.value(QStringLiteral("syncNotices")).toMap());
    if (!active(requestId, Phase::Preparing)) return;
    if ((!m_reviewRequest.isEmpty()||!m_workspaceRequest.isEmpty()) && batch.value("collectionId").toString().isEmpty()) {
        fail("SYNC_UNBOUND","Complete a normal sync before reviewing conflicts.");
        return;
    }
    if (m_workspaceRequest.contains("operation") && (!batch.value("events").toList().isEmpty()
        || batch.value("cursor").toLongLong()!=m_workspaceRequest.value("operation").toMap().value("cursor").toLongLong())) {
        fail("CONFLICT_CHANGED","Sync pending changes and refresh the conflict browser before confirming.");
        return;
    }
    if (m_reviewRequest.contains("decision") && (!batch.value("events").toList().isEmpty()
        || batch.value("cursor")!=m_reviewRequest.value("decision").toMap().value("cursor"))) {
        fail("CONFLICT_CHANGED","Sync your changes and refresh the conflict before deciding.");
        return;
    }
    const auto names = mediaReferences(batch.value(QStringLiteral("events")).toList(), false);
    if (!names) { fail(QStringLiteral("SYNC_IMAGE_LIMIT"), names.error()); return; }
    m_batch = batch;
    m_batchWasFull = batch.value(QStringLiteral("hasMoreLocal")).toBool();
    m_uploads = *names;
    identifyCollection();
}
void SyncController::identifyCollection() {
    assert(m_busy);
    assert(!m_reply);
    m_phase = Phase::Identifying;
    const QString requestId = m_requestId;
    QUrl url(m_endpoint);
    QString path = url.path();
    path.chop(4);
    url.setPath(path + QStringLiteral("info"));
    const QNetworkRequest infoRequest = request(url);
    QElapsedTimer timer;
    timer.start();
    const qint64 sent = QDateTime::currentMSecsSinceEpoch();
    m_reply = m_network.get(infoRequest);
    QNetworkReply *const reply = m_reply;
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64 total) {
        if (received > 16384 || total > 16384) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, requestId, sent, timer] {
        const qint64 received = QDateTime::currentMSecsSinceEpoch();
        const qint64 elapsed = timer.elapsed();
        if (!active(requestId, Phase::Identifying) || m_reply != reply) { reply->deleteLater(); return; }
        m_reply = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool success = reply->error() == QNetworkReply::NoError && status == 200;
        const QByteArray body = reply->readAll();
        reply->deleteLater();
        if (!success) {
            fail(QStringLiteral("SYNC_IDENTITY"), recovery(status, body, status == 401 || status == 403
                ? QStringLiteral("Check your sync access token.")
                : QStringLiteral("Cannot identify this sync collection. Check the connection and server response, then retry.")), responseDetail(reply, body), status, transientFailure(status, reply->error()));
            return;
        }
        const QJsonDocument document = QJsonDocument::fromJson(body);
        const QVariantMap info = document.object().toVariantMap();
        const QString identity = info.value(QStringLiteral("collectionId")).toString();
        if (body.size() > 16384 || !document.isObject() || !betterflash::model::validUuid(identity)) {
            fail(QStringLiteral("SYNC_PROTOCOL"), QStringLiteral("GET /v1/info returned an invalid collection identity or exceeded the 16 KiB response limit. Check the sync server response."));
            return;
        }
        const auto advertisedProtocol = responseCount(info.value(QStringLiteral("protocolVersion")));
        const QStringList capabilities = info.value(QStringLiteral("capabilities")).toStringList();
        QStringList missingCapabilities;
        for (const QString &required : {QStringLiteral("independent-schedules"),
                                        QStringLiteral("hierarchy-repair"),
                                        QStringLiteral("short-interval-schedules"),
                                        QStringLiteral("numbered-cloze-markers"), QStringLiteral("review-timeline"),
                                        QStringLiteral("active-conflicts")}) {
            if (!capabilities.contains(required)) missingCapabilities.append(required);
        }
        if (!m_workspaceRequest.isEmpty() && !capabilities.contains("conflict-workspace"))
            missingCapabilities.append("conflict-workspace");
        if (!m_reviewRequest.isEmpty() && !capabilities.contains("conflict-recovery"))
            missingCapabilities.append("conflict-recovery");
        if (!m_reviewRequest.isEmpty() && !capabilities.contains("resolve-in-place"))
            missingCapabilities.append("resolve-in-place");
        if (advertisedProtocol.value_or(0) != 5 || !missingCapabilities.isEmpty()) {
            const QString protocolText = advertisedProtocol
                ? QString::number(*advertisedProtocol) : QStringLiteral("missing or invalid");
            const QString capabilityText = missingCapabilities.isEmpty()
                ? QStringLiteral("none") : missingCapabilities.join(QStringLiteral(", "));
            fail(QStringLiteral("SYNC_PROTOCOL"), QStringLiteral("GET /v1/info reports protocol %1; this client requires protocol 5. Missing capabilities: %2. Upgrade the sync server and every synced client.")
                .arg(protocolText, capabilityText));
            return;
        }
        const QString bound = m_batch.value(QStringLiteral("collectionId")).toString();
        if (!bound.isEmpty() && bound != identity) {
            fail(QStringLiteral("SYNC_COLLECTION_MISMATCH"), QStringLiteral("This device is bound to a different sync collection. Restore the original address and token, or choose Reset sync connection to move to a new account."));
            return;
        }
        if (m_batch.value("seedEmptyCollection").toBool()) {
            const auto first = info.value("firstEventId");
            if (!capabilities.contains("seed-empty-collection") || first.metaType().id() != QMetaType::QString) {
                fail("SYNC_SEED_UNSUPPORTED", "Update the sync server before moving a nonempty collection. It must support checking for an empty destination.");
                return;
            }
            const auto events = m_batch.value("events").toList();
            if (events.isEmpty() || (!first.toString().isEmpty() && first.toString() != events.first().toMap().value("id").toString())) {
                fail("SYNC_DESTINATION_NOT_EMPTY", "The selected account already contains changes. Choose an empty account to preserve independent review schedules.");
                return;
            }
        }
        if (m_rounds == 1)
            m_reviewClockOffsetMs = reviewClockOffset(info.value("serverTimeMs"), sent, received, elapsed);
        m_collectionId = identity;
        m_batch.insert(QStringLiteral("collectionId"), identity);
        m_phase = Phase::Uploading;
        uploadNext();
    });
    m_status = QStringLiteral("Checking the sync collection.");
    emit changed();
}
void SyncController::uploadNext() {
    const QString requestId = m_requestId;
    if (!active(requestId, Phase::Uploading)) return;
    assert(!m_reply);
    if (m_uploads.isEmpty()) { postBatch(); return; }
    const QString name = m_uploads.takeFirst();
    const auto images = betterflash::model::readBackupMedia(m_mediaDirectory, {name});
    if (!images) {
        fail(QStringLiteral("SYNC_IMAGE_MISSING"), images.error() + QStringLiteral(" Restore the image from a collection backup.")); return;
    }
    const auto valid = betterflash::model::validateMediaAttachment(name, images->first().bytes);
    if (!valid) { fail(QStringLiteral("SYNC_IMAGE_FORMAT"), valid.error()); return; }
    QNetworkRequest networkRequest = request(mediaUrl(name));
    networkRequest.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/octet-stream"));
    m_reply = m_network.put(networkRequest, images->first().bytes);
    QNetworkReply *const reply = m_reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, requestId] {
        if (!active(requestId, Phase::Uploading) || m_reply != reply) { reply->deleteLater(); return; }
        m_reply = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool success = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
        const QByteArray body = success ? QByteArray() : reply->read(16385);
        reply->deleteLater();
        if (!success) { fail(QStringLiteral("SYNC_IMAGE_UPLOAD_%1").arg(status),
            recovery(status, body, status == 401 || status == 403 ? QStringLiteral("The sync server denied image upload. Check your sync access token.")
                                         : QStringLiteral("The sync server could not accept an image. Check the server response and retry.")),
            responseDetail(reply, body), status, transientFailure(status, reply->error())); return; }
        uploadNext();
    });
    m_status = QStringLiteral("Uploading an attached image.");
    emit changed();
}
void SyncController::postBatch() {
    const QString requestId = m_requestId;
    if (!active(requestId, Phase::Uploading)) return;
    assert(!m_reply);
    m_phase = Phase::Exchanging;
    QNetworkRequest networkRequest = request(QUrl(m_endpoint));
    networkRequest.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    QVariantMap outgoing = m_batch;
    outgoing.insert("reviewTimeline",true);
    if (m_reviewClockOffsetMs != 0) outgoing.insert("reviewClockOffsetMs", m_reviewClockOffsetMs);
    outgoing.remove(QStringLiteral("requestId"));
    outgoing.remove(QStringLiteral("hasMoreLocal"));
    outgoing.remove(QStringLiteral("syncNotices"));
    if (!m_reviewRequest.isEmpty()) outgoing.insert("conflictReview",m_reviewRequest);
    if (!m_workspaceRequest.isEmpty()) outgoing.insert("conflictWorkspace",m_workspaceRequest);
    m_reply = m_network.post(networkRequest, QJsonDocument::fromVariant(outgoing).toJson(QJsonDocument::Compact));
    QNetworkReply *const reply = m_reply;
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64 total) {
        if (received > maxResponseBytes || total > maxResponseBytes) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, requestId] {
        if (!active(requestId, Phase::Exchanging) || m_reply != reply) { reply->deleteLater(); return; }
        m_reply = nullptr;
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        const bool success = reply->error() == QNetworkReply::NoError && httpStatus >= 200 && httpStatus < 300;
        reply->deleteLater();
        if (!success) {
            const QString message = httpStatus == 401 || httpStatus == 403
                ? QStringLiteral("The sync server denied access. Check your sync access token.")
                : QStringLiteral("The sync server could not complete the request. Check the server response, then try again.");
            QString reason = recovery(httpStatus, body, message);
            if (!m_workspaceRequest.isEmpty() && (httpStatus==400 || httpStatus==409 || httpStatus==422)) {
                QString cause=QJsonDocument::fromJson(body.left(16384)).object().value("error").toObject().value("message").toString();
                const QString credential=m_credentials->key();
                if (!credential.isEmpty()) cause.replace(credential,"[redacted]");
                if (auto *const log=DiagnosticLog::instance()) cause=log->redact(cause);
                if (!cause.isEmpty()) reason=cause.left(1024);
            }
            fail(QStringLiteral("SYNC_HTTP_%1").arg(httpStatus), reason, responseDetail(reply, body),
                 httpStatus, transientFailure(httpStatus, reply->error())); return;
        }
        if (body.size() > maxResponseBytes) {
            fail(QStringLiteral("SYNC_RESPONSE_LIMIT"), QStringLiteral("The server returned an oversized sync page. Update the server or try again.")); return;
        }
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            fail(QStringLiteral("SYNC_RESPONSE"), QStringLiteral("The server returned an invalid sync response.")); return;
        }
        QVariantMap response = document.object().toVariantMap();
        if (response.value(QStringLiteral("collectionId")).toString() != m_collectionId) {
            fail(QStringLiteral("SYNC_COLLECTION_MISMATCH"), QStringLiteral("The server collection changed during sync. Restore the original server database and retry.")); return;
        }
        if (browsing()) {
            receiveWorkspace(response.value("conflictWorkspace").toMap());
            return;
        }
        if (m_workspaceRequest.contains("operation")) {
            if (response.value("workspaceBatchId")!=m_workspaceRequest.value("operation").toMap().value("batchId")) {
                fail("SYNC_DECISION_ACK","The decision receipt is missing or mismatched. Sync and check resolution history before retrying.");
                return;
            }
            m_workspaceRequest.clear();
        }
        QSet<QString> submitted;
        for (const QVariant &entry : m_batch.value(QStringLiteral("events")).toList())
            submitted.insert(entry.toMap().value(QStringLiteral("id")).toString());
        const auto valid = betterflash::protocol::validateResponse(response, m_batch.value(QStringLiteral("cursor")).toLongLong(), submitted);
        if (!valid) { fail(QStringLiteral("SYNC_RESPONSE"), valid.error()); return; }
        if (response.value(QStringLiteral("acceptedIds")).toList().size() != submitted.size()) {
            fail(QStringLiteral("SYNC_ACKNOWLEDGEMENT"), QStringLiteral("The server did not acknowledge every submitted change. Your pending changes are retained. Update the server and sync again.")); return;
        }
        if (!m_reviewRequest.isEmpty() && !response.value("hasMore").toBool() && !validReview(response,m_reviewRequest)) {
            fail("SYNC_CONFLICT_RESPONSE","The conflict details were invalid. Refresh the list before deciding.");
            return;
        }
        m_reviewRequest.remove("decision");
        const QVariant conflicts = response.value(QStringLiteral("contentConflicts"));
        if (conflicts.isValid() && (conflicts.metaType().id() != QMetaType::QVariantList || conflicts.toList().size() > 1000)) {
            fail(QStringLiteral("SYNC_RESPONSE"), QStringLiteral("The server returned invalid content conflict information.")); return;
        }
        const auto conflictCount = responseCount(response.value(QStringLiteral("contentConflictCount")), conflicts.toList().size());
        const auto hierarchyCount = responseCount(response.value(QStringLiteral("hierarchyResolutionCount")));
        if (!conflictCount || *conflictCount < conflicts.toList().size() || !hierarchyCount) {
            fail(QStringLiteral("SYNC_RESPONSE"), QStringLiteral("The server returned an invalid content conflict count.")); return;
        }
        for (const QVariant &value : conflicts.toList()) {
            const QVariantMap conflict = value.toMap();
            const QString entity = conflict.value(QStringLiteral("entity")).toString();
            const QString id = conflict.value(QStringLiteral("id")).toString();
            if ((entity != QStringLiteral("card") && entity != QStringLiteral("deck")) || !betterflash::model::validUuid(id)) {
                fail(QStringLiteral("SYNC_RESPONSE"), QStringLiteral("The server returned an invalid conflicting record identifier.")); return;
            }
        }
        const auto references = mediaReferences(response.value(QStringLiteral("events")).toList(), true);
        if (!references) { fail(QStringLiteral("SYNC_IMAGE_LIMIT"), references.error()); return; }
        response.insert(QStringLiteral("requestId"), requestId);
        m_response = response;
        m_downloads.clear();
        const QFileInfo mediaRoot(m_mediaDirectory);
        if (!references->isEmpty() && (mediaRoot.isSymLink() || (mediaRoot.exists() && !mediaRoot.isDir()))) {
            fail(QStringLiteral("SYNC_IMAGE_PATH"), QStringLiteral("The collection's media path must be a directory without a symbolic link.")); return;
        }
        for (const QString &name : *references) {
            if (QFileInfo(QDir(m_mediaDirectory).filePath(name)).isSymLink()) {
                fail(QStringLiteral("SYNC_IMAGE_PATH"), QStringLiteral("An attached image path is a symbolic link. Remove the link from the media directory and sync again.")); return;
            }
            const auto images = betterflash::model::readBackupMedia(m_mediaDirectory, {name});
            if (!images || !betterflash::model::validateMediaAttachment(name, images->first().bytes)) m_downloads.append(name);
        }
        m_phase = Phase::Downloading;
        downloadNext();
    });
    m_status = QStringLiteral("Exchanging saved changes.");
    emit changed();
}
void SyncController::downloadNext() {
    const QString requestId = m_requestId;
    if (!active(requestId, Phase::Downloading)) return;
    assert(!m_reply);
    if (m_downloads.isEmpty()) {
        m_phase = Phase::Applying;
        m_status = QStringLiteral("Applying received changes.");
        const QVariantMap response = m_response;
        m_app->applySyncResponse(response);
        if (active(requestId, Phase::Applying)) emit changed();
        return;
    }
    const QString name = m_downloads.takeFirst();
    m_reply = m_network.get(request(mediaUrl(name)));
    QNetworkReply *const reply = m_reply;
    const qint64 remaining = betterflash::model::maxMediaBytes - m_downloadedBytes;
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply, remaining](qint64 received, qint64 total) {
        if (received > betterflash::model::maxImageBytes || total > betterflash::model::maxImageBytes
            || received > remaining || total > remaining) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, name, requestId] {
        if (!active(requestId, Phase::Downloading) || m_reply != reply) { reply->deleteLater(); return; }
        m_reply = nullptr;
        const QByteArray bytes = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool success = reply->error() == QNetworkReply::NoError && status == 200;
        reply->deleteLater();
        if (!success) {
            fail(QStringLiteral("SYNC_IMAGE_DOWNLOAD_%1").arg(status),
                recovery(status, bytes, status == 401 || status == 403 ? QStringLiteral("The sync server denied image download. Check your sync access token.")
                    : QStringLiteral("The sync server could not provide an image. Check the server response and retry.")),
                responseDetail(reply, bytes.left(16385)), status, transientFailure(status, reply->error())); return;
        }
        if (bytes.isEmpty() || bytes.size() > betterflash::model::maxImageBytes) {
            fail(QStringLiteral("SYNC_IMAGE_DOWNLOAD"), QStringLiteral("An image is empty or exceeds the 20 MiB limit. Sync the originating device, then try again.")); return;
        }
        if (bytes.size() > betterflash::model::maxMediaBytes - m_downloadedBytes) {
            fail(QStringLiteral("SYNC_IMAGE_LIMIT"), QStringLiteral("The sync page exceeds the 64 MiB image download limit. Update the server and sync again.")); return;
        }
        m_downloadedBytes += bytes.size();
        m_phase = Phase::ValidatingImage;
        auto *const watcher = new QFutureWatcher<std::expected<void, QString>>(this);
        connect(watcher, &QFutureWatcher<std::expected<void, QString>>::finished, this, [this, watcher, name, bytes, requestId] {
            const auto valid = watcher->result();
            watcher->deleteLater();
            if (!active(requestId, Phase::ValidatingImage)) return;
            if (!valid) { fail(QStringLiteral("SYNC_IMAGE_FORMAT"), valid.error()); return; }
            const auto preserved = betterflash::model::preserveDamagedMedia(m_mediaDirectory, name);
            if (!preserved) { fail(QStringLiteral("SYNC_IMAGE_STORAGE"), preserved.error()); return; }
            const auto saved = betterflash::model::writeBackupMedia(m_mediaDirectory, {{name, bytes}});
            if (!saved) { fail(QStringLiteral("SYNC_IMAGE_STORAGE"), saved.error()); return; }
            m_phase = Phase::Downloading;
            downloadNext();
        });
        watcher->setFuture(QtConcurrent::run([name, bytes] { return betterflash::model::validateMediaAttachment(name, bytes); }));
        m_status = QStringLiteral("Checking an attached image.");
        emit changed();
    });
    m_status = QStringLiteral("Downloading an attached image.");
    emit changed();
}
void SyncController::finishApply(const QString &requestId, const bool success, const bool hasMore) {
    if (!active(requestId, Phase::Applying)) return;
    if (!success) { fail(QStringLiteral("SYNC_APPLY"), QStringLiteral("Sync could not finish applying or refreshing received changes. Any changes already saved remain saved. See the collection storage error details.")); return; }
    if (m_cancelRequested) {
        resetPending();
        scheduleAutoSync(300000);
        m_status = QStringLiteral("Sync stopped after saving received changes. Sync again to continue.");
        m_error.clear(); m_errorDetail.clear();
        m_syncOutcome = m_conflictPaused ? QStringLiteral("conflicts") : QStringLiteral("idle");
        emit changed();
        return;
    }
    const auto open = responseCount(m_response.value(QStringLiteral("conflictSummary")).toMap().value(QStringLiteral("open")), -1);
    if (open && *open > 0) pauseForConflicts(*open);
    else if ((!open || *open < 0) && m_response.value(QStringLiteral("contentConflictCount")).toLongLong() > 0)
        pauseForConflicts(m_response.value(QStringLiteral("contentConflictCount")).toLongLong());
    if (hasMore || m_batchWasFull) { beginBatch(); return; }
    if (!m_reviewRequest.isEmpty()) {
        m_review=m_response.value("conflictReview").toMap();
        for (const QString &side:{QStringLiteral("earlier"),QStringLiteral("incoming")}) {
            if (!m_review.contains(side)) continue;
            QVariantMap version=m_review.value(side).toMap();
            version.insert("local",version.value("deviceId")==m_batch.value("deviceId"));
            m_review.insert(side,version);
        }
    }
    const QString collectionId = m_collectionId;
    const bool manual = !m_operationAutomatic && !m_operationReview;
    const QString committedKind=m_workspaceKind;
    for (const QString &path:std::as_const(m_submittedDrafts)) {
        QFile draft(path);
        if (draft.exists() && !draft.remove())
            (void)draftFailure("Resolution saved, but the local draft could not be removed at "+path+": "+draft.errorString());
    }
    resetPending();
    m_error.clear(); m_errorDetail.clear();
    m_automaticFailure = false;
    m_outageInProgress = false;
    updateOutageClock(false);
    m_outageActiveMs = 0;
    m_outageReminder = false;
    if (betterflash::model::validUuid(collectionId)) {
        m_pollCollectionId = collectionId;
        m_settings.setValue(stateKey(QStringLiteral("collectionId")), collectionId);
    }
    if (m_operationReview && m_conflictPaused && open && *open == 0) {
        m_openConflictCount = 0;
        m_conflictResolvedRemotely = !m_operationDecision;
        m_localResolutionPending = m_operationDecision;
        m_conflictCheckTimer.stop();
        m_settings.setValue(stateKey(QStringLiteral("openConflicts")), 0);
        m_settings.setValue(stateKey(QStringLiteral("localResolutionPending")), m_localResolutionPending);
    }
    if (manual && open && *open == 0) {
        if (m_requireManualSync) {
            m_requireManualSync = false;
            m_settings.setValue(preferenceKey(QStringLiteral("resetNeedsManual")), false);
            emit configurationChanged();
        }
        m_conflictPaused = false;
        m_conflictResolvedRemotely = false;
        m_localResolutionPending = false;
        m_openConflictCount = 0;
        m_conflictCheckTimer.stop();
        m_settings.setValue(stateKey(QStringLiteral("conflictPaused")), false);
        m_settings.setValue(stateKey(QStringLiteral("localResolutionPending")), false);
        m_settings.setValue(stateKey(QStringLiteral("openConflicts")), 0);
        if (!m_autoReady) {
            m_autoReady = true;
            m_settings.setValue(stateKey(QStringLiteral("automaticReady")), true);
            emit configurationChanged();
        }
    }
    m_lastSync = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    m_settings.setValue(lastSyncKey(m_endpoint), m_lastSync);
    m_retryDelayMs = 60000;
    scheduleAutoSync(300000);
    scheduleConflictCheck(300000);
    if (m_syncNotices.value("summary").toMap().value("open").toLongLong()>0) m_status = QStringLiteral("Collection synced. Content conflicts need review.");
    else if (m_contentConflicts > 0) m_status = QStringLiteral("Collection synced with notices.");
    else if (m_hierarchyResolutions > 0) m_status = QStringLiteral("Collection synced with repaired deck moves.");
    else { m_status = QStringLiteral("Collection synced."); }
    m_syncOutcome = m_conflictPaused ? QStringLiteral("conflicts") : QStringLiteral("success");
    if (m_syncOutcome == QStringLiteral("success")) m_successTimer.start(3000);
    emit changed();
    if (!committedKind.isEmpty()) emit workspaceCommitted(committedKind);
}
void SyncController::setSyncNotices(const QVariantMap &notices) {
    m_syncNotices = notices;
    const auto open = responseCount(notices.value(QStringLiteral("summary")).toMap().value(QStringLiteral("open")), -1);
    if (open && *open > 0) pauseForConflicts(*open);
    m_contentConflicts = notices.value(QStringLiteral("contentConflictCount")).toLongLong();
    m_hierarchyResolutions = notices.value(QStringLiteral("hierarchyResolutionCount")).toLongLong();
    m_conflictedRecords = notices.value(QStringLiteral("records")).toStringList();
    Q_ASSERT(m_contentConflicts >= 0);
    Q_ASSERT(m_hierarchyResolutions >= 0);
    Q_ASSERT(m_conflictedRecords.size() <= 10);
    m_notice.clear();
    if (m_contentConflicts > 0) {
        m_notice = QStringLiteral("SYNC_CONTENT_CONFLICT: %1 saved sync notice(s) since you last marked them read.").arg(m_contentConflicts);
        if (open && *open == 0)
            m_notice += QStringLiteral(" No open conflicts at the last sync. You can mark these notices read.");
        else if (open && *open > 0)
            m_notice += QStringLiteral(" %1 open conflict(s) at the last sync. Review them in Sync settings.").arg(*open);
        if (!m_conflictedRecords.isEmpty()) m_notice += QStringLiteral(" Affected records (up to 10): ") + m_conflictedRecords.join(QStringLiteral(", "));
    }
    if (m_hierarchyResolutions > 0) {
        const QString message = QStringLiteral("SYNC_HIERARCHY_RESOLVED: %1 deck move(s) would have created a cycle or targeted a deleted parent. The server retained a valid parent and preserved both changes in the master ledger.").arg(m_hierarchyResolutions);
        m_notice = m_notice.isEmpty() ? message : m_notice + QLatin1Char(' ') + message;
    }
    emit changed();
}
