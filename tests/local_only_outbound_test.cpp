#include "core/appcontroller.h"
#include "core/contentscope.h"
#include "integrations/ApiKeyRegistry.h"
#include "integrations/Atomicizer.h"
#include "integrations/CardChat.h"
#include "integrations/CardChecker.h"
#include "integrations/CardGenerator.h"
#include "integrations/CheckpointSummary.h"
#include "integrations/DeckChecker.h"
#include "integrations/StudyAssistant.h"
#include "integrations/Summarizer.h"
#include "integrations/TagAssistant.h"
#include "integrations/WebSearch.h"
#include "search/SearchController.h"
#include "voice/VoiceController.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>
#include <functional>

namespace {
const QString Secret = QStringLiteral("zirconium");
const QString Open = QStringLiteral("harbor");

// Records every request body, so a test can prove what left the application.
class RecordingServer final : public QTcpServer {
public:
    RecordingServer() {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *const socket = nextPendingConnection()) {
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket] { read(socket); });
            }
        });
    }
    QString url(const QString &path) const { return QStringLiteral("http://127.0.0.1:%1%2").arg(serverPort()).arg(path); }
    bool received(const QString &text) const {
        return std::any_of(bodies.cbegin(), bodies.cend(), [&text](const QByteArray &body) { return body.contains(text.toUtf8()); });
    }
    QList<QByteArray> bodies{};
    std::function<QByteArray(const QByteArray &)> respond{};

private:
    void read(QTcpSocket *const socket) {
        const QByteArray incoming = socket->property("incoming").toByteArray() + socket->readAll();
        (void)socket->setProperty("incoming", incoming);
        const qsizetype boundary = incoming.indexOf("\r\n\r\n");
        if (boundary < 0) return;
        static const QRegularExpression length(QStringLiteral("content-length: ([0-9]+)"), QRegularExpression::CaseInsensitiveOption);
        const auto match = length.match(QString::fromLatin1(incoming.left(boundary)));
        if (!match.hasMatch() || incoming.size() < boundary + 4 + match.captured(1).toLongLong()) return;
        bodies.append(incoming.mid(boundary + 4));
        const QByteArray body = respond(bodies.last());
        (void)socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
            + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        socket->disconnectFromHost();
    }
};

QByteArray reply(const QString &content) {
    return QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", QJsonObject{{"content", content}}}}}}}).toJson();
}
QByteArray toolCall(const QString &name, const QJsonObject &arguments) {
    const QJsonObject function{{"name", name}, {"arguments", QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact))}};
    const QJsonObject message{{"role", "assistant"}, {"content", ""},
        {"tool_calls", QJsonArray{QJsonObject{{"id", "call-1"}, {"type", "function"}, {"function", function}}}}};
    return QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", message}}}}}).toJson();
}
}

class LocalOnlyOutboundTest final : public QObject {
    Q_OBJECT
private:
    // One marked and one unmarked card in an unmarked deck, with a remote model selected.
    struct Fixture {
        QTemporaryDir directory{};
        AppController app{directory.path()};
        ApiKeyRegistry keys{};
        Summarizer model{&app, nullptr, &keys};
        WebSearch web{&app, &keys};
        RecordingServer server{};
        QString deckId{};
        QString markedId{};
        QString openId{};

        bool settle() { return QTest::qWaitFor([this] { return !app.busy(); }, 10000) && app.lastError().isEmpty(); }
        QString add(const QString &front, const QString &deck) {
            const QVariantList before = app.cards();
            if (!app.saveCard({}, deck, QStringLiteral("basic"), front, QStringLiteral("Answer about ") + front, {}, 1) || !settle()) return {};
            for (const QVariant &card : app.cards())
                if (card.toMap().value("front").toString() == front) return card.toMap().value("id").toString();
            return {};
        }
        QVariantMap card(const QString &id) const {
            for (const QVariant &value : app.cards()) if (value.toMap().value("id").toString() == id) return value.toMap();
            return {};
        }
        bool start() {
            server.respond = [](const QByteArray &) { return reply(QStringLiteral("## Topics\nA summary.")); };
            if (!server.listen(QHostAddress::LocalHost, 0) || !settle()) return false;
            app.createDeck(QStringLiteral("Mixed"));
            if (!settle()) return false;
            deckId = app.decks().first().toMap().value("id").toString();
            markedId = add(Secret, deckId);
            openId = add(Open, deckId);
            app.setCardLocalOnly(markedId, true);
            if (!settle() || !card(markedId).value("localOnlyEffective").toBool() || openId.isEmpty()) return false;
            model.setProvider(QStringLiteral("remote"));
            model.setEndpoint(server.url(QStringLiteral("/chat/completions")));
            model.setModel(QStringLiteral("mock-model"));
            const QObject *const binding = model.apiKey();
            if (!QTest::qWaitFor([binding] { return !binding->property("ownKeyId").toString().isEmpty(); }, 5000)) return false;
            model.setApiKey(QStringLiteral("mock-provider-key"));
            return model.hasApiKey();
        }
    };
    static constexpr int WaitMs = 5000;
    QTemporaryDir m_temporary{};

private slots:
    void initTestCase() {
        QVERIFY(m_temporary.isValid());
        QFile tool(m_temporary.filePath(QStringLiteral("secret-tool")));
        QVERIFY(tool.open(QIODevice::WriteOnly)); QVERIFY(tool.write("#!/bin/sh\nexit 1\n") > 0); tool.close();
        QVERIFY(tool.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        QVERIFY(qputenv("PATH", m_temporary.path().toUtf8() + ':' + qgetenv("PATH")));
        QVERIFY(qputenv("BETTERFLASH_LLM_API_KEY", "mock-provider-key"));
        QCoreApplication::setOrganizationName(QStringLiteral("BetterFlashTest"));
        QCoreApplication::setApplicationName(QStringLiteral("LocalOnlyOutbound"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_temporary.filePath(QStringLiteral("settings")));
    }
    void init() { QSettings().clear(); }

    void scopeFailsClosed() {
        struct Fixture f; QVERIFY(f.start());
        QVERIFY(LocalOnlyIndex().restricts(ContentScope::of({f.openId})));
        QVERIFY(LocalOnlyIndex().restricts(ContentScope::unattributed()));
        const LocalOnlyIndex marks(&f.app);
        QVERIFY(marks.restricts(ContentScope::of({f.markedId})));
        QVERIFY(marks.restricts(ContentScope::of({f.openId, f.markedId})));
        QVERIFY(!marks.restricts(ContentScope::of({f.openId}, {f.deckId})));
        QVERIFY(!marks.restricts(ContentScope::withoutCollection()));
        QVERIFY(marks.restricts(ContentScope::unattributed()));
        QVERIFY(marks.restricts(ContentScope::of({QStringLiteral("missing")})));
        QVERIFY(marks.restricts(ContentScope::of({f.openId, QString()})));
        QVERIFY(marks.restricts(ContentScope::of({f.openId}).withLocalOnly(true)));
        QVERIFY(LocalOnlyIndex(nullptr).restricts(ContentScope::of({f.openId})));
        f.app.setCardLocalOnly(f.markedId, false); QVERIFY(f.settle());
        QVERIFY(!LocalOnlyIndex(&f.app).restricts(ContentScope::unattributed()));
    }

    void singleCardRequestsAreRefused() {
        struct Fixture f; QVERIFY(f.start());
        Atomicizer atomic(&f.app, &f.model);
        CardGenerator generator(&f.app, &f.model);
        StudyAssistant study(&f.model, &f.app);
        CardChecker checker(&f.app, &f.model, &f.web);
        CardChat chat(&f.app, &f.model, &f.web, f.directory.path());

        atomic.propose(f.markedId, {});
        QTRY_VERIFY_WITH_TIMEOUT(!atomic.busy(), WaitMs);
        QVERIFY(!atomic.error().isEmpty());
        generator.generate(f.markedId, {}, QStringLiteral("similar"));
        QTRY_VERIFY_WITH_TIMEOUT(!generator.busy(), WaitMs);
        QVERIFY(generator.error().startsWith(betterflash::localonly::errorCode()));
        study.requestHelp(f.markedId, {});
        QTRY_VERIFY_WITH_TIMEOUT(!study.busy(), WaitMs);
        QVERIFY(study.error().value("code").toString() == betterflash::localonly::errorCode());
        const QVariantMap marked = f.card(f.markedId);
        checker.check(QStringLiteral("correctness"), Secret, QStringLiteral("Answer"), QStringLiteral("basic"), true, f.markedId, marked);
        QTRY_VERIFY_WITH_TIMEOUT(!checker.busy(), WaitMs);
        QCOMPARE(checker.errorInfo().value("code").toString(), betterflash::localonly::errorCode());
        QVERIFY(chat.openFor(f.markedId, {}));
        QVERIFY(chat.send(QStringLiteral("Explain this")));
        QTRY_VERIFY_WITH_TIMEOUT(!chat.busy(), WaitMs);
        QCOMPARE(chat.errorInfo().value("code").toString(), betterflash::localonly::errorCode());
        QCOMPARE(f.server.bodies.size(), 0);
    }

    void unsavedDraftsFollowTheirOrigin() {
        struct Fixture f; QVERIFY(f.start());
        CardChecker checker(&f.app, &f.model, &f.web);
        const auto refused = [&](const QVariantMap &origin) {
            checker.clear();
            checker.check(QStringLiteral("correctness"), Secret, QStringLiteral("Answer"), QStringLiteral("basic"), false, {}, {}, origin);
            return checker.errorInfo().value("code").toString() == betterflash::localonly::errorCode();
        };
        QVERIFY(refused({{"id", f.markedId}, {"deckId", f.deckId}}));
        QVERIFY(refused({{"deckId", f.deckId}, {"localOnly", true}}));
        QVERIFY(refused({}));
        QVERIFY(!refused({{"deckId", f.deckId}, {"localOnly", false}}));
        checker.clear();
        QCOMPARE(f.server.bodies.size(), 0);
    }

    void markChangesApplyToTheNextRequest() {
        struct Fixture f; QVERIFY(f.start());
        StudyAssistant study(&f.model, &f.app);
        f.app.setCardLocalOnly(f.openId, true); QVERIFY(f.settle());
        study.requestHelp(f.openId, {});
        QTRY_VERIFY_WITH_TIMEOUT(!study.busy(), WaitMs);
        QVERIFY(study.error().value("code").toString() == betterflash::localonly::errorCode());
        f.app.setCardLocalOnly(f.openId, false); QVERIFY(f.settle());
        study.requestHelp(f.openId, {});
        QTRY_VERIFY_WITH_TIMEOUT(!study.busy(), WaitMs);
        QCOMPARE(f.server.bodies.size(), 1);
        QVERIFY(!f.server.received(Secret));
    }

    void inheritedDeckMarksBlockGenerationForTheDeck() {
        struct Fixture f; QVERIFY(f.start());
        f.app.setDeckLocalOnly(f.deckId, true); QVERIFY(f.settle());
        QVERIFY(f.card(f.openId).value("localOnlyEffective").toBool());
        CardGenerator generator(&f.app, &f.model);
        generator.generateForDeck(f.deckId, QStringLiteral("A topic"));
        QTRY_VERIFY_WITH_TIMEOUT(!generator.busy(), WaitMs);
        QVERIFY(generator.error().startsWith(betterflash::localonly::errorCode()));
        f.model.summarizeDeck(f.deckId);
        QTRY_VERIFY_WITH_TIMEOUT(!f.model.busy(), WaitMs);
        QVERIFY(f.model.error().startsWith(betterflash::localonly::errorCode()));
        QCOMPARE(f.server.bodies.size(), 0);
    }

    void deckRunsSkipMarkedCards() {
        struct Fixture f; QVERIFY(f.start());
        f.model.summarizeDeck(f.deckId);
        QTRY_VERIFY_WITH_TIMEOUT(!f.model.busy(), WaitMs);
        QVERIFY2(f.model.error().isEmpty(), qPrintable(f.model.error()));
        QCOMPARE(f.model.skippedCount(), 1);

        f.server.respond = [](const QByteArray &) { return reply(QStringLiteral(R"({"action":"final","verdict":"no_issues","summary":"Fine.","findings":[]})")); };
        CardChecker single(&f.app, &f.model, &f.web);
        DeckChecker checker(&f.app, &f.model, &f.web, &single);
        checker.start(f.deckId, QStringLiteral("correctness"));
        QTRY_VERIFY_WITH_TIMEOUT(!checker.busy(), WaitMs);
        QVERIFY2(checker.errorInfo().isEmpty(), qPrintable(checker.errorInfo().value("message").toString()));
        QCOMPARE(checker.skipped(), 1); QCOMPARE(checker.completed(), 2);

        f.server.respond = [](const QByteArray &) { return reply(QStringLiteral(R"({"tags":["ports"],"reason":"Topic."})")); };
        TagAssistant tags(&f.app, &f.model);
        tags.prepare(f.deckId, {}, true);
        tags.startTagging({QStringLiteral("ports")});
        QTRY_VERIFY_WITH_TIMEOUT(!tags.busy(), WaitMs);
        QVERIFY2(tags.errorInfo().isEmpty(), qPrintable(tags.errorInfo().value("message").toString()));
        QCOMPARE(tags.skipped(), 1); QCOMPARE(tags.completed(), 2);

        QCOMPARE(f.server.bodies.size(), 3);
        QVERIFY(f.server.received(Open));
        QVERIFY(!f.server.received(Secret));

        tags.prepare(f.deckId, f.markedId, false);
        tags.startTagging({QStringLiteral("ports")});
        QTRY_VERIFY_WITH_TIMEOUT(!tags.busy(), WaitMs);
        QCOMPARE(tags.errorInfo().value("code").toString(), betterflash::localonly::errorCode());
        QCOMPARE(f.server.bodies.size(), 3);
    }

    void checkpointSummariesLeaveOutMarkedChanges() {
        struct Fixture f; QVERIFY(f.start());
        f.server.respond = [](const QByteArray &) { return reply(QStringLiteral("One topic was added. It covers ports.")); };
        const auto change = [&](const QString &id, const QString &front, const QString &deck, bool marked) {
            return QVariantMap{{"type", "added"}, {"id", id}, {"front", front}, {"before", QVariantMap{}},
                {"after", QVariantMap{{"id", id}, {"deckId", deck}, {"front", front}, {"localOnly", marked}}}};
        };
        const auto preview = [](const QVariantList &changes) {
            return QVariantMap{{"first", true}, {"added", changes.size()}, {"modified", 0}, {"deleted", 0},
                {"deckChangeCount", 0}, {"changes", changes}, {"deckChanges", QVariantList{}}};
        };
        CheckpointSummary summary(&f.model);
        const QString deletedDeck = QStringLiteral("11111111-1111-4111-8111-111111111111");
        summary.generate(preview({change(f.openId, Open, f.deckId, false),
            change(f.markedId, Secret, f.deckId, false),
            change(QStringLiteral("22222222-2222-4222-8222-222222222222"), Secret + QStringLiteral(" history"), f.deckId, true),
            change(QStringLiteral("33333333-3333-4333-8333-333333333333"), Secret + QStringLiteral(" orphan"), deletedDeck, false)}),
            QStringLiteral("Mixed"), f.deckId);
        QTRY_VERIFY_WITH_TIMEOUT(!summary.busy(), WaitMs);
        QVERIFY2(summary.error().isEmpty(), qPrintable(summary.error()));
        QCOMPARE(summary.skipped(), 3);
        QCOMPARE(f.server.bodies.size(), 1);
        QVERIFY(f.server.received(Open));
        QVERIFY(!f.server.received(Secret));
        summary.generate(preview({change(f.markedId, Secret, f.deckId, false)}), QStringLiteral("Mixed"), f.deckId);
        QTRY_VERIFY_WITH_TIMEOUT(!summary.busy(), WaitMs);
        QVERIFY(summary.error().startsWith(betterflash::localonly::errorCode()));
        QCOMPARE(f.server.bodies.size(), 1);
    }

    void chatToolsCannotRetrieveMarkedCards() {
        struct Fixture f; QVERIFY(f.start());
        const QString markedId = f.markedId;
        int turn = 0;
        f.server.respond = [&turn, markedId](const QByteArray &) {
            switch (turn++) {
            case 0: return toolCall(QStringLiteral("search_cards"), {{"query", "answer about"}});
            case 1: return toolCall(QStringLiteral("read_card"), {{"cardId", markedId}});
            default: return reply(QStringLiteral("Done."));
            }
        };
        CardChat chat(&f.app, &f.model, &f.web, f.directory.path());
        QVERIFY(chat.openFor(f.openId, {}));
        QVERIFY(chat.send(QStringLiteral("What is related?")));
        QTRY_VERIFY_WITH_TIMEOUT(!chat.busy(), WaitMs);
        QVERIFY2(chat.errorInfo().isEmpty(), qPrintable(chat.errorInfo().value("message").toString()));
        QCOMPARE(f.server.bodies.size(), 3);
        QVERIFY(!f.server.received(Secret));
    }

    void chatHistoryThatCitesANewlyMarkedCardIsNotReplayed() {
        struct Fixture f; QVERIFY(f.start());
        const QString cited = f.add(QStringLiteral("lighthouse"), f.deckId); QVERIFY(!cited.isEmpty());
        int turn = 0;
        f.server.respond = [&turn, cited](const QByteArray &) {
            return turn++ == 0 ? toolCall(QStringLiteral("read_card"), {{"cardId", cited}}) : reply(QStringLiteral("It cites a lighthouse."));
        };
        CardChat chat(&f.app, &f.model, &f.web, f.directory.path());
        QVERIFY(chat.openFor(f.openId, {}));
        QVERIFY(chat.send(QStringLiteral("Read the other card")));
        QTRY_VERIFY_WITH_TIMEOUT(!chat.busy(), WaitMs);
        QCOMPARE(f.server.bodies.size(), 2);
        f.app.setCardLocalOnly(cited, true); QVERIFY(f.settle());
        QVERIFY(chat.send(QStringLiteral("Say more")));
        QTRY_VERIFY_WITH_TIMEOUT(!chat.busy(), WaitMs);
        QCOMPARE(chat.errorInfo().value("code").toString(), betterflash::localonly::errorCode());
        QCOMPARE(f.server.bodies.size(), 2);
        QVERIFY(chat.discardPending());
        QVERIFY(chat.newThread());
        QVERIFY(chat.send(QStringLiteral("Start over")));
        QTRY_VERIFY_WITH_TIMEOUT(!chat.busy(), WaitMs);
        QCOMPARE(f.server.bodies.size(), 3);
    }

    void draftsFromMarkedSourcesStayMarked() {
        struct Fixture f; QVERIFY(f.start());
        f.server.respond = [](const QByteArray &) {
            return reply(QStringLiteral(R"({"decision":"generate","front":"A varied question","back":"A varied answer","pointCount":1})"));
        };
        CardGenerator generator(&f.app, &f.model);
        generator.generate(f.openId, {}, QStringLiteral("similar"));
        QTRY_VERIFY_WITH_TIMEOUT(!generator.busy(), WaitMs);
        QVERIFY2(generator.error().isEmpty(), qPrintable(generator.error()));
        QVERIFY(!generator.draft().value("localOnly").toBool());
        f.app.setCardLocalOnly(f.openId, true); QVERIFY(f.settle());
        generator.refine(generator.draft(), QStringLiteral("Shorter"), QStringLiteral("similar"));
        QTRY_VERIFY_WITH_TIMEOUT(!generator.busy(), WaitMs);
        QVERIFY(generator.error().startsWith(betterflash::localonly::errorCode()));
        QCOMPARE(f.server.bodies.size(), 1);
    }

    void webSearchRefusesMarkedContentForAnyModel() {
        struct Fixture f; QVERIFY(f.start());
        f.model.setProvider(QStringLiteral("local"));
        f.web.setEnabled(true);
        QVERIFY(f.web.apiKey()->property("ownKeyId").isValid());
        CardChecker checker(&f.app, &f.model, &f.web);
        checker.check(QStringLiteral("correctness"), Secret, QStringLiteral("Answer"), QStringLiteral("basic"), true, f.markedId, f.card(f.markedId));
        QVERIFY(checker.webSearchWithheld());
        checker.clear();
    }

    void embeddingsLeaveMarkedCardsToTextSearch() {
        struct Fixture f; QVERIFY(f.start());
        f.server.respond = [](const QByteArray &body) {
            const qsizetype count = QJsonDocument::fromJson(body).object().value("input").toArray().size();
            QJsonArray data;
            for (qsizetype index = 0; index < count; ++index) data.append(QJsonObject{{"index", index}, {"embedding", QJsonArray{1.0, 0.5}}});
            return QJsonDocument(QJsonObject{{"data", data}}).toJson();
        };
        SearchController search(&f.app, &f.model, f.directory.path(), nullptr, &f.keys);
        QVERIFY(search.setRemoteConnection(f.server.url(QStringLiteral("/embeddings")), QStringLiteral("mock-embedding")));
        search.setProvider(QStringLiteral("remote"));
        QVERIFY(!search.semanticEnabled());
        search.setActive(true);
        search.setSearch(f.deckId, Secret);
        QTRY_VERIFY_WITH_TIMEOUT(!search.busy(), WaitMs);
        QVERIFY(f.server.bodies.isEmpty());
        search.setSemanticEnabled(true);
        QTRY_VERIFY_WITH_TIMEOUT(!f.server.bodies.isEmpty() && !search.busy(), WaitMs);
        QVERIFY2(search.error().isEmpty(), qPrintable(search.error()));
        const auto found = [&search](const QString &id) {
            const QVariantList results = search.results();
            return std::any_of(results.cbegin(), results.cend(), [&id](const QVariant &hit) { return hit.toMap().value("id").toString() == id; });
        };
        QVERIFY(found(f.markedId));
        QVERIFY(f.server.received(QStringLiteral("Answer about ") + Open));
        QVERIFY(!f.server.received(QStringLiteral("Answer about ") + Secret));

        // Marking the remaining card leaves nothing to embed, so the query stays here too.
        f.app.setCardLocalOnly(f.openId, true); QVERIFY(f.settle());
        QTRY_VERIFY_WITH_TIMEOUT(!search.busy(), WaitMs);
        const qsizetype before = f.server.bodies.size();
        search.setSearch(f.deckId, Open);
        QTRY_VERIFY_WITH_TIMEOUT(!search.busy() && found(f.openId), WaitMs);
        QCOMPARE(f.server.bodies.size(), before);
    }

    void voiceServicesFollowTheReviewedCard() {
        struct Fixture f; QVERIFY(f.start());
        VoiceController voice(nullptr, &f.keys);
        voice.attachCollection(&f.app);
        connect(&f.app, &AppController::cardsSnapshotChanged, &voice, &VoiceController::refreshContentPolicy);
        const ContentScope marked = ContentScope::of({f.markedId});
        const ContentScope open = ContentScope::of({f.openId});
        voice.setTtsProvider(QStringLiteral("local"));
        QVERIFY(voice.maySpeak(marked));
        voice.setTtsProvider(QStringLiteral("remote"));
        QVERIFY(!voice.maySpeak(marked)); QVERIFY(voice.maySpeak(open)); QVERIFY(voice.maySpeak(ContentScope::withoutCollection()));

        voice.setCaptureScope(marked);
        voice.setSttProvider(QStringLiteral("local")); QVERIFY(!voice.captureWithheld());
        voice.setSttProvider(QStringLiteral("groq")); QVERIFY(voice.captureWithheld());
        voice.setCaptureScope(open); QVERIFY(!voice.captureWithheld());
        f.app.setCardLocalOnly(f.openId, true); QVERIFY(f.settle());
        QVERIFY(voice.captureWithheld());
        f.app.setCardLocalOnly(f.openId, false); QVERIFY(f.settle());
        QVERIFY(!voice.captureWithheld());
    }
};

QTEST_MAIN(LocalOnlyOutboundTest)
#include "local_only_outbound_test.moc"
