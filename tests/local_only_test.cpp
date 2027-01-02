#include "core/actionhistory.h"
#include "core/appcontroller.h"
#include "core/cardmodel.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>

namespace model = betterflash::model;
namespace {
bool idle(AppController &app)
{
    QElapsedTimer timer;timer.start();
    while (app.busy()&&timer.elapsed()<5000) QTest::qWait(10);
    return !app.busy();
}
QVariantMap batch(AppController &app)
{
    QSignalSpy spy(&app,&AppController::syncBatchReady);
    app.requestSyncBatch({});
    if (spy.isEmpty()&&!spy.wait(5000)) return {};
    if (!idle(app)) return {};
    return spy.first().at(0).toMap();
}
bool apply(AppController &app,const QVariantMap &response)
{
    QSignalSpy spy(&app,&AppController::syncApplied);app.applySyncResponse(response);
    if (spy.isEmpty()&&!spy.wait(5000)) return false;
    const bool ok=idle(app)&&spy.first().at(0).toBool();
    if (!ok) qWarning()<<app.lastError();
    return ok;
}
QVariantMap findById(const QVariantList &records,const QString &id)
{
    for (const QVariant &v:records) if (v.toMap().value("id").toString()==id) return v.toMap();
    return {};
}
QVariantMap card(AppController &app,const QString &id) { return findById(app.cards(),id); }
QVariantMap deck(AppController &app,const QString &id) { return findById(app.decks(),id); }
QString addDeck(AppController &app,const QString &name=QStringLiteral("Deck"),const QString &parent={})
{
    QSet<QString> existing;for (const QVariant &v:app.decks()) existing.insert(v.toMap().value("id").toString());
    app.createDeck(name,{},parent);if (!idle(app)) return {};
    for (const QVariant &v:app.decks()) if (!existing.contains(v.toMap().value("id").toString())) return v.toMap().value("id").toString();
    qWarning()<<app.lastError();return {};
}
QString addCard(AppController &app,const QString &deckId,const QString &front=QStringLiteral("Question"),bool localOnly=false)
{
    QSet<QString> existing;for (const QVariant &v:app.cards()) existing.insert(v.toMap().value("id").toString());
    app.saveCard({},deckId,"basic",front,"Answer",{},1,{},localOnly);if (!idle(app)) return {};
    for (const QVariant &v:app.cards()) if (!existing.contains(v.toMap().value("id").toString())) return v.toMap().value("id").toString();
    qWarning()<<app.lastError();return {};
}
bool edit(AppController &app,const QString &id,const QString &front,bool localOnlyArgument=false)
{
    const QVariantMap current=card(app,id);
    app.saveCard(id,current.value("deckId").toString(),"basic",front,"Answer",{},1,{},localOnlyArgument);
    return idle(app)&&app.lastError().isEmpty();
}
bool own(const QVariantMap &record) { return record.value("localOnly").toBool(); }
bool effective(const QVariantMap &record) { return record.value("localOnlyEffective").toBool(); }
struct DatabaseAccess {
    const QString name=model::uuid();
    QSqlDatabase db=QSqlDatabase::addDatabase("QSQLITE",name);
    explicit DatabaseAccess(const QString &path) {db.setDatabaseName(path);if (!db.open()) qFatal("Test storage access failed");}
    ~DatabaseAccess() {db.close();db=QSqlDatabase();QSqlDatabase::removeDatabase(name);}
    bool run(const QString &sql) {QSqlQuery q(db);return q.exec(sql);}
    int count(const QString &table) {QSqlQuery q(db);if (!q.exec("SELECT COUNT(*) FROM "+table)||!q.next()) return -1;return q.value(0).toInt();}
    int userVersion() {QSqlQuery q(db);if (!q.exec("PRAGMA user_version")||!q.next()) return -1;return q.value(0).toInt();}
};
QJsonObject readJson(const QString &path)
{QFile file(path);if (!file.open(QIODevice::ReadOnly)) return {};return QJsonDocument::fromJson(file.readAll()).object();}
bool writeJson(const QString &path,const QJsonObject &object)
{QFile file(path);if (!file.open(QIODevice::WriteOnly)) return false;const QByteArray bytes=QJsonDocument(object).toJson();return file.write(bytes)==bytes.size();}

struct FakeServer {
    QVariantList log;
    QSet<QString> ids;
    void append(const QVariantMap &event)
    {
        if (ids.contains(event.value("id").toString())) return;
        ids.insert(event.value("id").toString());
        log.append(QVariantMap{{"seq",static_cast<qint64>(log.size()+1)},{"event",event}});
    }
    QVariantMap exchange(const QVariantMap &request)
    {
        QVariantList accepted;
        for (const QVariant &v:request.value("events").toList()) {append(v.toMap());accepted.append(v.toMap().value("id"));}
        const qint64 since=request.value("cursor").toLongLong();
        QVariantList events;
        for (const QVariant &v:log) if (v.toMap().value("seq").toLongLong()>since&&events.size()<100) events.append(v);
        const qint64 cursor=events.isEmpty()?since:events.last().toMap().value("seq").toLongLong();
        return {{"acceptedIds",accepted},{"events",events},{"cursor",cursor},{"hasMore",cursor<log.size()},{"requestId",request.value("requestId")}};
    }
};
bool exchange(AppController &app,FakeServer &server) { return apply(app,server.exchange(batch(app))); }
QVariantMap syncEvent(const QString &type,const QVariantMap &payload)
{return {{"id",model::uuid()},{"deviceId",model::uuid()},{"type",type},{"payload",payload},{"createdAt",model::nowUtc()}};}
// Delivers one remote event at the next server sequence without acknowledging local uploads.
bool deliver(AppController &app,const QString &type,const QVariantMap &payload)
{
    const QVariantMap request=batch(app);
    const qint64 seq=request.value("cursor").toLongLong()+1;
    return apply(app,{{"acceptedIds",QVariantList{}},{"events",QVariantList{QVariantMap{{"seq",seq},{"event",syncEvent(type,payload)}}}},
        {"cursor",seq},{"hasMore",false},{"requestId",request.value("requestId")}});
}
// The record a remote device would send: mark omitted, or set to an explicit value.
QVariantMap remoteRecord(QVariantMap record,const QVariant &mark={})
{
    if (mark.isValid()) record.insert("localOnly",mark); else record.remove("localOnly");
    return record;
}
bool deliverCard(AppController &app,const QVariantMap &source,const QVariant &mark,const QString &front)
{
    QVariantMap record=remoteRecord(source,mark);record.insert("front",front);
    return deliver(app,"card.upsert",{{"card",record},{"variants",source.value("variants")}});
}
bool deliverDeck(AppController &app,const QVariantMap &source,const QVariant &mark,const QString &name)
{
    QVariantMap record=remoteRecord(source,mark);record.insert("name",name);
    return deliver(app,"deck.upsert",{{"deck",record}});
}
bool undoRedo(AppController &app,ActionHistory &history,bool redo)
{
    QSignalSpy applied(&app,&AppController::historyApplied);
    if (redo) history.redo(); else history.undo();
    if (applied.isEmpty()&&!applied.wait(5000)) return false;
    return idle(app)&&applied.first().at(2).toBool();
}
QString createCheckpoint(AppController &app,const QString &deckId)
{
    QSignalSpy ready(&app,&AppController::deckCheckpointsReady);
    app.loadDeckCheckpoints(deckId,"load");
    if (ready.isEmpty()&&!ready.wait(5000)) return {};
    if (!idle(app)) return {};
    const QString token=ready.first().at(1).toMap().value("preview").toMap().value("token").toString();
    QSignalSpy finished(&app,&AppController::deckCheckpointFinished);
    app.createDeckCheckpoint(deckId,"note","summary",token,"create");
    if (finished.isEmpty()&&!finished.wait(5000)) return {};
    if (!idle(app)||!finished.first().at(3).toBool()) {qWarning()<<app.lastError();return {};}
    return finished.first().at(1).toString();
}
bool restoreCheckpoint(AppController &app,const QString &deckId,const QString &checkpointId)
{
    QSignalSpy ready(&app,&AppController::checkpointChangesReady);
    app.loadCheckpointChanges(deckId,checkpointId,"changes");
    if (ready.isEmpty()&&!ready.wait(5000)) return false;
    if (!idle(app)) return false;
    const QString token=ready.first().at(2).toMap().value("token").toString();
    QSignalSpy finished(&app,&AppController::deckCheckpointFinished);
    app.restoreDeckCheckpoint(deckId,checkpointId,token,"restore");
    if (finished.isEmpty()&&!finished.wait(5000)) return false;
    const bool ok=idle(app)&&finished.first().at(3).toBool();
    if (!ok) qWarning()<<app.lastError();
    return ok;
}
}

class LocalOnlyTest final : public QObject {
    Q_OBJECT
private slots:
    void schemaTenMigrationLeavesRecordsUnmarkedAndIntact();
    void togglesPersistAndSyncInTheSameOperation();
    void syncResetPreservesDeletedCardPrivacy();
    void failedResetRetainsPendingChanges();
    void legacyPendingEditsKeepTheirPredecessorsAcrossBatches();
    void deckDependenciesKeepRealPredecessorAcrossBatches();
    void deckDependencyAfterDeletionEstablishesHead();
    void failedOutboxWriteLeavesTheMarkUnchanged();
    void undoAndRedoFollowTheMarkAcrossDevices();
    void newCardArgumentOnlyMarksNewCards();
    void inheritanceFollowsTheDeckHierarchy();
    void editingKeepsMarks();
    void unreadableStoredMarkStaysProtected();
    void effectiveDecksFailClosed();
    void remoteEventsNeverClearAMarkImplicitly();
    void pendingLocalMarkSurvivesOlderRemoteChanges();
    void pendingContentEditDoesNotDelayARemoteMark();
    void concurrentChangesConvergeInEitherServerOrder_data();
    void concurrentChangesConvergeInEitherServerOrder();
    void earlierUndoCannotClearARemoteMark();
    void undoOfADeletionRestoresTheMark();
    void checkpointRestoreKeepsCurrentMarks();
    void checkpointRestoreKeepsTheMarkOfADeletedCard();
    void portableFormatEightRoundTripsAndSevenImports();
    void atomicReplacementsInheritTheMark();
    void remoteRestoresKeepTheMarkOfADeletedRecord();
    void checkpointRestoreKeepsProtectionFromADeletedOrLeftSubdeck();
    void importAppliesAMarkToAnIdenticalRecord();
};

void LocalOnlyTest::schemaTenMigrationLeavesRecordsUnmarkedAndIntact()
{
    QTemporaryDir directory;QVERIFY(directory.isValid());
    QString deckId,cardId;QVariantList cards,decks,history;
    {
        AppController app(directory.path());QVERIFY(idle(app));
        deckId=addDeck(app);cardId=addCard(app,deckId);QVERIFY(!cardId.isEmpty());
        app.startReview(deckId);QVERIFY(idle(app));app.revealAnswer();QVERIFY(idle(app));app.grade(3);QVERIFY(idle(app));
        app.stopReview();QVERIFY(idle(app));
        cards=app.cards();decks=app.decks();history=app.history();QCOMPARE(history.size(),1);
    }
    {
        struct DatabaseAccess db(QDir(directory.path()).filePath("betterflash.sqlite"));
        QVERIFY(db.run("DROP TRIGGER remember_deck_local_only"));QVERIFY(db.run("DROP TRIGGER remember_card_local_only"));
        QVERIFY(db.run("DROP TABLE deleted_local_only"));
        QVERIFY(db.run("ALTER TABLE decks DROP COLUMN local_only"));
        QVERIFY(db.run("ALTER TABLE notes DROP COLUMN local_only"));
        QVERIFY(db.run("PRAGMA user_version=10"));
    }
    AppController app(directory.path());QVERIFY(idle(app));QVERIFY2(app.lastError().isEmpty(),qPrintable(app.lastError().value("detail").toString()));
    struct DatabaseAccess db(app.storagePath());QCOMPARE(db.userVersion(),11);
    QVERIFY(!own(card(app,cardId)));QVERIFY(!effective(card(app,cardId)));
    QVERIFY(!own(deck(app,deckId)));QVERIFY(!effective(deck(app,deckId)));
    QCOMPARE(app.cards(),cards);QCOMPARE(app.decks(),decks);QCOMPARE(app.history(),history);
    app.setCardLocalOnly(cardId,true);QVERIFY(idle(app));QVERIFY(own(card(app,cardId)));
}

void LocalOnlyTest::togglesPersistAndSyncInTheSameOperation()
{
    QTemporaryDir directory;QString deckId,cardId;FakeServer server;
    {
        AppController app(directory.path());QVERIFY(idle(app));
        deckId=addDeck(app);cardId=addCard(app,deckId);QVERIFY(exchange(app,server));
        QVERIFY(batch(app).value("events").toList().isEmpty());
        app.setCardLocalOnly(cardId,true);QVERIFY(idle(app));
        QVariantList events=batch(app).value("events").toList();QCOMPARE(events.size(),1);
        QCOMPARE(events.first().toMap().value("type").toString(),QStringLiteral("card.upsert"));
        QCOMPARE(events.first().toMap().value("payload").toMap().value("card").toMap().value("localOnly"),QVariant(true));
        app.setDeckLocalOnly(deckId,true);QVERIFY(idle(app));
        events=batch(app).value("events").toList();QCOMPARE(events.size(),2);
        QCOMPARE(events.last().toMap().value("payload").toMap().value("deck").toMap().value("localOnly"),QVariant(true));
        // Repeating a setting changes nothing and sends nothing.
        app.setDeckLocalOnly(deckId,true);QVERIFY(idle(app));
        QCOMPARE(batch(app).value("events").toList().size(),2);
    }
    AppController app(directory.path());QVERIFY(idle(app));
    QVERIFY(own(card(app,cardId)));QVERIFY(own(deck(app,deckId)));
    QVERIFY(effective(card(app,cardId)));QVERIFY(effective(deck(app,deckId)));
    QVERIFY(exchange(app,server));
    app.setCardLocalOnly(cardId,false);QVERIFY(idle(app));
    const QVariantList events=batch(app).value("events").toList();QCOMPARE(events.size(),1);
    QCOMPARE(events.first().toMap().value("payload").toMap().value("card").toMap().value("localOnly"),QVariant(false));
    QVERIFY(!own(card(app,cardId)));QVERIFY(effective(card(app,cardId)));
}

void LocalOnlyTest::failedOutboxWriteLeavesTheMarkUnchanged()
{
    QTemporaryDir directory;AppController app(directory.path());QVERIFY(idle(app));
    const QString deckId=addDeck(app),cardId=addCard(app,deckId);
    app.setCardLocalOnly(cardId,true);QVERIFY(idle(app));
    struct DatabaseAccess db(app.storagePath());
    QVERIFY(db.run("CREATE TRIGGER fail_outbox BEFORE INSERT ON sync_outbox BEGIN SELECT RAISE(ABORT,'outbox failure'); END"));
    const int pending=db.count("sync_outbox");
    app.setDeckLocalOnly(deckId,true);QVERIFY(idle(app));
    QCOMPARE(app.lastError().value("code").toString(),QStringLiteral("LOCAL_ONLY_SAVE"));
    QVERIFY(!own(deck(app,deckId)));
    app.setCardLocalOnly(cardId,false);QVERIFY(idle(app));
    QCOMPARE(app.lastError().value("code").toString(),QStringLiteral("LOCAL_ONLY_SAVE"));
    QVERIFY(own(card(app,cardId)));QCOMPARE(db.count("sync_outbox"),pending);
}

void LocalOnlyTest::undoAndRedoFollowTheMarkAcrossDevices()
{
    QTemporaryDir aDirectory,bDirectory;AppController a(aDirectory.path()),b(bDirectory.path());QVERIFY(idle(a));QVERIFY(idle(b));FakeServer server;
    const QString deckId=addDeck(a),cardId=addCard(a,deckId);
    ActionHistory history(&a);
    a.setCardLocalOnly(cardId,true);QVERIFY(idle(a));a.setDeckLocalOnly(deckId,true);QVERIFY(idle(a));
    const auto converged=[&](bool cardMark,bool deckMark) {
        return exchange(a,server)&&exchange(b,server)&&own(card(b,cardId))==cardMark&&own(deck(b,deckId))==deckMark
            &&own(card(a,cardId))==cardMark&&own(deck(a,deckId))==deckMark;
    };
    QVERIFY(converged(true,true));
    QVERIFY(undoRedo(a,history,false));QVERIFY(!own(deck(a,deckId)));QVERIFY(converged(true,false));
    QVERIFY(undoRedo(a,history,false));QVERIFY(!own(card(a,cardId)));QVERIFY(converged(false,false));
    QVERIFY(undoRedo(a,history,true));QVERIFY(converged(true,false));
    QVERIFY(undoRedo(a,history,true));QVERIFY(converged(true,true));
}

void LocalOnlyTest::newCardArgumentOnlyMarksNewCards()
{
    QTemporaryDir directory;AppController app(directory.path());QVERIFY(idle(app));const QString deckId=addDeck(app);
    const QString marked=addCard(app,deckId,"Private",true),open=addCard(app,deckId,"Public");
    QVERIFY(own(card(app,marked)));QVERIFY(effective(card(app,marked)));QVERIFY(!own(card(app,open)));
    QVERIFY(edit(app,marked,"Private edited",false));QVERIFY(own(card(app,marked)));
    QVERIFY(edit(app,open,"Public edited",true));QVERIFY(!own(card(app,open)));
}

void LocalOnlyTest::inheritanceFollowsTheDeckHierarchy()
{
    QTemporaryDir directory;AppController app(directory.path());QVERIFY(idle(app));
    const QString root=addDeck(app,"Root"),middle=addDeck(app,"Middle",root),leaf=addDeck(app,"Leaf",middle),other=addDeck(app,"Other");
    const QString inherited=addCard(app,leaf,"Inherited"),explicitly=addCard(app,leaf,"Explicit",true);
    const QString outside=addCard(app,other,"Outside"),above=addCard(app,root,"Above");
    app.setDeckLocalOnly(middle,true);QVERIFY(idle(app));
    QVERIFY(!effective(deck(app,root)));QVERIFY(!effective(card(app,above)));QVERIFY(!effective(card(app,outside)));
    QVERIFY(effective(deck(app,middle)));QVERIFY(effective(deck(app,leaf)));QVERIFY(!own(deck(app,leaf)));
    QVERIFY(effective(card(app,inherited)));QVERIFY(!own(card(app,inherited)));
    const QString later=addCard(app,leaf,"Later");QVERIFY(effective(card(app,later)));

    app.moveCards({inherited,explicitly},other);QVERIFY(idle(app));
    QVERIFY(!effective(card(app,inherited)));QVERIFY(!own(card(app,inherited)));
    QVERIFY(effective(card(app,explicitly)));QVERIFY(own(card(app,explicitly)));
    app.moveCards({inherited},leaf);QVERIFY(idle(app));QVERIFY(effective(card(app,inherited)));

    QVERIFY(app.moveDeck(leaf,other));QVERIFY(idle(app));
    QVERIFY(!effective(deck(app,leaf)));QVERIFY(!effective(card(app,inherited)));
    QVERIFY(app.moveDeck(leaf,middle));QVERIFY(idle(app));QVERIFY(effective(card(app,inherited)));
}

void LocalOnlyTest::editingKeepsMarks()
{
    QTemporaryDir directory;AppController app(directory.path());QVERIFY(idle(app));
    const QString parent=addDeck(app,"Parent"),deckId=addDeck(app,"Marked"),cardId=addCard(app,deckId,"Question",true);
    app.setDeckLocalOnly(deckId,true);QVERIFY(idle(app));
    app.updateDeck(deckId,"Renamed","Description",parent);QVERIFY(idle(app));
    QCOMPARE(deck(app,deckId).value("name").toString(),QStringLiteral("Renamed"));QVERIFY(own(deck(app,deckId)));
    QVERIFY(app.setDeckTagVocabulary(deckId,{"topic"},"tags",{}));QVERIFY(idle(app));QVERIFY(own(deck(app,deckId)));
    QVERIFY(app.moveDeck(deckId,{}));QVERIFY(idle(app));QVERIFY(own(deck(app,deckId)));
    QVERIFY(edit(app,cardId,"Edited"));QVERIFY(own(card(app,cardId)));
    app.resetCard(cardId);QVERIFY(idle(app));QVERIFY(own(card(app,cardId)));
    app.resetDeck(deckId);QVERIFY(idle(app));QVERIFY(own(card(app,cardId)));
    app.startReview(deckId);QVERIFY(idle(app));QVERIFY(effective(app.currentCard()));
    app.revealAnswer();QVERIFY(idle(app));app.grade(3);QVERIFY(idle(app));QVERIFY(own(card(app,cardId)));
}

void LocalOnlyTest::unreadableStoredMarkStaysProtected()
{
    QTemporaryDir directory;QString cardId,deckId;
    {
        AppController app(directory.path());QVERIFY(idle(app));deckId=addDeck(app);cardId=addCard(app,deckId);
    }
    {
        struct DatabaseAccess db(QDir(directory.path()).filePath("betterflash.sqlite"));
        QVERIFY(db.run("PRAGMA ignore_check_constraints=ON"));
        QVERIFY(db.run("UPDATE notes SET local_only='damaged'"));
    }
    AppController app(directory.path());QVERIFY(idle(app));
    QVERIFY(own(card(app,cardId)));QVERIFY(effective(card(app,cardId)));
}

void LocalOnlyTest::effectiveDecksFailClosed()
{
    const auto make=[](const QString &id,const QString &parent,bool mark=false) {
        struct model::Deck record{id,id,{},{},parent};record.localOnly=mark;return record;
    };
    QCOMPARE(model::effectiveLocalOnlyDecks({make("a","missing"),make("b","c"),make("c","b")}),QSet<QString>{});
    const QList<struct model::Deck> decks{make("marked",{},true),make("child","marked"),make("grandchild","child"),
        make("open",{}),make("openChild","open"),make("orphan","missing"),make("underOrphan","orphan"),
        make("first","second"),make("second","first"),make("intoCycle","first"),make("self","self")};
    const QSet<QString> expected{"marked","child","grandchild","orphan","underOrphan","first","second","intoCycle","self"};
    QCOMPARE(model::effectiveLocalOnlyDecks(decks),expected);
    QList<struct model::Deck> reversed(decks.crbegin(),decks.crend());
    QCOMPARE(model::effectiveLocalOnlyDecks(reversed),expected);
}

void LocalOnlyTest::remoteEventsNeverClearAMarkImplicitly()
{
    QTemporaryDir directory;AppController app(directory.path());QVERIFY(idle(app));FakeServer server;
    const QString deckId=addDeck(app),cardId=addCard(app,deckId);QVERIFY(exchange(app,server));
    const QVariantMap originalDeck=deck(app,deckId),originalCard=card(app,cardId);
    QVERIFY(deliverCard(app,originalCard,true,"Marked remotely"));
    QVERIFY(deliverDeck(app,originalDeck,true,"Marked deck"));
    QVERIFY(own(card(app,cardId)));QVERIFY(own(deck(app,deckId)));
    QVERIFY(deliverCard(app,originalCard,{},"Stale edit"));
    QVERIFY(deliverDeck(app,originalDeck,{},"Stale deck"));
    QCOMPARE(card(app,cardId).value("front").toString(),QStringLiteral("Stale edit"));
    QCOMPARE(deck(app,deckId).value("name").toString(),QStringLiteral("Stale deck"));
    QVERIFY(own(card(app,cardId)));QVERIFY(own(deck(app,deckId)));
    QVERIFY(deliverCard(app,originalCard,false,"Unmarked remotely"));
    QVERIFY(deliverDeck(app,originalDeck,false,"Unmarked deck"));
    QVERIFY(!own(card(app,cardId)));QVERIFY(!own(deck(app,deckId)));QVERIFY(!effective(card(app,cardId)));
    // A mark that is not a boolean rejects the whole response.
    QVERIFY(!deliverCard(app,originalCard,QStringLiteral("false"),"Malformed"));
    QCOMPARE(card(app,cardId).value("front").toString(),QStringLiteral("Unmarked remotely"));
}

void LocalOnlyTest::pendingLocalMarkSurvivesOlderRemoteChanges()
{
    QTemporaryDir directory;AppController app(directory.path());QVERIFY(idle(app));FakeServer server;
    const QString deckId=addDeck(app),cardId=addCard(app,deckId);QVERIFY(exchange(app,server));
    const QVariantMap originalDeck=deck(app,deckId),originalCard=card(app,cardId);
    app.setCardLocalOnly(cardId,true);QVERIFY(idle(app));app.setDeckLocalOnly(deckId,true);QVERIFY(idle(app));
    server.append(syncEvent("card.upsert",{{"card",remoteRecord(originalCard,false)},{"variants",originalCard.value("variants")}}));
    server.append(syncEvent("deck.upsert",{{"deck",remoteRecord(originalDeck,false)}}));
    const QVariantMap request=batch(app);
    // The older remote changes arrive before the echoes of the local marks.
    QVariantMap response=server.exchange(request);QVERIFY(apply(app,response));
    QVERIFY(own(card(app,cardId)));QVERIFY(own(deck(app,deckId)));
    QTemporaryDir peerDirectory;AppController peer(peerDirectory.path());QVERIFY(idle(peer));QVERIFY(exchange(peer,server));
    QVERIFY(own(card(peer,cardId)));QVERIFY(own(deck(peer,deckId)));
}

void LocalOnlyTest::pendingContentEditDoesNotDelayARemoteMark()
{
    QTemporaryDir directory;AppController app(directory.path());QVERIFY(idle(app));FakeServer server;
    const QString deckId=addDeck(app),cardId=addCard(app,deckId);QVERIFY(exchange(app,server));
    const QVariantMap originalCard=card(app,cardId);
    QVERIFY(edit(app,cardId,"Unsent local edit"));
    QVERIFY(deliverCard(app,originalCard,true,"Remote content"));
    QVERIFY(own(card(app,cardId)));
    QCOMPARE(card(app,cardId).value("front").toString(),QStringLiteral("Unsent local edit"));
}

void LocalOnlyTest::concurrentChangesConvergeInEitherServerOrder_data()
{
    QTest::addColumn<bool>("startMarked");QTest::addColumn<bool>("markerFirst");QTest::addColumn<bool>("expected");
    QTest::newRow("mark then stale edit")<<false<<true<<true;
    QTest::newRow("stale edit then mark")<<false<<false<<true;
    // A marked device restates the mark with its edit, so the later server entry wins.
    QTest::newRow("unmark then edit from a marked device")<<true<<true<<true;
    QTest::newRow("edit from a marked device then unmark")<<true<<false<<false;
}

void LocalOnlyTest::concurrentChangesConvergeInEitherServerOrder()
{
    QFETCH(bool,startMarked);QFETCH(bool,markerFirst);QFETCH(bool,expected);
    QTemporaryDir aDirectory,bDirectory,cDirectory;AppController a(aDirectory.path()),b(bDirectory.path());QVERIFY(idle(a));QVERIFY(idle(b));FakeServer server;
    const QString deckId=addDeck(a),cardId=addCard(a,deckId);
    if (startMarked) {a.setCardLocalOnly(cardId,true);QVERIFY(idle(a));}
    QVERIFY(exchange(a,server));QVERIFY(exchange(b,server));QCOMPARE(own(card(b,cardId)),startMarked);
    a.setCardLocalOnly(cardId,!startMarked);QVERIFY(idle(a));
    QVERIFY(edit(b,cardId,"Edited elsewhere"));
    AppController &first=markerFirst?a:b,&second=markerFirst?b:a;
    QVERIFY(exchange(first,server));QVERIFY(exchange(second,server));QVERIFY(exchange(first,server));
    QCOMPARE(own(card(a,cardId)),expected);QCOMPARE(own(card(b,cardId)),expected);
    // Record content follows server order: a mark change carries the marker's copy of the card.
    const QString front=markerFirst?QStringLiteral("Edited elsewhere"):QStringLiteral("Question");
    QCOMPARE(card(a,cardId).value("front").toString(),front);
    QCOMPARE(card(b,cardId).value("front").toString(),front);
    AppController c(cDirectory.path());QVERIFY(idle(c));QVERIFY(exchange(c,server));
    QCOMPARE(own(card(c,cardId)),expected);
}

void LocalOnlyTest::earlierUndoCannotClearARemoteMark()
{
    QTemporaryDir directory;AppController app(directory.path());QVERIFY(idle(app));FakeServer server;
    const QString deckId=addDeck(app),cardId=addCard(app,deckId);QVERIFY(exchange(app,server));
    ActionHistory history(&app);
    QVERIFY(edit(app,cardId,"Edited"));QVERIFY(exchange(app,server));
    QVERIFY(deliverCard(app,card(app,cardId),true,"Edited"));QVERIFY(own(card(app,cardId)));
    QSignalSpy applied(&app,&AppController::historyApplied);history.undo();
    QVERIFY(!applied.isEmpty()||applied.wait(5000));QVERIFY(idle(app));
    QVERIFY(own(card(app,cardId)));
}

void LocalOnlyTest::undoOfADeletionRestoresTheMark()
{
    QTemporaryDir aDirectory,bDirectory;AppController a(aDirectory.path()),b(bDirectory.path());QVERIFY(idle(a));QVERIFY(idle(b));FakeServer server;
    const QString deckId=addDeck(a),cardId=addCard(a,deckId,"Question",true);
    QVERIFY(exchange(a,server));QVERIFY(exchange(b,server));
    ActionHistory history(&a);
    a.deleteCard(cardId);QVERIFY(idle(a));QVERIFY(exchange(a,server));QVERIFY(exchange(b,server));QVERIFY(card(b,cardId).isEmpty());
    QVERIFY(undoRedo(a,history,false));QVERIFY(own(card(a,cardId)));
    QVERIFY(exchange(a,server));QVERIFY(exchange(b,server));
    QVERIFY(!card(b,cardId).isEmpty());QVERIFY(own(card(b,cardId)));
}

void LocalOnlyTest::checkpointRestoreKeepsCurrentMarks()
{
    QTemporaryDir aDirectory,bDirectory;AppController a(aDirectory.path()),b(bDirectory.path());QVERIFY(idle(a));QVERIFY(idle(b));FakeServer server;
    const QString root=addDeck(a,"Root"),child=addDeck(a,"Child",root),cardId=addCard(a,child,"Before");
    QVERIFY(exchange(a,server));
    const QString checkpoint=createCheckpoint(a,root);QVERIFY(!checkpoint.isEmpty());
    QVERIFY(edit(a,cardId,"After"));
    a.setCardLocalOnly(cardId,true);QVERIFY(idle(a));a.setDeckLocalOnly(child,true);QVERIFY(idle(a));
    a.setDeckLocalOnly(root,true);QVERIFY(idle(a));
    QVERIFY(restoreCheckpoint(a,root,checkpoint));
    QCOMPARE(card(a,cardId).value("front").toString(),QStringLiteral("Before"));
    QVERIFY(own(card(a,cardId)));QVERIFY(own(deck(a,child)));QVERIFY(own(deck(a,root)));
    QVERIFY(exchange(a,server));QVERIFY(exchange(b,server));
    QCOMPARE(card(b,cardId).value("front").toString(),QStringLiteral("Before"));
    QVERIFY(own(card(b,cardId)));QVERIFY(own(deck(b,child)));QVERIFY(own(deck(b,root)));
}

void LocalOnlyTest::checkpointRestoreKeepsTheMarkOfADeletedCard()
{
    QTemporaryDir directory;AppController app(directory.path());QVERIFY(idle(app));
    const QString deckId=addDeck(app),cardId=addCard(app,deckId);
    const QString checkpoint=createCheckpoint(app,deckId);QVERIFY(!checkpoint.isEmpty());
    app.setCardLocalOnly(cardId,true);QVERIFY(idle(app));
    app.deleteCard(cardId);QVERIFY(idle(app));QVERIFY(card(app,cardId).isEmpty());
    QVERIFY(restoreCheckpoint(app,deckId,checkpoint));
    QVERIFY(!card(app,cardId).isEmpty());
    QVERIFY2(own(card(app,cardId)),"The card was marked when it was deleted and returned unmarked.");
}

void LocalOnlyTest::deckDependenciesKeepRealPredecessorAcrossBatches()
{
    QTemporaryDir directory;
    AppController app(directory.path());
    QVERIFY(idle(app));
    const QString deckId=addDeck(app),cardId=addCard(app,deckId);
    QVERIFY(!cardId.isEmpty());
    QVERIFY(!addCard(app,deckId,"Second card").isEmpty());
    for (int i=0;i<102;++i) QVERIFY(edit(app,cardId,QStringLiteral("Edit %1").arg(i)));
    app.updateDeck(deckId,"Updated deck");QVERIFY(idle(app));
    QStringList deckIds;
    {
        struct DatabaseAccess db(app.storagePath());
        QSqlQuery query(db.db);
        query.prepare("SELECT o.id,c.previous_id FROM sync_outbox o JOIN change_origins c USING(id) "
                      "WHERE o.target_type='deck' AND o.target_id=? ORDER BY o.position");
        query.addBindValue(deckId);QVERIFY(query.exec());
        QString lastPrevious;
        while (query.next()) {deckIds.append(query.value(0).toString());lastPrevious=query.value(1).toString();}
        QVERIFY(deckIds.size()>=3);
        QCOMPARE(lastPrevious,deckIds.first());
        QVERIFY(db.run("UPDATE change_origins SET previous_id=NULL"));
    }
    const QVariantMap first=batch(app);
    QCOMPARE(first.value("events").toList().size(),100);
    FakeServer server;
    QVERIFY(apply(app,server.exchange(first)));
    const QVariantMap second=batch(app);
    const QString finalId=deckIds.last();
    QCOMPARE(second.value("changeOrigins").toMap().value(finalId).toMap().value("previousId").toString(),deckIds.first());
}

void LocalOnlyTest::deckDependencyAfterDeletionEstablishesHead()
{
    QTemporaryDir directory;
    AppController app(directory.path());
    QVERIFY(idle(app));
    const QString deckId=addDeck(app);
    QVERIFY(!deckId.isEmpty());
    for (int i=0;i<4;++i) {app.updateDeck(deckId,QStringLiteral("Deck %1").arg(i));QVERIFY(idle(app));}
    QStringList ids;
    {
        struct DatabaseAccess db(app.storagePath());
        QSqlQuery query(db.db);
        query.prepare("SELECT id FROM sync_outbox WHERE target_type='deck' AND target_id=? ORDER BY position");
        query.addBindValue(deckId);QVERIFY(query.exec());
        while (query.next()) ids.append(query.value(0).toString());
        QCOMPARE(ids.size(),5);
        QSqlQuery change(db.db);
        change.prepare("UPDATE sync_outbox SET event_type='deck.delete',payload=json_object('id',?) WHERE id=?");
        change.addBindValue(deckId);change.addBindValue(ids.at(1));QVERIFY(change.exec());
        change.prepare("UPDATE sync_outbox SET payload=json_set(payload,'$.restore',json('true'),'$.restoreDependency',json('true')) WHERE id=?");
        change.addBindValue(ids.at(2));QVERIFY(change.exec());
        change.bindValue(0,ids.at(3));QVERIFY(change.exec());
        QVERIFY(db.run("UPDATE change_origins SET previous_id=NULL"));
    }
    const QVariantMap origins=batch(app).value("changeOrigins").toMap();
    QCOMPARE(origins.value(ids.last()).toMap().value("previousId").toString(),ids.at(2));
}

void LocalOnlyTest::legacyPendingEditsKeepTheirPredecessorsAcrossBatches()
{
    QTemporaryDir directory;
    AppController app(directory.path());
    QVERIFY(idle(app));
    const QString deckId=addDeck(app), cardId=addCard(app,deckId);
    QVERIFY(!cardId.isEmpty());
    for (int i=0;i<102;++i) QVERIFY(edit(app,cardId,QStringLiteral("Edit %1").arg(i)));
    {
        struct DatabaseAccess db(app.storagePath());
        QVERIFY(db.run("UPDATE change_origins SET previous_id=NULL"));
    }
    const QVariantMap first=batch(app);
    QCOMPARE(first.value("events").toList().size(),100);
    const QVariantList events=first.value("events").toList();
    const QVariantMap previous=events.at(99).toMap();
    QCOMPARE(previous.value("type").toString(),QStringLiteral("card.upsert"));
    FakeServer server;
    QVERIFY(apply(app,server.exchange(first)));
    const QVariantMap second=batch(app);
    const QVariantList remainder=second.value("events").toList();
    QVERIFY(!remainder.isEmpty());
    const QString current=remainder.first().toMap().value("id").toString();
    QCOMPARE(second.value("changeOrigins").toMap().value(current).toMap().value("previousId").toString(),
             previous.value("id").toString());
    QCOMPARE(second.value("changeOrigins").toMap().value(current).toMap().value("cursor").toLongLong(),0);
}

void LocalOnlyTest::failedResetRetainsPendingChanges()
{
    QTemporaryDir directory;
    AppController app(directory.path());
    QVERIFY(idle(app));
    const QString deckId=addDeck(app);
    const QString cardId=addCard(app,deckId,"Preserve me",true);
    QVERIFY(!cardId.isEmpty());
    const QVariantMap before=batch(app);
    QVERIFY(!before.value("events").toList().isEmpty());
    struct DatabaseAccess db(app.storagePath());
    QVERIFY(db.run("CREATE TRIGGER fail_seed BEFORE INSERT ON sync_outbox WHEN NEW.event_type='card.upsert' "
                   "BEGIN SELECT RAISE(ABORT,'failed seed write'); END"));
    QSignalSpy reset(&app,&AppController::syncConnectionReset);
    app.resetSyncConnection(model::uuid());
    QVERIFY(idle(app));
    QCOMPARE(reset.size(),1);
    QVERIFY(reset.first().at(1).toString().contains("failed seed write"));
    const QVariantMap after=batch(app);
    QCOMPARE(after.value("events"),before.value("events"));
    QCOMPARE(after.value("changeOrigins"),before.value("changeOrigins"));
    QVERIFY(!after.contains("seedEmptyCollection"));
    QVERIFY(effective(card(app,cardId)));
}

void LocalOnlyTest::syncResetPreservesDeletedCardPrivacy()
{
    QTemporaryDir directory;
    AppController app(directory.path());
    QVERIFY(idle(app));
    const QString deckId=addDeck(app),cardId=addCard(app,deckId);
    QVERIFY(!deckId.isEmpty()); QVERIFY(!cardId.isEmpty());
    const QString checkpoint=createCheckpoint(app,deckId);
    QVERIFY(!checkpoint.isEmpty());
    app.setCardLocalOnly(cardId,true); QVERIFY(idle(app));
    app.deleteCard(cardId); QVERIFY(idle(app));
    QVERIFY(card(app,cardId).isEmpty());

    const QString requestId=model::uuid();
    QSignalSpy reset(&app,&AppController::syncConnectionReset);
    app.resetSyncConnection(requestId);
    if (reset.isEmpty()) QVERIFY(reset.wait(10000));
    QCOMPARE(reset.size(),1);
    QCOMPARE(reset.first().at(0).toString(),requestId);
    QVERIFY2(reset.first().at(1).toString().isEmpty(),qPrintable(reset.first().at(1).toString()));
    QVERIFY(idle(app));
    QVERIFY(restoreCheckpoint(app,deckId,checkpoint));
    QVERIFY(!card(app,cardId).isEmpty());
    QVERIFY2(own(card(app,cardId)),"The restored card lost its local-only protection during sync reset.");
    QVERIFY(effective(card(app,cardId)));
}

void LocalOnlyTest::portableFormatEightRoundTripsAndSevenImports()
{
    QTemporaryDir source,destination,legacy;
    AppController a(source.path()),b(destination.path()),c(legacy.path());QVERIFY(idle(a));QVERIFY(idle(b));QVERIFY(idle(c));
    const QString deckId=addDeck(a,"Marked"),openDeck=addDeck(a,"Open");
    const QString inherited=addCard(a,deckId,"Inherited"),explicitly=addCard(a,openDeck,"Explicit",true),open=addCard(a,openDeck,"Plain");
    a.setDeckLocalOnly(deckId,true);QVERIFY(idle(a));
    const QString path=source.filePath("collection.json");a.exportCollection(path);QVERIFY(idle(a));QVERIFY(a.lastError().isEmpty());
    const QJsonObject exported=readJson(path);QCOMPARE(exported.value("version").toInt(),8);
    b.importCollection(path);QVERIFY(idle(b));QVERIFY2(b.lastError().isEmpty(),qPrintable(b.lastError().value("detail").toString()));
    QVERIFY(own(deck(b,deckId)));QVERIFY(!own(deck(b,openDeck)));
    QVERIFY(!own(card(b,inherited)));QVERIFY(effective(card(b,inherited)));
    QVERIFY(own(card(b,explicitly)));QVERIFY(!effective(card(b,open)));
    // Importing over identical content keeps marks set since the export.
    b.setCardLocalOnly(open,true);QVERIFY(idle(b));
    b.importCollection(path);QVERIFY(idle(b));QVERIFY(b.lastError().isEmpty());QVERIFY(own(card(b,open)));
    FakeServer server;QTemporaryDir peerDirectory;AppController peer(peerDirectory.path());QVERIFY(idle(peer));
    QVERIFY(exchange(b,server));QVERIFY(exchange(peer,server));
    QVERIFY(own(deck(peer,deckId)));QVERIFY(own(card(peer,explicitly)));QVERIFY(own(card(peer,open)));

    QJsonObject seven=exported;seven.insert("version",7);
    for (const QString &key:{QStringLiteral("decks"),QStringLiteral("cards")}) {
        QJsonArray records=seven.value(key).toArray();
        for (qsizetype i=0;i<records.size();++i) {QJsonObject record=records.at(i).toObject();record.remove("localOnly");records[i]=record;}
        seven.insert(key,records);
    }
    const QString oldPath=source.filePath("seven.json");QVERIFY(writeJson(oldPath,seven));
    c.importCollection(oldPath);QVERIFY(idle(c));QVERIFY2(c.lastError().isEmpty(),qPrintable(c.lastError().value("detail").toString()));
    QCOMPARE(c.cards().size(),3);QVERIFY(!own(deck(c,deckId)));QVERIFY(!effective(card(c,explicitly)));

    QJsonObject malformed=exported;QJsonArray records=malformed.value("cards").toArray();
    QJsonObject record=records.at(0).toObject();record.insert("localOnly",1);records[0]=record;malformed.insert("cards",records);
    const QString badPath=source.filePath("bad.json");QVERIFY(writeJson(badPath,malformed));
    QTemporaryDir rejectDirectory;AppController reject(rejectDirectory.path());QVERIFY(idle(reject));
    reject.importCollection(badPath);QVERIFY(idle(reject));
    QCOMPARE(reject.lastError().value("code").toString(),QStringLiteral("INVALID_IMPORT"));QVERIFY(reject.cards().isEmpty());
}

void LocalOnlyTest::atomicReplacementsInheritTheMark()
{
    QTemporaryDir directory,peerDirectory;AppController app(directory.path()),peer(peerDirectory.path());QVERIFY(idle(app));QVERIFY(idle(peer));FakeServer server;
    const QString deckId=addDeck(app),marked=addCard(app,deckId,"Combined private",true),open=addCard(app,deckId,"Combined public");
    const QVariantList proposals{QVariantMap{{"front","First question"},{"back","First answer"}},
        QVariantMap{{"front","Second question"},{"back","Second answer"}}};
    for (const QString &source:{marked,open}) {
        const bool expected=source==marked;
        QSignalSpy split(&app,&AppController::atomicSplitApplied);
        QVERIFY(app.replaceCardWithAtomicCards(card(app,source),proposals));QVERIFY(idle(app));
        QCOMPARE(split.size(),1);QVERIFY(split.first().at(1).toBool());
        const QStringList ids=split.first().at(2).toStringList();QCOMPARE(ids.size(),2);
        for (const QString &id:ids) {QCOMPARE(own(card(app,id)),expected);QCOMPARE(effective(card(app,id)),expected);}
        QVERIFY(exchange(app,server));QVERIFY(exchange(peer,server));
        for (const QString &id:ids) {QVERIFY(!card(peer,id).isEmpty());QCOMPARE(own(card(peer,id)),expected);}
    }
}

void LocalOnlyTest::remoteRestoresKeepTheMarkOfADeletedRecord()
{
    QTemporaryDir directory;AppController app(directory.path());QVERIFY(idle(app));
    const QString deckId=addDeck(app),cardId=addCard(app,deckId);
    app.setDeckLocalOnly(deckId,true);QVERIFY(idle(app));app.setCardLocalOnly(cardId,true);QVERIFY(idle(app));
    FakeServer server;QVERIFY(exchange(app,server));
    const QVariantMap savedCard=card(app,cardId),savedDeck=deck(app,deckId);
    QVariantList variantIds;for (const QVariant &variant:savedCard.value("variants").toList()) variantIds.append(variant.toMap().value("id"));
    app.deleteDeck(deckId);QVERIFY(idle(app));QVERIFY(card(app,cardId).isEmpty());QVERIFY(exchange(app,server));
    // An older device restores both without knowing about the marks.
    server.append(syncEvent("deck.upsert",{{"deck",remoteRecord(savedDeck)},{"restore",true}}));
    server.append(syncEvent("card.upsert",{{"card",remoteRecord(savedCard)},{"variants",savedCard.value("variants")},{"freshVariantIds",variantIds},{"restore",true}}));
    QVERIFY(exchange(app,server));
    QVERIFY(!card(app,cardId).isEmpty());QVERIFY(own(card(app,cardId)));QVERIFY(own(deck(app,deckId)));
    // An explicit unmark that arrives while the card is deleted is still honored on its return.
    app.deleteCard(cardId);QVERIFY(idle(app));QVERIFY(exchange(app,server));
    server.append(syncEvent("card.upsert",{{"card",remoteRecord(savedCard,false)},{"variants",savedCard.value("variants")},{"freshVariantIds",variantIds},{"restore",true}}));
    QVERIFY(exchange(app,server));QVERIFY(!card(app,cardId).isEmpty());QVERIFY(!own(card(app,cardId)));
}

void LocalOnlyTest::checkpointRestoreKeepsProtectionFromADeletedOrLeftSubdeck()
{
    QTemporaryDir directory;AppController app(directory.path());QVERIFY(idle(app));
    const QString root=addDeck(app,"Root"),child=addDeck(app,"Child",root),moved=addCard(app,root,"Moved"),inside=addCard(app,child,"Inside");
    const QString checkpoint=createCheckpoint(app,root);QVERIFY(!checkpoint.isEmpty());
    // The marked subdeck is deleted with its card, and another card joins a newer marked subdeck.
    app.setDeckLocalOnly(child,true);QVERIFY(idle(app));app.deleteDeck(child);QVERIFY(idle(app));
    const QString later=addDeck(app,"Later",root);app.setDeckLocalOnly(later,true);QVERIFY(idle(app));
    app.saveCard(moved,later,"basic","Moved","Answer",{},1);QVERIFY(idle(app));QVERIFY(effective(card(app,moved)));
    QVERIFY(restoreCheckpoint(app,root,checkpoint));
    QVERIFY(own(deck(app,child)));QVERIFY(effective(card(app,inside)));
    QCOMPARE(card(app,moved).value("deckId").toString(),root);QVERIFY(effective(card(app,moved)));
    QVERIFY(!effective(deck(app,root)));
}

void LocalOnlyTest::importAppliesAMarkToAnIdenticalRecord()
{
    QTemporaryDir directory;AppController app(directory.path());QVERIFY(idle(app));FakeServer server;
    const QString deckId=addDeck(app),cardId=addCard(app,deckId);
    app.setDeckLocalOnly(deckId,true);QVERIFY(idle(app));app.setCardLocalOnly(cardId,true);QVERIFY(idle(app));
    const QString path=directory.filePath("marked.json");app.exportCollection(path);QVERIFY(idle(app));
    app.setDeckLocalOnly(deckId,false);QVERIFY(idle(app));app.setCardLocalOnly(cardId,false);QVERIFY(idle(app));
    QVERIFY(exchange(app,server));
    app.importCollection(path);QVERIFY(idle(app));QVERIFY2(app.lastError().isEmpty(),qPrintable(app.lastError().value("detail").toString()));
    QVERIFY(own(deck(app,deckId)));QVERIFY(own(card(app,cardId)));
    QVERIFY(exchange(app,server));
    QTemporaryDir peerDirectory;AppController peer(peerDirectory.path());QVERIFY(idle(peer));QVERIFY(exchange(peer,server));
    QVERIFY(own(deck(peer,deckId)));QVERIFY(own(card(peer,cardId)));
}

QTEST_GUILESS_MAIN(LocalOnlyTest)
#include "local_only_test.moc"
