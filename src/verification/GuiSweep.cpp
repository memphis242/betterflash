#include "GuiSweep.h"
#include "core/appcontroller.h"
#include "core/cardmodel.h"
#include "integrations/Atomicizer.h"
#include "voice/VoiceController.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJSValue>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStyleHints>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>
#include <QWheelEvent>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <functional>
#include <memory>
#include <stdexcept>
#include <utility>
#include <cstdio>

namespace {
QStringList *qmlWarnings = nullptr;
QtMessageHandler previousHandler = nullptr;

void captureMessage(const QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    const QString category = QString::fromUtf8(context.category ? context.category : "");
    const bool qml = category.contains(QStringLiteral("qml"), Qt::CaseInsensitive)
        || message.contains(QStringLiteral("QML "))
        || message.contains(QStringLiteral("qrc:/qt/qml/BetterFlash"));
    if (qmlWarnings && qml && (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg))
        qmlWarnings->append(message);
    if (previousHandler) previousHandler(type, context, message);
    else if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg)
        std::fprintf(stderr,"%s\n",message.toLocal8Bit().constData());
}

bool waitUntil(const std::function<bool()> &predicate, int milliseconds = 5000)
{
    QElapsedTimer clock;
    clock.start();
    while (!predicate() && clock.elapsed() < milliseconds) QTest::qWait(20);
    return predicate();
}

QObject *flickableFor(QObject *object)
{
    if (!object) return nullptr;
    if (object->metaObject()->indexOfProperty("contentY") >= 0) return object;
    QObject *const content = object->property("contentItem").value<QObject *>();
    if (content && content != object) {
        if (QObject *const result = flickableFor(content)) return result;
    }
    const auto descendants = object->findChildren<QObject *>();
    for (QObject *const descendant : descendants)
        if (descendant->metaObject()->indexOfProperty("contentY") >= 0) return descendant;
    return nullptr;
}

QObject *visualObject(QQuickItem *item, const QString &name)
{
    if (!item) return nullptr;
    if (item->objectName() == name) return item;
    for (QQuickItem *const child : item->childItems())
        if (QObject *const result = visualObject(child,name)) return result;
    return nullptr;
}

class LoopbackProvider final {
public:
    LoopbackProvider()
    {
        if (!m_server.listen(QHostAddress::LocalHost,0))
            throw std::runtime_error("Cannot create the isolated loopback provider.");
        QObject::connect(&m_server,&QTcpServer::newConnection,&m_server,[this] {
            while (QTcpSocket *const socket = m_server.nextPendingConnection()) {
                const auto input = std::make_shared<QByteArray>();
                QObject::connect(socket,&QTcpSocket::readyRead,&m_server,[this,socket,input] {
                    input->append(socket->readAll());
                    const qsizetype headerEnd = input->indexOf("\r\n\r\n");
                    if (headerEnd < 0) return;
                    const QByteArray headers = input->left(headerEnd);
                    static const QRegularExpression size(QStringLiteral("(?im)^content-length:\\s*(\\d+)\\s*$"));
                    const auto match = size.match(QString::fromLatin1(headers));
                    if (!match.hasMatch()) return;
                    const qsizetype length = match.captured(1).toLongLong();
                    if (input->size() < headerEnd + 4 + length) return;
                    ++requests;
                    static const QRegularExpression authorization(QStringLiteral("(?im)^authorization:\\s*Bearer gui-fixture-only\\s*$"));
                    onlyFixtureCredentials = onlyFixtureCredentials && authorization.match(QString::fromLatin1(headers)).hasMatch();
                    lastBody = input->mid(headerEnd + 4,length);
                    socket->disconnect(&m_server);
                    if (!respond) return;
                    const QByteArray response = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                        + QByteArray::number(m_payload.size()) + "\r\nConnection: close\r\n\r\n" + m_payload;
                    socket->write(response);
                    socket->disconnectFromHost();
                });
                QObject::connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
            }
        });
    }
    QString endpoint() const { return QStringLiteral("http://127.0.0.1:%1/chat").arg(m_server.serverPort()); }
    void proposal(const QJsonObject &value)
    {
        const QString content = QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact));
        m_payload = QJsonDocument(QJsonObject{{"choices",QJsonArray{QJsonObject{{"message",QJsonObject{{"content",content}}}}}}})
            .toJson(QJsonDocument::Compact);
    }
    int requests = 0;
    bool respond = true;
    bool onlyFixtureCredentials = true;
    QByteArray lastBody;
private:
    QTcpServer m_server;
    QByteArray m_payload;
};

class Sweep final {
public:
    Sweep(QQmlApplicationEngine &engine, AppController &app, VoiceController &voice,
          QString directory)
        : m_engine(engine), m_app(app), m_voice(voice), m_directory(std::move(directory))
    {
        if (!engine.rootObjects().isEmpty()) m_window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        if (m_window) m_root = engine.newQObject(m_window);
    }

    bool run()
    {
        const QString selectedCase=qEnvironmentVariable("BETTERFLASH_GUI_CASE");
        if (!check(selectedCase.isEmpty()||selectedCase==QStringLiteral("usb")||selectedCase==QStringLiteral("phone")||selectedCase==QStringLiteral("partial")||selectedCase==QStringLiteral("sync")||selectedCase==QStringLiteral("due-search")||selectedCase==QStringLiteral("generation")||selectedCase==QStringLiteral("library")||selectedCase==QStringLiteral("startup")||selectedCase==QStringLiteral("recovery")||selectedCase==QStringLiteral("local-only"),"gui_case_supported",
                   QStringLiteral("BETTERFLASH_GUI_CASE=%1; use an empty value for the complete sweep or due-search for the focused case.").arg(selectedCase))) return finish();
        if (!check(m_window != nullptr, "window_created")) return finish();
        assert(m_window);
        if (!check(waitUntil([this] { return !m_app.busy(); }), "collection_ready")) return finish();
        if (selectedCase == QStringLiteral("usb")) {
            resize(1100, 760);
            m_window->setProperty("page", 3);
            require("settingsPage")->setProperty("section", 3);
            QTest::qWait(250);
            click("openUsbKeyTransfer");
            check(visible("usbKeyDialog"), "usb_transfer_opens");
            screenshot("usb-key-transfer");
            key(Qt::Key_Escape);
            check(waitUntil([this] { return !visible("usbKeyDialog"); }), "usb_transfer_cancelled");
            return finish();
        }
        if (selectedCase == QStringLiteral("partial")) {
            resize(1200, 820);
            m_window->requestActivate();
            m_app.createDeck(QStringLiteral("Partial recall fixture"));
            if (!check(waitUntil([this] { return !m_app.busy() && !m_app.decks().isEmpty(); }), "partial_deck_ready")) return finish();
            const QString deck = m_app.decks().first().toMap().value("id").toString();
            check(m_app.saveCard({}, deck, "basic", "What belongs in a field notebook?",
                "Include [part:the date] and [part:the location].\n\n- [part:**Observations** with supporting detail]", {}, 3), "partial_card_saved");
            if (!check(waitUntil([this] { return !m_app.busy() && !m_app.cards().isEmpty(); }), "partial_card_ready")) return finish();
            m_window->setProperty("page", 0);
            m_app.startReview(deck);
            if (!check(waitUntil([this] { return !m_app.busy() && visible("revealAnswer"); }), "partial_review_ready")) return finish();
            click("revealAnswer");
            click("grade1");
            if (!check(waitUntil([this] { return object("answerPart2") && visible("answerPart2"); }), "inline_parts_ready")) return finish();
            click("answerPart1");
            check(require("answerPart1")->property("checked").toBool(), "partial_checkbox_toggles");
            click("cancelPartial");
            check(m_app.history().isEmpty() && m_app.answerRevealed(), "cancel_preserves_revealed_answer");
            focus("reviewQuestion");
            key(Qt::Key_2);
            if (!check(waitUntil([this] { return object("answerPart2") && visible("answerPart2"); }), "keyboard_inline_parts_ready")) return finish();
            check(!require("answerPart1")->property("checked").toBool(), "cancel_clears_choices");
            const QRectF first = rect("answerPart0");
            QTest::mouseClick(m_window, Qt::LeftButton, Qt::NoModifier,
                              QPointF(first.right() + first.width(), first.center().y()).toPoint());
            check(waitUntil([this] { return require("answerPart0")->property("checked").toBool(); }), "partial_phrase_toggles");
            click("answerPart2");
            screenshot("inline-parts");
            resize(390,780);
            QTest::qWait(150);
            screenshot("inline-parts-phone");
            const QRectF viewport = rect("reviewScroll");
            for (int index = 0; index < 3; ++index) {
                const QRectF target = rect(QStringLiteral("answerPart%1").arg(index));
                check(target.left() >= viewport.left() && target.right() <= viewport.right(),
                      QStringLiteral("partial_target_within_width_%1").arg(index));
            }
            check(require("answerPart2")->property("checked").toBool(), "partial_reflow_keeps_selection");
            click("gradePartialConfirm");
            check(waitUntil([this] {return !m_app.busy() && m_app.history().size()==1;}), "partial_committed_once");
            if (!m_app.history().isEmpty()) {
                const QVariantMap record = m_app.history().first().toMap();
                check(record.value("grade").toInt()==1 && std::abs(record.value("recallFraction").toDouble()-2.0/3.0)<0.001,
                      "partial_fraction_matches_parts");
            }
            m_app.stopReview();
            check(waitUntil([this] {return !m_app.busy() && !m_app.reviewing();}), "partial_review_finished");
            check(m_app.saveCard({}, deck, "basic", "An unmarked question", "A plain answer", {}, 1), "unmarked_saved");
            check(waitUntil([this] {return !m_app.busy() && m_app.cards().size()==2;}), "unmarked_ready");
            m_app.startReview(deck);
            if (!check(waitUntil([this] {return !m_app.busy() && visible("revealAnswer");}), "unmarked_review_ready")) return finish();
            focus("reviewQuestion");
            key(Qt::Key_Space);
            check(m_app.answerRevealed() && visible("grade1"), "unmarked_revealed");
            click("grade1");
            check(visible("recallFraction") && visible("partialControls"), "unmarked_inline_fraction");
            click("cancelPartial");
            check(m_app.history().size()==1 && m_app.answerRevealed(), "unmarked_cancel_preserves_history");
            return finish();
        }
        if (selectedCase==QStringLiteral("sync")) {
            call("openSyncConfig");
            check(visible("synchronize"),"manual_sync_available");
            check(!visible("syncStatusBanner"),"no_spurious_sync_alert");
            resize(390, 820);
            focus("syncEndpointInline");
            const int minimumHeight = m_window->minimumHeight();
            m_window->setMinimumHeight(320);
            resize(390, 390);
            check(rect("settingsScroll").contains(rect("syncEndpointInline")), "sync_address_visible_after_keyboard_resize");
            m_window->setMinimumHeight(minimumHeight);
            resize(390, 820);
            auto *const address = item("syncEndpointInline");
            address->setProperty("text", "http://invalid.example");
            check(QMetaObject::invokeMethod(address, "saveAddress") && visible("syncAddressError")
                && !visible("syncAddressConfirmation"), "sync_invalid_address_feedback");
            address->setProperty("text", "https://test.invalid");
            check(QMetaObject::invokeMethod(address, "saveAddress") && visible("syncAddressConfirmation")
                && !visible("syncAddressError"), "sync_saved_address_feedback");
            address->setProperty("text", "https://edited.invalid");
            check(!visible("syncAddressConfirmation"), "sync_edit_clears_confirmation");
            auto *const reset = item("resetSyncConnection");
            check(QMetaObject::invokeMethod(reset, "click") && waitUntil([this] { return visible("syncResetDialog"); }),
                  "sync_reset_requires_confirmation");
            click("cancelSyncReset");
            check(!visible("syncResetDialog") && address->property("text").toString() == "https://edited.invalid",
                  "sync_cancel_preserves_address_draft");
            check(QMetaObject::invokeMethod(reset, "click"), "sync_reset_reopens");
            QTest::qWait(100);
            click("confirmSyncReset");
            check(waitUntil([this] { return require("syncResetDialog")->property("completed").toBool(); })
                  && address->property("text").toString().isEmpty(), "sync_reset_clears_address");
            close("syncResetDialog");
            emit m_app.syncNoticesChanged({{"summary",QVariantMap{{"open",3},{"resolved",0},{"scheduleRepairs",0}}}});
            for (const QSize size : {QSize(1320,860),QSize(390,780)}) {
                resize(size.width(),size.height());
                const QRectF viewport(QPointF(),size);
                for (const QString &name : {QStringLiteral("syncStatusBanner"),QStringLiteral("syncConflictNavigation")})
                    check(visible(name)&&viewport.contains(rect(name)),"sync_control_accessible_"+name);
                screenshot(QStringLiteral("sync-conflicts-%1").arg(size.width()));
            }
            return finish();
        }
        if (selectedCase==QStringLiteral("recovery")) {
            if (!check(m_app.cards().isEmpty(),"recovery_isolated_collection")) return finish();
            m_app.createDeck(QStringLiteral("Recovery fixture")); check(waitUntil([this] {return !m_app.busy();}),"recovery_operation_completed");
            const QString deck=m_app.decks().first().toMap().value("id").toString();
            check(m_app.saveCard({},deck,QStringLiteral("basic"),QStringLiteral("Healthy question"),QStringLiteral("Healthy answer"),{},1),"recovery_seed_healthy");check(waitUntil([this] {return !m_app.busy();}),"recovery_operation_completed");
            check(m_app.saveCard({},deck,QStringLiteral("cloze"),QStringLiteral("A [cloze1:saved answer]."),{},{},1),"recovery_seed_cloze");check(waitUntil([this] {return !m_app.busy();}),"recovery_operation_completed");
            QString broken;
            for (const QVariant &entry:m_app.cards()) if (entry.toMap().value("kind").toString()==QStringLiteral("cloze")) broken=entry.toMap().value("id").toString();
            const QString connection=betterflash::model::uuid();
            {
                QSqlDatabase db=QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),connection);db.setDatabaseName(m_app.storagePath());
                check(db.open(),"recovery_fixture_open");
                QSqlQuery corrupt(db);check(corrupt.prepare(QStringLiteral("UPDATE notes SET front=? WHERE id=?")),"recovery_fixture_prepare");
                corrupt.addBindValue(QStringLiteral("A [cloze1:unfinished"));corrupt.addBindValue(broken);
                check(corrupt.exec(),"recovery_fixture_corrupt");db.close();
            }
            QSqlDatabase::removeDatabase(connection);
            m_app.refresh();check(waitUntil([this] {return !m_app.busy();}),"recovery_operation_completed");
            check(m_app.collectionLoaded()&&m_app.decks().size()==1&&m_app.cards().size()==2,"recovery_keeps_all_content");
            resize(1320,860);m_window->setProperty("page",1);QTest::qWait(100);
            check(require("collectionIssueNotice")->property("visible").toBool(),"recovery_notice_visible");
            call("showUnreadableCards");
            check(m_engine.newQObject(require("libraryPage")).property("visibleCards").toVariant().toList().size()==1,"recovery_affected_card_filter");
            screenshot("recovery-library");
            call("openCardEditor",{broken});
            check(require("cardDialog")->property("visible").toBool(),"recovery_editor_available");
            check(m_window->property("repairingStoredCard").toBool(),"recovery_editor_recognizes_damage");
            screenshot("recovery-editor");close("cardDialog");
            m_app.startReview(deck);check(waitUntil([this] {return !m_app.busy();}),"recovery_operation_completed");check(m_app.queueCount()==1,"recovery_healthy_review_available");
            m_app.stopReview();check(waitUntil([this] {return !m_app.busy();}),"recovery_operation_completed");
            return finish();
        }
        if (selectedCase==QStringLiteral("local-only")) {
            if (!check(m_app.cards().isEmpty(),"local_only_isolated_collection")) return finish();
            const auto settle=[this] { check(waitUntil([this] {return !m_app.busy();})&&m_app.lastError().isEmpty(),"local_only_operation_completed"); };
            const auto find=[](const QVariantList &records,const QString &field,const QString &value) {
                for (const QVariant &entry:records) if (entry.toMap().value(field).toString()==value) return entry.toMap();
                return QVariantMap{};
            };
            m_app.createDeck(QStringLiteral("Health"));settle();
            const QString parent=find(m_app.decks(),"name","Health").value("id").toString();
            m_app.createDeck(QStringLiteral("Records"),{},parent);settle();
            m_app.createDeck(QStringLiteral("Geography"));settle();
            const QString child=find(m_app.decks(),"name","Records").value("id").toString();
            const QString open=find(m_app.decks(),"name","Geography").value("id").toString();
            const auto add=[&](const QString &deck,const QString &front) {
                check(m_app.saveCard({},deck,QStringLiteral("basic"),front,QStringLiteral("Answer"),{},1),"local_only_seed");settle();
                return find(m_app.cards(),"front",front).value("id").toString();
            };
            const QString inherited=add(child,QStringLiteral("Which record is private?"));
            const QString own=add(open,QStringLiteral("Where is my storage unit?"));
            const QString plain=add(open,QStringLiteral("What is the capital of Peru?"));
            const auto trigger=[&](const char *const menuName,const char *const itemName) {
                QObject *const menu=require(menuName);
                check(QMetaObject::invokeMethod(menu,"open"),"local_only_menu_opens");QTest::qWait(150);
                screenshot(QStringLiteral("local-only-%1").arg(QString::fromLatin1(itemName)));
                QObject *const action=visualObject(menu->property("contentItem").value<QQuickItem *>(),itemName);
                if (!action) throw std::runtime_error("The local only menu item is unavailable.");
                check(QMetaObject::invokeMethod(action,"triggered"),"local_only_menu_toggles");settle();
                check(QMetaObject::invokeMethod(menu,"close"),"local_only_menu_closes");QTest::qWait(100);
            };
            const auto effective=[&](const QString &id) { return find(m_app.cards(),"id",id).value("localOnlyEffective").toBool(); };
            resize(1320,860);m_window->setProperty("page",1);QTest::qWait(150);
            const auto detail=[&](const QString &id) {
                check(m_window->setProperty("selectedCardId",id),"local_only_card_selected");call("openSelectedDetail");QTest::qWait(300);
            };
            m_app.setSelectedDeckId(parent);settle();QTest::qWait(150);
            trigger("libraryDeckActionsMenu","deckLocalOnly");
            detail(own);trigger("cardDetailActionsMenu","cardLocalOnly");close("cardDetailDialog");
            check(effective(inherited)&&effective(own)&&!effective(plain),"local_only_marks_reach_the_right_cards");
            screenshot("local-only-library");
            m_app.setSelectedDeckId(open);settle();QTest::qWait(150);screenshot("local-only-library-mixed");
            detail(inherited);screenshot("local-only-detail");close("cardDetailDialog");
            m_app.startReview(child);settle();m_window->setProperty("page",0);QTest::qWait(200);screenshot("local-only-review");
            m_app.stopReview();settle();
            m_window->setProperty("page",1);detail(own);trigger("cardDetailActionsMenu","cardLocalOnly");close("cardDetailDialog");
            check(!effective(own)&&effective(inherited),"local_only_unmark_affects_one_card");
            return finish();
        }
        if (selectedCase==QStringLiteral("startup")) {
            check(m_app.lastError().isEmpty(),"startup_without_storage_error",m_app.lastError().value("code").toString());
            check(!m_app.cards().isEmpty(),"startup_reads_existing_collection");
            for (const QVariant &value:m_app.cards())
                check(betterflash::model::cardFromMap(value.toMap()).has_value(),"startup_card_content_valid");
            return finish();
        }
        if (!check(m_app.decks().isEmpty() && m_app.cards().isEmpty() && m_app.history().isEmpty(),
                   "isolated_empty_collection", "Use a fresh --data-dir for this sweep.")) return finish();
        if (!check(!m_voice.enabled(), "microphone_disabled")) return finish();
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
        resize(1320, 860);
        m_window->requestActivate();
        QTest::qWait(100);
        screenshot("first-run");
        const int themeType = qmlTypeId("BetterFlash",1,0,"Theme");
        QObject *const theme = m_engine.singletonInstance<QObject *>(themeType);
        if (!theme) throw std::runtime_error("The theme singleton was not found.");
        check(!theme->property("hasChoice").toBool(), "theme_has_no_initial_user_override");
        check(theme->property("dark").toBool() == (QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Light),
              "theme_follows_system_until_choice");
        check(theme->property("monoFont").toString().contains(QStringLiteral("IBM Plex Mono")), "theme_uses_IBM_Plex_Mono");
        if (!theme->property("dark").toBool()) click("themeToggle");
        seedDecks();
        const QString image = importImage();
        createCardThroughEditor(image);
        seedCards(image);
        check(m_app.cards().size() >= 22, "fixture_cards_created");
        if (visible("cardDetailDialog")) close("cardDetailDialog");
        if (selectedCase == QStringLiteral("phone")) {
            resize(390, 780);
            key(Qt::Key_1, Qt::AltModifier);
            call("setDeck", {m_deckA, true});
            check(!require("reviewIdle")->property("paneOpen").toBool(), "phone_review_starts_with_tree");
            phoneDeckTree();
            m_app.startReview(m_deckA);
            if (!check(waitUntil([this] { return !m_app.busy() && m_app.reviewing(); }), "phone_review_started")) return finish();
            phone("dark");
            resize(1200, 820);
            click("themeToggle");
            phone("light");
            return finish();
        }
        libraryScopesAndDeckPaths();
        if (selectedCase==QStringLiteral("library")) return finish();
        generatedCardVisibility();
        generatedCardRequest();
        if (selectedCase==QStringLiteral("generation")) return finish();
        reviewIdleBrowser();
        dueSearchPreservesContext();
        if (selectedCase==QStringLiteral("due-search")) return finish();
        const QColor firstColor = m_window->color();
        desktop("dark");
        compactDesktop("dark");
        phone("dark");
        click("themeToggle");
        check(m_window->color() != firstColor, "theme_changes_palette");
        desktop("light");
        compactDesktop("light");
        phone("light");
        click("themeToggle");
        check(m_window->color() == firstColor, "theme_round_trip");
        QObject *const themePreferences = theme->property("preferences").value<QObject *>();
        if (!themePreferences) throw std::runtime_error("The theme preferences were not found.");
        check(QMetaObject::invokeMethod(themePreferences,"sync"), "theme_preferences_sync_available");
        QTest::qWait(100);
        QSettings persisted;
        persisted.sync();
        persisted.beginGroup(QStringLiteral("appearance"));
        const bool persistedChoice = persisted.value(QStringLiteral("hasThemeChoice")).toBool();
        const bool persistedDark = persisted.value(QStringLiteral("savedDark")).toBool();
        persisted.endGroup();
        check(theme->property("hasChoice").toBool() && persistedChoice
              && themePreferences->property("savedDark").toBool() == theme->property("dark").toBool(), "theme_choice_is_persisted",
              QStringLiteral("hasChoice=%1 persistedChoice=%2 persistedDark=%3 dark=%4")
                  .arg(theme->property("hasChoice").toBool()).arg(persistedChoice)
                  .arg(persistedDark).arg(theme->property("dark").toBool()));
        resize(1320, 860);
        m_app.stopReview();
        atomicize();
        reviewLifecycle();
        check(!m_voice.enabled(), "microphone_remains_disabled");
        return finish();
    }

    void failure(const QString &message) { check(false, "sweep_exception", message); }

    bool finish()
    {
        for (const QString &warning : std::as_const(m_warnings)) check(false, "qml_warning", warning);
        const QJsonObject report{{"success",m_success},{"checks",m_checks},{"screenshots",m_screenshots},
                                 {"qmlWarnings",QJsonArray::fromStringList(m_warnings)}};
        QSaveFile file(QDir(m_directory).filePath(QStringLiteral("report.json")));
        const QByteArray bytes = QJsonDocument(report).toJson(QJsonDocument::Indented);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
            m_success = false;
            qCritical().noquote() << "GUI_SWEEP_WRITE: Cannot save report to" << m_directory << file.errorString();
        }
        return m_success;
    }

    QStringList &warnings() { return m_warnings; }

private:
    bool check(bool condition, const QString &name, const QString &detail = {})
    {
        m_checks.append(QJsonObject{{"name",name},{"passed",condition},{"detail",detail}});
        if (!condition) { m_success = false; qCritical().noquote() << "GUI_SWEEP:" << name << detail; }
        return condition;
    }

    QObject *object(const QString &name) const
    {
        if (!m_window) return nullptr;
        if (QObject *const owned = m_window->findChild<QObject *>(name)) return owned;
        return visualObject(m_window->contentItem(),name);
    }
    QObject *require(const QString &name) const
    {
        QObject *const value = object(name);
        if (!value) throw std::runtime_error(("Missing QML hook: " + name).toStdString());
        return value;
    }
    QQuickItem *item(const QString &name) const
    {
        QQuickItem *const value = qobject_cast<QQuickItem *>(require(name));
        if (!value) throw std::runtime_error(("QML hook is not an item: " + name).toStdString());
        return value;
    }
    bool visible(const QString &name) const { return require(name)->property("visible").toBool(); }
    QRectF rect(const QString &name) const
    {
        QQuickItem *const value = item(name);
        return value->mapRectToScene(QRectF(QPointF(), QSizeF(value->width(), value->height())));
    }
    void focus(const QString &name) { item(name)->forceActiveFocus(Qt::OtherFocusReason); QTest::qWait(30); }
    void key(Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        m_window->requestActivate();
        QTest::qWait(20);
        QTest::keyClick(m_window, key, modifiers);
        QTest::qWait(65);
    }
    void click(const QString &name)
    {
        QQuickItem *const value = item(name);
        check(value->isVisible() && value->isEnabled(), "clickable_" + name);
        const QPoint position = rect(name).center().toPoint();
        if (!check(QRect(QPoint(),m_window->size()).contains(position),"click_target_inside_window_"+name,
                   QStringLiteral("point=%1,%2 window=%3x%4").arg(position.x()).arg(position.y()).arg(m_window->width()).arg(m_window->height()))) return;
        QTest::mouseClick(m_window, Qt::LeftButton, Qt::NoModifier, position);
        QTest::qWait(85);
    }
    QJSValue call(const QString &name, const QVariantList &arguments = {})
    {
        QJSValueList values;
        for (const QVariant &value : arguments) values.append(m_engine.toScriptValue(value));
        QJSValue function = m_root.property(name);
        const QJSValue result = function.callWithInstance(m_root, values);
        if (result.isError()) throw std::runtime_error((name + ": " + result.toString()).toStdString());
        QTest::qWait(80);
        m_window->grabWindow();
        return result;
    }
    void close(const QString &name)
    {
        QObject *const popup = require(name);
        if (!QMetaObject::invokeMethod(popup, "close")) popup->setProperty("visible", false);
        QTest::qWait(60);
    }
    void resize(int width, int height)
    {
        m_window->resize(width,height);
        QTest::qWait(150);
    }
    void screenshot(const QString &name)
    {
        QTest::qWait(120);
        const QString filename = name + QStringLiteral(".png");
        const QString path = QDir(m_directory).filePath(filename);
        const bool saved = m_window->grabWindow().save(path);
        check(saved, "screenshot_" + name, saved ? filename : path);
        if (saved) m_screenshots.append(filename);
    }
    void layouts(const QString &suffix)
    {
        const QRectF main = rect("mainContent");
        const QRectF nav = rect("sideNavigation");
        const QRectF header = rect("globalHeader");
        check(main.width() >= m_window->width() - nav.width() - 1.1, "main_full_width_" + suffix,
              QStringLiteral("main=%1 window=%2 nav=%3").arg(main.width()).arg(m_window->width()).arg(nav.width()));
        check((!visible("globalHeader") || main.top() >= header.bottom() - 1.1) && main.bottom() <= m_window->height() + 1.1,
              "pinned_bars_reserve_space_" + suffix);
        const auto names = {QStringLiteral("reviewHeader"),QStringLiteral("libraryDeckPane"),QStringLiteral("libraryCardPane"),QStringLiteral("libraryCardActions"),QStringLiteral("settingsTopBar")};
        for (const QString &name : names) {
            if (!item(name)->isVisible()) continue;
            const QRectF bounds = rect(name);
            check(bounds.left() >= -1.1 && bounds.right() <= m_window->width() + 1.1,
                  "toolbar_inside_window_" + suffix + "_" + name);
        }
    }
    void wheel(const QString &name, const QString &suffix)
    {
        QObject *const flick = flickableFor(require(name));
        if (!check(flick != nullptr, "scroll_available_" + suffix + "_" + name)) return;
        flick->setProperty("contentY", 0.0);
        QTest::qWait(50);
        const qreal width = flick->property("width").toDouble();
        const qreal contentWidth = flick->property("contentWidth").toDouble();
        check(contentWidth <= width + 1.5, "no_horizontal_scroll_" + suffix + "_" + name,
              QStringLiteral("content=%1 viewport=%2").arg(contentWidth).arg(width));
        QQuickItem *const viewport=qobject_cast<QQuickItem *>(flick);
        if (!viewport) throw std::runtime_error("A scroll viewport is not a visual item.");
        const QRectF visibleViewport=viewport->mapRectToScene(QRectF(0,0,viewport->width(),viewport->height()))
            .intersected(QRectF(QPointF(),m_window->size()));
        if (!check(!visibleViewport.isEmpty(),"scroll_target_visible_"+suffix+"_"+name)) return;
        const QPointF position=visibleViewport.center();
        QTest::mouseMove(m_window,position.toPoint());
        qreal last = flick->property("contentY").toDouble();
        const qreal start = last;
        bool monotonic = true;
        for (int iteration = 0; iteration < 40; ++iteration) {
            QWheelEvent event(position,m_window->mapToGlobal(position.toPoint()),QPoint(),QPoint(0,-120),
                              Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
            QTest::lastMouseTimestamp += 35;
            event.setTimestamp(static_cast<quint64>(QTest::lastMouseTimestamp));
            QCoreApplication::sendEvent(m_window,&event);
            QTest::qWait(30);
            const qreal current = flick->property("contentY").toDouble();
            if (current + 0.5 < last) monotonic = false;
            last = current;
            const qreal maximum = std::max(0.0,flick->property("contentHeight").toDouble()-flick->property("height").toDouble());
            if (last >= maximum - 1.0 && iteration > 2) break;
        }
        QTest::qWait(120);
        if (flick->property("contentY").toDouble() + 0.5 < last) monotonic = false;
        const bool overflows = flick->property("contentHeight").toDouble() > flick->property("height").toDouble() + 5;
        check(monotonic, "wheel_never_backwards_" + suffix + "_" + name);
        check(!overflows || last > start + 1, "wheel_advances_" + suffix + "_" + name,
              QStringLiteral("start=%1 final=%2 contentHeight=%3 viewport=%4").arg(start).arg(last)
              .arg(flick->property("contentHeight").toDouble()).arg(flick->property("height").toDouble()));
    }
    QString currentVariant() const
    {
        const QVariantMap card = m_app.currentCard();
        return card.value("variantId",card.value("id")).toString();
    }
    QString cardId(const QVariantMap &card) const { return card.value("cardId",card.value("id")).toString(); }
    QString deckNamed(const QString &name) const
    {
        for (const QVariant &value : m_app.decks()) {
            const QVariantMap record = value.toMap();
            if (record.value("name").toString() == name) return record.value("id").toString();
        }
        return {};
    }
    void seedDecks()
    {
        m_app.createDeck("Fixture A", "Native interaction verification.");
        m_app.createDeck("Fixture B", "Second deck for keyboard navigation.");
        if (!check(waitUntil([this] { return !m_app.busy() && m_app.decks().size() == 2; }), "fixture_decks_created"))
            throw std::runtime_error("Could not create fixture decks.");
        m_deckA = deckNamed("Fixture A");
        m_deckB = deckNamed("Fixture B");
        m_app.createDeck("Fixture A child", "Nested fixture deck.", m_deckA);
        m_app.createDeck("Fixture B child", "Second nested fixture deck.", m_deckB);
        if (!check(waitUntil([this] { return !m_app.busy() && m_app.decks().size() == 4; }), "fixture_hierarchy_created"))
            throw std::runtime_error("Could not create fixture hierarchy.");
        m_deckChild = deckNamed("Fixture A child");
        call("setDeck",{m_deckA});
    }
    QString importImage()
    {
        const QString path = QDir(m_directory).filePath("fixture-image.png");
        QImage image(160,110,QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        painter.setPen(QPen(Qt::black,2));
        painter.drawRect(12,12,136,86);
        painter.drawLine(12,98,148,12);
        painter.end();
        if (!check(image.save(path), "fixture_image_written")) throw std::runtime_error("Could not save fixture image.");
        QObject *const media = m_engine.rootContext()->contextProperty("media").value<QObject *>();
        if (!media) throw std::runtime_error("MediaStore context was not found.");
        QSignalSpy imported(media,SIGNAL(imageImported(QString)));
        check(imported.isValid(), "image_import_signal_available");
        const bool invoked = QMetaObject::invokeMethod(media,"importImage",Q_ARG(QUrl,QUrl::fromLocalFile(path)),Q_ARG(QString,QStringLiteral("verification image")));
        if (!check(invoked && waitUntil([&imported] { return !imported.isEmpty(); }), "image_imported"))
            throw std::runtime_error("Could not import fixture image: " + media->property("error").toString().toStdString());
        return imported.first().first().toString();
    }
    void createCardThroughEditor(const QString &image)
    {
        key(Qt::Key_N,Qt::ControlModifier);
        if (!check(visible("cardDialog"), "new_card_keyboard_opens_modal")) throw std::runtime_error("Ctrl+N did not open the card editor.");
        QObject *const editor = require("editorSource");
        focus("editorSource");
        key(Qt::Key_J,Qt::ControlModifier | Qt::ShiftModifier);
        check(visible("cardCheckDialog") && require("cardCheckDialog")->property("checkMode")=="correctness",
              "correctness_shortcut_uses_draft");
        key(Qt::Key_H,Qt::ControlModifier | Qt::ShiftModifier);
        check(require("cardCheckDialog")->property("checkMode")=="correctness","check_shortcuts_suspended_in_result");
        close("cardCheckDialog");
        focus("editorSource");
        key(Qt::Key_H,Qt::ControlModifier | Qt::ShiftModifier);
        check(visible("cardCheckDialog") && require("cardCheckDialog")->property("checkMode")=="completeness",
              "completeness_shortcut_uses_draft");
        close("cardCheckDialog");
        editor->setProperty("text",QStringLiteral("\\[cloze1:Paris\\]\n\n---\n\nA literal example."));
        check(call("currentCardDraft").property("kind").toString()==QStringLiteral("basic"),"escaped_marker_example_remains_basic");
        editor->setProperty("text",QStringLiteral("[cloze1:unfinished\n\n---\n\nAn answer."));
        check(call("currentCardDraft").property("kind").toString()==QStringLiteral("cloze"),"incomplete_marker_is_validated_as_cloze");
        editor->setProperty("text",QStringLiteral("A remembered phrase"));
        editor->setProperty("cursorPosition",19);
        focus("editorSource");
        key(Qt::Key_Return,Qt::ControlModifier);
        const QString split = editor->property("text").toString();
        static const QRegularExpression separator(QStringLiteral("(?m)^---[ \\t]*$"));
        check(split.count(separator) == 1, "editor_split_creates_one_separator");
        key(Qt::Key_Return,Qt::ControlModifier);
        check(editor->property("text").toString() == split, "editor_split_moves_without_duplicate");
        check(QMetaObject::invokeMethod(editor,"select",Q_ARG(int,2),Q_ARG(int,12)), "editor_selection_available");
        key(Qt::Key_C,Qt::ControlModifier | Qt::ShiftModifier);
        check(editor->property("text").toString().contains(QStringLiteral("[cloze1:remembered]")), "editor_cloze_wraps_selection");
        QObject *const picker = require("imageDialog");
        const QUrl imageUrl = QUrl::fromLocalFile(QDir(m_directory).filePath(QStringLiteral("fixture-image.png")));
        picker->setProperty("currentFolder",QUrl::fromLocalFile(m_directory));
        const QString beforeImage = editor->property("text").toString();
        const int imageCursor = editor->property("cursorPosition").toInt();
        key(Qt::Key_I,Qt::ControlModifier | Qt::ShiftModifier);
        check(visible("imageDialog"), "editor_image_keyboard_opens_file_dialog");
        QTest::qWait(150);
        close("imageDialog");
        const bool selected = picker->setProperty("selectedFile",imageUrl);
        check(selected && picker->property("selectedFile").toUrl() == imageUrl, "image_file_dialog_selects_fixture");
        editor->setProperty("cursorPosition",0);
        check(QMetaObject::invokeMethod(picker,"accepted"), "image_file_dialog_dispatches_valid_selection");
        const QString insertedImage = QString(image).replace(QStringLiteral("verification image"),QStringLiteral("image"));
        const QString expectedImageSource = beforeImage.left(imageCursor) + QLatin1Char('\n') + insertedImage
            + QLatin1Char('\n') + beforeImage.mid(imageCursor);
        QObject *const media = m_engine.rootContext()->contextProperty("media").value<QObject *>();
        check(waitUntil([editor,&expectedImageSource] { return editor->property("text").toString() == expectedImageSource; }), "editor_image_inserts_markdown_at_saved_cursor",
              QStringLiteral("actual=%1 expected=%2 mediaError=%3 imageSession=%4 editorSession=%5")
              .arg(editor->property("text").toString(),expectedImageSource,media ? media->property("error").toString() : QStringLiteral("missing"))
              .arg(m_window->property("imageSession").toInt()).arg(m_window->property("editorSession").toInt()));
        if (visible("imageDialog")) close("imageDialog");
        m_window->requestActivate();
        check(QTest::qWaitForWindowActive(m_window,1000), "window_active_after_image_picker");
        focus("editorSource");
        const QString code = QStringLiteral("std::expected<int, Error>\nsecond line with \\::literal");
        editor->setProperty("text",code + QStringLiteral("\n\n---\n\nBack"));
        QMetaObject::invokeMethod(editor,"select",Q_ARG(int,0),Q_ARG(int,static_cast<int>(code.size())));
        key(Qt::Key_C,Qt::ControlModifier | Qt::ShiftModifier);
        const QString encoded = editor->property("text").toString();
        check(encoded.contains(QStringLiteral("[cloze1:")) && encoded.contains(QStringLiteral("std::expected"))
              && encoded.contains(QString(2,QLatin1Char('\\'))+QStringLiteral("::literal"))
              && encoded.contains(QLatin1Char('\n')), "editor_cloze_escapes_cpp_and_preserves_multiline");
        const qsizetype delimiter = encoded.indexOf(QStringLiteral("\n\n---\n\n"));
        if (delimiter < 0) throw std::runtime_error("Editor lost the side separator.");
        QMetaObject::invokeMethod(editor,"select",Q_ARG(int,0),Q_ARG(int,static_cast<int>(delimiter)));
        key(Qt::Key_C,Qt::ControlModifier|Qt::ShiftModifier);
        check(editor->property("text").toString()==encoded&&!m_window->property("localCardError").toString().isEmpty(),
              "cloze_hiding_rejects_overlapping_existing_group");
        editor->setProperty("text",encoded.left(delimiter) + QStringLiteral("\n\n") + image + QStringLiteral("\n\n---\n\nExtra explanation.\n\n") + image);
        const int before = m_app.cards().size();
        key(Qt::Key_S,Qt::ControlModifier);
        check(!visible("cardDialog"), "save_card_keyboard_closes_modal");
        check(waitUntil([this,before] { return !m_app.busy() && m_app.cards().size() == before + 1; }), "editor_card_persisted");
        if (m_app.cards().isEmpty()) throw std::runtime_error("Editor card was not persisted.");
        const QVariantMap card = m_app.cards().first().toMap();
        check(card.value("kind").toString() == QStringLiteral("cloze") && card.value("front").toString().contains(image)
              && card.value("back").toString().contains(image), "cloze_inferred_and_images_on_both_sides");
        const QString editableId = card.value("id").toString();
        check(visible("cardPreviewDialog"),"new_card_opens_preview");
        click("previewAddAnotherCard");
        check(visible("cardDialog") && call("currentCardDraft").property("deckId").toString()==m_deckA
              && call("currentCardDraft").property("front").toString().isEmpty(), "new_card_preview_continues_in_same_deck");
        close("cardDialog");
        call("openCardEditor",{editableId});
        check(visible("cardDialog"), "inversion_editor_opens_existing_card");
        check(require("cardDifficulty")->setProperty("currentIndex", 7), "set_manual_difficulty");
        editor->setProperty("text",QStringLiteral("Question\n---\none two"));
        focus("editorSource");
        check(QMetaObject::invokeMethod(editor,"select",Q_ARG(int,13),Q_ARG(int,16)), "select_first_part");
        click("markAnswerPart");
        const int end = editor->property("text").toString().size();
        focus("editorSource");
        check(QMetaObject::invokeMethod(editor,"select",Q_ARG(int,end-3),Q_ARG(int,end)), "select_second_part");
        click("markAnswerPart");
        check(call("currentCardDraft").property("points").toInt()==2, "marked_parts_derive_tally");
        call("markAnswerSelection");
        check(call("currentCardDraft").property("points").toInt()==2, "empty_selection_preserves_tally");
        m_window->setProperty("localCardError",QString{});
        require("cardKind")->setProperty("currentIndex",0);
        QTest::qWait(100);
        require("editorSource")->setProperty("text",QStringLiteral("Inversion source question\n\n---\n\nInversion source answer"));
        click("createInverted");
        require("editorTabs")->setProperty("currentIndex",1);
        QTest::qWait(100);
        const QString invertedPrefix = QStringLiteral("Ask the question that this answers based on deck context: ");
        const QString invertedPreview = require("invertedFrontPreview")->property("markdown").toString();
        check(visible("invertedFrontPreview") && invertedPreview.startsWith(invertedPrefix + QStringLiteral("\n\n"))
              && invertedPreview.endsWith(QStringLiteral("Inversion source answer")), "inversion_preview_uses_exact_prefix",
              QStringLiteral("kind=%1 inverted=%2 combo=%3 preview=%4 source=%5")
                  .arg(require("cardKind")->property("currentValue").toString())
                  .arg(require("createInverted")->property("checked").toBool())
                  .arg(require("cardKind")->property("currentIndex").toInt())
                  .arg(invertedPreview,require("editorSource")->property("text").toString()));
        key(Qt::Key_S,Qt::ControlModifier);
        check(waitUntil([this,editableId] {
            if (m_app.busy()) return false;
            for (const QVariant &value : m_app.cards()) {
                const QVariantMap candidate = value.toMap();
                if (candidate.value("id").toString() == editableId)
                    return candidate.value("kind").toString() == QStringLiteral("reverse");
            }
            return false;
        }), "inversion_editor_saves_reverse_card",
        QStringLiteral("id=%1 kind=%2 dialog=%3").arg(editableId).arg(card.value("kind").toString()).arg(visible("cardDialog")));
        check(waitUntil([this] { return visible("cardDetailDifficulty"); }), "rated_card_shows_difficulty");
        QObject *const detail = require("cardDetailDialog");
        QObject *const palette = m_engine.singletonInstance<QObject *>(qmlTypeId("BetterFlash",1,0,"Theme"));
        for (const int side : {0, 1}) {
            if (side == 1) check(QMetaObject::invokeMethod(palette, "toggle"), "detail_switch_theme");
            check(detail->setProperty("activeSide", side) && visible("cardDetailDifficulty")
                  && require("cardDetailDifficulty")->property("rating").toInt() == 7,
                  QStringLiteral("detail_difficulty_on_side_%1").arg(side));
            QTest::qWait(100);
            screenshot(QStringLiteral("difficulty-side-%1").arg(side));
        }
        check(QMetaObject::invokeMethod(palette, "toggle"), "detail_restore_theme");
        close("cardDetailDialog");
        call("openCardEditor",{editableId});
        check(require("createInverted")->property("checked").toBool(), "inversion_editor_restores_checked_state");
        check(require("cardDifficulty")->property("currentIndex").toInt() == 7, "manual_difficulty_survives_reopening");
        check(require("cardDifficulty")->setProperty("currentIndex", 0), "clear_manual_difficulty");
        click("createInverted");
        key(Qt::Key_S,Qt::ControlModifier);
        check(waitUntil([this,editableId] {
            if (m_app.busy()) return false;
            for (const QVariant &value : m_app.cards())
                if (value.toMap().value("id").toString() == editableId)
                    return value.toMap().value("kind").toString() == QStringLiteral("basic");
            return false;
        }), "inversion_editor_uncheck_restores_basic_schedule");
        check(waitUntil([this] { return visible("cardDetailDialog") && visible("cardDetailDifficulty")
                  && require("cardDetailDifficulty")->property("rating").toInt() == 0; }),
              "cleared_difficulty_shows_unset_in_detail");
        close("cardDetailDialog");
        call("openCardEditor",{editableId});
        check(require("cardDifficulty")->property("currentIndex").toInt() == 0, "manual_difficulty_stays_cleared");
        click("createInverted");
        key(Qt::Key_S,Qt::ControlModifier);
        check(waitUntil([this,editableId] {
            if (m_app.busy()) return false;
            for (const QVariant &value : m_app.cards())
                if (value.toMap().value("id").toString() == editableId)
                    return value.toMap().value("kind").toString() == QStringLiteral("reverse");
            return false;
        }), "inversion_editor_recheck_preserves_reverse_schedule");
    }
    void seedCards(const QString &image)
    {
        QString question;
        QString answer = QStringLiteral("[part:First] [part:Second] [part:Third]\n\n");
        for (int paragraph = 0; paragraph < 60; ++paragraph) {
            question += QStringLiteral("Recall point %1, then explain its relationship to the next point.\n\n").arg(paragraph + 1);
            answer += QStringLiteral("Explanation %1 gives a concrete example with enough detail to require scrolling.\n\n").arg(paragraph + 1);
        }
        question += QStringLiteral("```cpp\nconst auto value = std::expected<int, int>{42};\n```\n\n$e^{i\\pi}+1=0$\n\n") + image;
        answer += QStringLiteral("```python\nvalues = tuple(range(4))\n```\n\n$\\frac{1}{2}$\n\n") + image;
        for (int index = 0; index < 20; ++index) m_app.saveCard({},m_deckA,"basic",QStringLiteral("Fixture %1\n\n").arg(index)+question,answer,"verification",3);
        m_app.saveCard({},m_deckB,"basic","Second-deck question","Second-deck answer","verification",1);
        m_app.saveCard({},m_deckChild,"basic","Nested question","Nested answer","verification",1);
        if (!check(waitUntil([this] { return !m_app.busy() && m_app.cards().size() == 23; },10000), "fixture_notes_persisted"))
            throw std::runtime_error("Could not persist fixture notes.");
        for (const QVariant &value : m_app.cards()) {
            const QVariantMap card = value.toMap();
            if (card.value("deckId").toString() == m_deckA && card.value("kind").toString() == "basic") { m_longCard = card.value("id").toString();break; }
        }
        assert(!m_longCard.isEmpty());
    }
    void libraryScopesAndDeckPaths()
    {
        call("setDeck",{m_deckA});
        m_window->setProperty("page",1);
        QObject *const library=require("libraryPage");
        QObject *const search=m_engine.rootContext()->contextProperty("librarySearch").value<QObject *>();
        if (!search) throw std::runtime_error("The Library search controller is missing.");
        const bool semantic=search->property("semanticEnabled").toBool();
        search->setProperty("semanticEnabled",false);
        const QString originalScope=library->property("cardScope").toString();
        const auto list=[](QObject *object,const char *property) {
            const QVariant raw=object->property(property);
            return raw.metaType()==QMetaType::fromType<QJSValue>()?raw.value<QJSValue>().toVariant().toList():raw.toList();
        };
        const auto contains=[&list](QObject *object,const char *property,const QString &id) {
            for (const QVariant &value:list(object,property)) if (value.toMap().value("id").toString()==id) return true;
            return false;
        };
        library->setProperty("selectedCardIds", QVariantList{});
        check(!visible("libraryCardPreview"), "library_preview_requires_selection");
        QObject *const cards = require("libraryCardList");
        focus("libraryCardList");
        cards->setProperty("currentIndex", 0);
        QTest::qWait(150);
        const auto *const firstRow = cards->property("currentItem").value<QQuickItem *>();
        if (!firstRow) throw std::runtime_error("No Library card to select.");
        QTest::mouseClick(m_window, Qt::LeftButton, Qt::NoModifier,
                          firstRow->mapToScene(firstRow->boundingRect().center()).toPoint());
        check(waitUntil([this] { return visible("libraryPreviewContent"); })
              && !visible("cardDetailDialog"), "library_selection_previews_without_dialog");
        const QString previewId = m_window->property("selectedCardId").toString();
        check(!previewId.isEmpty() && list(library, "selectedCardIds") == QVariantList{previewId},
              "library_preview_tracks_selection");
        screenshot("library-selected");
        wheel("libraryPreviewContent", "preview");
        click("libraryPreviewToggle");
        check(!visible("libraryPreviewContent") && visible("libraryPreviewToggle"), "library_preview_collapses");
        click("libraryPreviewToggle");
        check(visible("libraryPreviewContent"), "library_preview_reopens");
        const auto *const pane = item("libraryCardPreview");
        const auto *const divider = item("libraryPreviewDivider");
        const auto dragDivider = [&](int distance) {
            const QPoint start = divider->mapToScene(divider->boundingRect().center()).toPoint();
            const QPoint end = start + QPoint(0, distance);
            QTest::mousePress(m_window, Qt::LeftButton, Qt::NoModifier, start);
            QTest::mouseMove(m_window, end);
            QTest::qWait(50);
            QTest::mouseRelease(m_window, Qt::LeftButton, Qt::NoModifier, end);
            QTest::qWait(50);
        };
        const qreal initialHeight = pane->height();
        dragDivider(qRound(initialHeight) - 25);
        check(!visible("libraryPreviewContent"), "library_drag_collapses_preview");
        const qreal foldedHeight = pane->height();
        dragDivider(-12);
        check(visible("libraryPreviewContent") && qAbs(pane->height() - foldedHeight - 12) <= 1,
              "library_drag_reopens_without_jump");
        dragDivider(9);
        check(qAbs(pane->height() - foldedHeight - 3) <= 1, "library_drag_near_collapse_tracks_pointer");
        dragDivider(qRound(pane->height() - initialHeight));
        click("libraryPreviewDetails");
        check(visible("cardDetailDialog") && require("cardDetailDialog")->property("cardId").toString() == previewId,
              "library_preview_opens_selected_details");
        close("cardDetailDialog");
        library->setProperty("selectedCardIds", QVariantList{});
        QTest::qWait(100);
        const auto *const row = cards->property("currentItem").value<QQuickItem *>();
        if (!row) throw std::runtime_error("No current card row for preview double-click.");
        const QPoint center = row->mapToScene(row->boundingRect().center()).toPoint();
        QTest::mouseDClick(m_window, Qt::LeftButton, Qt::NoModifier, center);
        check(waitUntil([this] { return visible("cardDetailDialog"); })
              && require("cardDetailDialog")->property("cardId").toString() == previewId,
              "library_double_click_opens_same_details");
        close("cardDetailDialog");

        resize(390, 780);
        library->setProperty("phoneCardsOpen", true);
        QTest::qWait(150);
        const QVariantList phoneCards = list(library, "pageCards");
        if (!phoneCards.isEmpty()) {
            cards->setProperty("currentIndex", 0);
            QTest::qWait(100);
            const auto *const row = cards->property("currentItem").value<QQuickItem *>();
            if (!row) throw std::runtime_error("No phone Library card to open.");
            QTest::mouseClick(m_window, Qt::LeftButton, Qt::NoModifier,
                              row->mapToScene(row->boundingRect().center()).toPoint());
            check(waitUntil([this] { return visible("cardDetailDialog"); })
                  && require("cardDetailDialog")->property("cardId") == phoneCards.first().toMap().value("id"),
                  "phone_tap_opens_card_details");
            close("cardDetailDialog");
            check(!visible("libraryCardPreview"), "phone_selection_keeps_full_list");
            screenshot("library-selected-phone");
        }
        resize(1320, 860);
        call("setDeck", {m_deckChild});
        const QVariantList childRows = list(library, "pageCards");
        if (!childRows.isEmpty()) {
            library->setProperty("selectedCardIds", QVariantList{childRows.first().toMap().value("id")});
            check(waitUntil([this] {return visible("libraryPreviewContent");}), "preview_after_deck_change");
            QTest::qWait(150);
            screenshot("library-selected-back");
        }
        call("setDeck", {m_deckA});
        QString childCard,otherCard;
        QSet<QString> own,descendants,all;
        for (const QVariant &value:m_app.cards()) {
            const QVariantMap card=value.toMap();const QString id=card.value("id").toString();all.insert(id);
            if (card.value("deckId").toString()==m_deckA) {own.insert(id);descendants.insert(id);}
            if (card.value("deckId").toString()==m_deckChild) {childCard=id;descendants.insert(id);}
            if (card.value("deckId").toString()==m_deckB) otherCard=id;
        }
        assert(!childCard.isEmpty()&&!otherCard.isEmpty());
        for (const QString &scope:{QStringLiteral("deck"),QStringLiteral("subdecks"),QStringLiteral("collection")}) {
            library->setProperty("cardScope",scope);
            const QSet<QString> expected=scope==QStringLiteral("deck")?own:scope==QStringLiteral("subdecks")?descendants:all;
            check(waitUntil([&] {
                QSet<QString> actual;
                for(const QVariant &value:list(library,"visibleCards"))actual.insert(value.toMap().value("id").toString());
                return actual==expected;
            }),"library_scope_visible_"+scope);
        }
        library->setProperty("selectedCardIds",QVariantList{m_longCard,otherCard});
        check(!visible("libraryCardPreview"), "library_preview_hidden_for_multiple_cards");
        library->setProperty("cardSelectionAnchorId",otherCard);
        library->setProperty("cardScope",QStringLiteral("deck"));
        const QString selectionAnchor=library->property("cardSelectionAnchorId").toString();
        check(list(library,"selectedCardIds")==QVariantList{m_longCard}
              &&(selectionAnchor.isEmpty()||own.contains(selectionAnchor)),"library_narrow_scope_prunes_hidden_selection",
              QStringLiteral("scope=%1; selected=%2; anchor=%3").arg(library->property("cardScope").toString(),
                  QString::fromUtf8(QJsonDocument::fromVariant(list(library,"selectedCardIds")).toJson(QJsonDocument::Compact)),selectionAnchor));
        library->setProperty("selectedCardIds",QVariantList{m_longCard,otherCard});
        QJSValue libraryObject=m_engine.newQObject(library);
        const QJSValue drag=libraryObject.property("beginDrag").callWithInstance(libraryObject,
            {m_engine.toScriptValue(QStringLiteral("cards")),m_engine.toScriptValue(m_longCard),m_engine.toScriptValue(QPointF{})});
        check(!drag.isError()&&drag.toBool()&&list(library,"dragCardIds")==QVariantList{m_longCard},"library_drag_excludes_hidden_selected_cards");
        const QJSValue canceled=libraryObject.property("cancelDrag").callWithInstance(libraryObject);
        check(!canceled.isError(),"library_drag_fixture_canceled");
        m_window->setProperty("cardSearchText",QStringLiteral("question"));
        library->setProperty("cardScope",QStringLiteral("subdecks"));
        check(waitUntil([&] {return !search->property("busy").toBool()&&contains(library,"visibleCards",childCard);}),
              "library_subdeck_search_finds_descendant");
        check(!contains(library,"visibleCards",otherCard),"library_subdeck_search_excludes_unrelated_deck");
        library->setProperty("cardScope",QStringLiteral("deck"));
        check(waitUntil([&] {return !search->property("busy").toBool()&&!contains(library,"visibleCards",childCard);}),
              "library_exact_search_excludes_descendant");
        library->setProperty("cardScope",QStringLiteral("collection"));
        check(waitUntil([&] {return !search->property("busy").toBool()&&contains(library,"visibleCards",otherCard);}),
              "library_collection_search_finds_unrelated_deck");
        m_window->setProperty("cardSearchText",QString{});
        library->setProperty("cardScope",originalScope);
        search->setProperty("semanticEnabled",semantic);
        check(call("deckPath",{m_deckChild}).toString().contains(QStringLiteral("::")),"card_picker_uses_hierarchical_paths");
        call("openCardEditor",{m_longCard});
        m_window->setProperty("editorDestinationDeckId",m_deckChild);
        m_app.updateDeck(m_deckChild,QStringLiteral("A reordered child"),{},m_deckA);
        check(waitUntil([&] {return !m_app.busy()&&require("cardDeck")->property("currentValue").toString()==m_deckChild;})
              &&call("currentCardDraft").property("deckId").toString()==m_deckChild,"card_picker_preserves_destination_id_on_reorder");
        close("cardDialog");
        m_app.updateDeck(m_deckChild,QStringLiteral("Fixture A child"),QStringLiteral("Nested fixture deck."),m_deckA);
        check(waitUntil([this] {return !m_app.busy();}),"card_picker_fixture_restored");
    }

    void dueSearchPreservesContext()
    {
        resize(860,600);
        key(Qt::Key_2,Qt::AltModifier);
        call("setDeck",{m_deckA,true});
        QObject *const library=require("libraryPage");
        QObject *const search=m_engine.rootContext()->contextProperty("librarySearch").value<QObject *>();
        if (!search) throw std::runtime_error("The library search context is unavailable.");
        const auto list=[](QObject *object,const char *name) {
            const QVariant raw=object->property(name);
            return raw.metaType()==QMetaType::fromType<QJSValue>() ? raw.value<QJSValue>().toVariant().toList() : raw.toList();
        };
        QString target,originalDue;
        for (const QVariant &value:m_app.cards()) {
            const QVariantMap card=value.toMap();
            if (card.value("deckId").toString()!=m_deckA||card.value("id").toString()==m_longCard
                ||!card.value("front").toString().startsWith(QStringLiteral("Fixture "))) continue;
            target=card.value("id").toString();
            originalDue=card.value("variants").toList().first().toMap().value("due").toString();
            break;
        }
        if (!check(!target.isEmpty(),"due_search_fixture_available")) return;
        const bool semantic=search->property("semanticEnabled").toBool();
        const QString originalFilter=library->property("filterState").toString();
        const QString originalQuery=m_window->property("cardSearchText").toString();
        search->setProperty("semanticEnabled",false);
        library->setProperty("filterState",QStringLiteral("due"));
        m_window->setProperty("cardSearchText",QStringLiteral("Fixture"));
        check(waitUntil([search] {return !search->property("busy").toBool();}),"due_search_initial_query_settled");

        const QString connection=QStringLiteral("gui-due-search-")+betterflash::model::uuid();
        {
            QSqlDatabase database=QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),connection);
            database.setDatabaseName(m_app.storagePath());
            if (!database.open()) throw std::runtime_error(("Cannot open due-search fixture database: "+database.lastError().text()).toStdString());
            const auto setDue=[&](const QString &due) {
                QSqlQuery query(database);
                if (!query.prepare(QStringLiteral("UPDATE review_variants SET due=? WHERE card_id=?"))) return false;
                query.addBindValue(due);query.addBindValue(target);
                return query.exec()&&query.numRowsAffected()>0;
            };
            const QString future=QDateTime::currentDateTimeUtc().addSecs(8).toString(Qt::ISODateWithMs);
            if (!check(setDue(future),"due_search_future_fixture_saved",m_app.storagePath())) return;
            m_app.refresh();
            check(waitUntil([this,search] {return !m_app.busy()&&!search->property("busy").toBool();}),"due_search_filtered_query_settled");
            const auto containsTarget=[&] {
                for (const QVariant &value:list(library,"visibleCards"))
                    if (value.toMap().value("id").toString()==target) return true;
                return false;
            };
            check(!containsTarget(),"due_search_excludes_future_card");
            const QVariantList visible=list(library,"visibleCards");
            const int lastPage=list(library,"cardPages").size()-1;
            check(lastPage>0&&!visible.isEmpty(),"due_search_has_navigation_context");
            if (!visible.isEmpty()) library->setProperty("searchPageAnchorId",visible.first().toMap().value("id"));
            check(QMetaObject::invokeMethod(library,"changePage",Q_ARG(QVariant,QVariant(lastPage))),"due_search_navigates_result_page");
            QTest::qWait(80);
            const int page=library->property("pageIndex").toInt();
            const QString anchor=library->property("pageAnchorId").toString();
            const QString selected=m_window->property("selectedCardId").toString();
            QSignalSpy resets(search,SIGNAL(resultsAboutToChange()));
            check(resets.isValid(),"due_search_context_signal_available");
            check(waitUntil([&] {return !search->property("busy").toBool()&&containsTarget();},12000),"due_search_discovers_newly_due_card");
            bool anchorStillVisible=false;
            for (const QVariant &entry:list(library,"pageCards"))
                if (entry.toMap().value("id").toString()==anchor) anchorStillVisible=true;
            check(resets.isEmpty()&&library->property("pageIndex").toInt()==page
                  &&anchorStillVisible
                  &&m_window->property("selectedCardId").toString()==selected,"due_search_retains_result_context",
                  QStringLiteral("searchResetSignals=%1 page=%2->%3 anchor=%4->%5 selected=%6->%7")
                      .arg(resets.size()).arg(page).arg(library->property("pageIndex").toInt())
                      .arg(anchor,library->property("pageAnchorId").toString(),selected,m_window->property("selectedCardId").toString()));
            library->setProperty("filterState",QString());
            check(setDue(QDateTime::currentDateTimeUtc().addSecs(5).toString(Qt::ISODateWithMs)),"due_search_metadata_fixture_saved");
            m_app.refresh();
            check(waitUntil([this,search] {return !m_app.busy()&&!search->property("busy").toBool();}),"due_search_unfiltered_query_settled");
            const QVariantList allVisible=list(library,"visibleCards");
            if (!allVisible.isEmpty()) library->setProperty("searchPageAnchorId",allVisible.first().toMap().value("id"));
            check(QMetaObject::invokeMethod(library,"changePage",Q_ARG(QVariant,QVariant(list(library,"cardPages").size()-1))),"due_search_navigates_metadata_page");
            QTest::qWait(80);
            const int metadataPage=library->property("pageIndex").toInt();
            const QString metadataAnchor=library->property("pageAnchorId").toString();
            QSignalSpy metadataResets(search,SIGNAL(resultsAboutToChange()));
            check(waitUntil([&] {
                for (const QVariant &entry:search->property("results").toList()) {
                    const QVariantMap result=entry.toMap();
                    if (result.value("id").toString()==target) return result.value("dueCount").toInt()>0;
                }
                return false;
            },10000),"due_search_updates_cached_result_metadata");
            QTest::qWait(80);
            check(metadataResets.isEmpty()&&library->property("pageIndex").toInt()==metadataPage
                  &&library->property("pageAnchorId").toString()==metadataAnchor,"due_search_metadata_preserves_navigation",
                  QStringLiteral("searchResetSignals=%1 page=%2->%3 anchor=%4->%5").arg(metadataResets.size())
                      .arg(metadataPage).arg(library->property("pageIndex").toInt()).arg(metadataAnchor,library->property("pageAnchorId").toString()));
            check(setDue(originalDue),"due_search_fixture_restored",m_app.storagePath());
            database.close();
        }
        QSqlDatabase::removeDatabase(connection);
        m_window->setProperty("cardSearchText",originalQuery);
        library->setProperty("filterState",originalFilter);
        search->setProperty("semanticEnabled",semantic);
        m_app.refresh();
        check(waitUntil([this] {return !m_app.busy();}),"due_search_cleanup_finished");
    }
    void phoneDeckTree()
    {
        for (int i = 0; i < 6; ++i)
            m_app.createDeck(QStringLiteral("Practice %1").arg(i));
        if (!check(waitUntil([this] { return !m_app.busy() && m_app.decks().size() >= 10; }),
                   "phone_tree_fixture_ready")) return;
        screenshot("phone-deck-tree");
        click("reviewDeckTreeBottom");
        check(!item("reviewDeckTreeBottom")->isEnabled() && item("reviewDeckTreeTop")->isEnabled(),
              "phone_tree_reaches_bottom");
        click("reviewDeckTreeTop");
        check(!item("reviewDeckTreeTop")->isEnabled() && item("reviewDeckTreeBottom")->isEnabled(),
              "phone_tree_returns_to_top");
        QPointingDevice *const device = QTest::createTouchDevice();
        const auto touch = [this, device](const QString &target, int duration) {
            const QPoint center = rect(target).center().toPoint();
            QTest::touchEvent(m_window, device).press(0, center, m_window);
            QTest::qWait(duration);
            QTest::touchEvent(m_window, device).release(0, center, m_window);
            QTest::qWait(150);
        };
        touch("reviewDeckBranch_" + m_deckA, 60);
        check(object("reviewDeckNode_" + m_deckChild) && !visible("reviewDeckDetails")
              && !visible("reviewDeckMenu"), "phone_branch_only_expands");
        screenshot("phone-deck-branch");
        touch("reviewDeckNode_" + m_deckA, QGuiApplication::styleHints()->mousePressAndHoldInterval() + 150);
        check(visible("reviewDeckMenu") && !visible("reviewDeckDetails"), "phone_hold_only_opens_menu");
        close("reviewDeckMenu");
        check(waitUntil([this] { return !visible("reviewDeckMenu"); }), "phone_tree_menu_closed");
        QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 20);
        touch("reviewDeckNode_" + m_deckA, 60);
        check(visible("reviewDeckDetails") && !visible("reviewDeckMenu"), "phone_tap_only_opens_details");
        screenshot("phone-deck-details");
        call("navigateBack");
        check(visible("reviewDeckTree") && !visible("reviewDeckDetails"), "phone_back_restores_tree");
    }
    void reviewIdleBrowser()
    {
        m_app.stopReview();
        check(waitUntil([this] {return !m_app.busy()&&!m_app.reviewing();}),"review_idle_ready");
        call("runAction",{QStringLiteral("reviewPage")});
        check(visible("reviewIdle")&&!visible("reviewWorkspace"),"idle_review_overview_visible");
        const QVariantList cards=m_app.cards(),history=m_app.history();
        call("setDeck",{m_deckChild,true});
        check(m_app.selectedDeckId()==m_deckChild,"overview_selects_child_deck");
        call("setDeck",{m_deckA,true});
        check(m_app.selectedDeckId()==m_deckA&&m_app.cards()==cards&&m_app.history()==history,
              "overview_navigation_preserves_collection");
        QObject *const ai=m_engine.rootContext()->contextProperty("ai").value<QObject *>();
        check(ai&&!ai->property("busy").toBool(),"overview_selection_does_not_start_inference");
        key(Qt::Key_2,Qt::AltModifier);
    }
    QQuickItem *paneToggle(bool rightSide,bool collapsed) const
    {
        std::function<QQuickItem *(QQuickItem *)> find=[&](QQuickItem *parent)->QQuickItem * {
            if (parent->isVisible()&&parent->property("rightSide").isValid()&&parent->property("collapsed").isValid()
                &&parent->property("rightSide").toBool()==rightSide&&parent->property("collapsed").toBool()==collapsed) return parent;
            for (QQuickItem *const child:parent->childItems()) if (QQuickItem *const found=find(child)) return found;
            return nullptr;
        };
        QQuickItem *const result=find(item("libraryPage"));
        if (!result) throw std::runtime_error("The library pane toggle is unavailable.");
        return result;
    }
    void togglePane(bool rightSide,bool collapsed)
    {
        QQuickItem *const control=paneToggle(rightSide,collapsed);
        const QPoint position=control->mapRectToScene(QRectF(0,0,control->width(),control->height())).center().toPoint();
        QTest::mouseClick(m_window,Qt::LeftButton,Qt::NoModifier,position);
        QTest::qWait(100);
    }
    void desktop(const QString &theme)
    {
        resize(1320,860);
        key(Qt::Key_2,Qt::AltModifier);
        call("setDeck",{m_deckA}); call("pickCard",{m_longCard});
        check(m_window->property("page").toInt()==1&&visible("libraryCardList"),"library_navigation_"+theme);
        wheel("libraryCardList",theme+"_desktop");
        const QVariantList cards=m_app.cards(),history=m_app.history();
        const qreal scrollBefore=require("libraryCardList")->property("contentY").toDouble();
        call("openSelectedDetail");
        check(visible("cardDetailDialog")&&require("cardDetailDialog")->property("cardId").toString()==m_longCard,
              "selected_card_opens_detail_"+theme);
        wheel("cardDetailDialog",theme+"_detail");
        close("cardDetailDialog");
        check(m_window->property("selectedCardId").toString()==m_longCard&&m_app.cards()==cards&&m_app.history()==history,
              "detail_close_preserves_selection_and_records_"+theme);
        check(std::abs(require("libraryCardList")->property("contentY").toDouble()-scrollBefore)<1.1,
              "detail_close_preserves_library_scroll_"+theme);
        togglePane(true,false);
        check(!visible("libraryCardPane"),"card_pane_collapses_"+theme);
        togglePane(true,true);
        check(visible("libraryCardPane")&&m_window->property("selectedCardId").toString()==m_longCard,
              "card_pane_reopens_with_selection_"+theme);
        togglePane(false,false);
        check(!require("libraryPage")->property("effectiveLeftOpen").toBool()&&visible("libraryCardPane"),
              "deck_pane_collapses_without_hiding_cards_"+theme);
        togglePane(false,true);
        key(Qt::Key_3,Qt::AltModifier); key(Qt::Key_2,Qt::AltModifier);
        check(m_window->property("selectedCardId").toString()==m_longCard,"navigation_preserves_selected_card_"+theme);
        click("navToggle");
        check(m_window->property("navCollapsed").toBool(),"navigation_collapses_"+theme);
        click("navReview"); click("navLibrary");
        check(m_window->property("page").toInt()==1&&m_window->property("selectedCardId").toString()==m_longCard,
              "collapsed_navigation_preserves_context_"+theme);
        click("navToggle");
        check(!m_window->property("navCollapsed").toBool(),"navigation_reopens_"+theme);
        layouts(theme+"_desktop"); screenshot(theme+"-desktop-library");
        keyboardNavigation(theme); review(theme);
        key(Qt::Key_4,Qt::AltModifier);
        require("settingsPage")->setProperty("section",1);
        QTest::qWait(100); wheel("settingsScroll",theme+"_desktop_keyboard");
        screenshot(theme+"-desktop-keyboard"); rebind(theme);
    }
    void rebind(const QString &theme)
    {
        call("openRebind",{QStringLiteral("commandPalette")});
        check(visible("rebindDialog"), "shortcut_rebinding_modal_" + theme);
        key(Qt::Key_K,Qt::ControlModifier | Qt::ShiftModifier);
        check(!m_window->property("rebindSequence").toString().isEmpty(), "shortcut_capture_uses_key_combination_" + theme);
        click("saveBinding");
        check(!visible("rebindDialog"), "shortcut_binding_saved_" + theme);
        key(Qt::Key_K,Qt::ControlModifier | Qt::ShiftModifier);
        check(visible("commandPalette"), "custom_shortcut_activates_immediately_" + theme);
        close("commandPalette");
        call("openRebind",{QStringLiteral("commandPalette")});
        key(Qt::Key_N,Qt::ControlModifier);
        click("saveBinding");
        check(visible("rebindDialog") && m_window->property("rebindError").toString().contains(QStringLiteral("SHORTCUT_CONFLICT")),
              "shortcut_conflict_keeps_modal_open_" + theme);
        close("rebindDialog");
        QObject *const shortcuts = m_engine.rootContext()->contextProperty("shortcuts").value<QObject *>();
        if (!shortcuts) throw std::runtime_error("Shortcut manager was not found.");
        check(QMetaObject::invokeMethod(shortcuts,"reset"), "shortcut_reset_available_" + theme);
        key(Qt::Key_K,Qt::ControlModifier);
        check(visible("commandPalette"), "shortcut_reset_restores_defaults_" + theme);
        close("commandPalette");
    }
    void keyboardNavigation(const QString &theme)
    {
        key(Qt::Key_K,Qt::ControlModifier);
        check(visible("commandPalette"), "command_palette_keyboard_" + theme);
        require("commandSearch")->setProperty("text",QStringLiteral("Fixture B"));
        key(Qt::Key_Down);
        key(Qt::Key_Up);
        key(Qt::Key_Return);
        check(waitUntil([this] { return m_app.selectedDeckId() == m_deckB && !visible("commandPalette"); }),
              "command_palette_switches_deck_" + theme);
        key(Qt::Key_L,Qt::ControlModifier);
        check(visible("deckSearchField")&&require("deckSearchField")->property("activeFocus").toBool(),
              "deck_search_keyboard_focuses_field_"+theme);
        QObject *const library=require("libraryPage");
        library->setProperty("deckSearchText",QStringLiteral("Fixture A"));
        QTest::qWait(80); key(Qt::Key_Return);
        const QVariant raw=library->property("treeRows");
        const QVariantList rows=raw.metaType()==QMetaType::fromType<QJSValue>()?raw.value<QJSValue>().toVariant().toList():raw.toList();
        int target=-1;
        for (qsizetype index=0;index<rows.size();++index)
            if (rows[index].toMap().value("id").toString()==m_deckA) target=static_cast<int>(index);
        check(target>=0,"deck_search_finds_matching_record_"+theme);
        require("libraryDeckTree")->setProperty("currentIndex",target);
        focus("libraryDeckTree"); key(Qt::Key_Return);
        check(waitUntil([this] {return m_app.selectedDeckId()==m_deckA;}),"deck_search_selects_deck_"+theme);
        library->setProperty("deckSearchText",QString());
        call("pickCard",{m_longCard});
        key(Qt::Key_E,Qt::ControlModifier);
        check(visible("cardDialog") && m_window->property("editingCardId").toString() == m_longCard,
              "edit_selected_card_keyboard_" + theme);
        require("editorTabs")->setProperty("currentIndex",1);
        QTest::qWait(120);
        wheel("editorPreviewScroll",theme + "_desktop_preview");
        screenshot(theme + "-desktop-editor");
        close("cardDialog");
    }
    void ensureLongCurrent()
    {
        for (int index = 0; index < 8 && (m_app.currentCard().value("kind").toString() != "basic"
                                           || m_app.currentCard().value("pointCount").toInt() < 3); ++index) {
            const QString before = currentVariant();
            m_app.deferCard();
            waitUntil([this,before] { return !m_app.busy() && currentVariant() != before; });
        }
    }
    void checkReviewQueuePreview(const QString &suffix)
    {
        if (visible("reviewQueueReopen")) click("reviewQueueReopen");
        QObject *const preview=require("reviewQueuePreview");
        const QVariantList pending=m_app.pendingCards(),history=m_app.history(),cards=m_app.cards();
        const QString selected=currentVariant();
        check(preview->property("count").toInt()==m_app.reviewCards().size()
              &&preview->property("activeVariantId").toString()==selected,"timeline_matches_review_session_"+suffix);
        const qreal minimum=preview->property("minimumScroll").toDouble(),maximum=preview->property("maximumScroll").toDouble();
        focus("reviewQueueScrollBar"); key(Qt::Key_End);
        check(std::abs(preview->property("contentX").toDouble()-maximum)<2.0,"timeline_keyboard_reaches_end_"+suffix);
        key(Qt::Key_Home);
        check(std::abs(preview->property("contentX").toDouble()-minimum)<2.0,"timeline_keyboard_reaches_start_"+suffix);
        check(currentVariant()==selected&&m_app.pendingCards()==pending&&m_app.history()==history&&m_app.cards()==cards,
              "timeline_scroll_preserves_review_records_"+suffix);
        click("reviewQueueCollapse");
        check(!visible("reviewQueueBar")&&visible("reviewQueueReopen"),"timeline_collapses_"+suffix);
        click("reviewQueueReopen");
        check(visible("reviewQueueBar")&&currentVariant()==selected,"timeline_reopens_without_changing_card_"+suffix);
        focus("reviewQuestion");
    }
    void reviewLifecycle()
    {
        m_app.stopReview(); check(waitUntil([this] {return !m_app.busy()&&!m_app.reviewing();}),"short_review_setup");
        call("runAction",{QStringLiteral("reviewPage")}); m_app.startReview(m_deckB);
        if (!check(waitUntil([this] {return !m_app.busy()&&m_app.reviewing();}),"short_review_starts")) return;
        const int count=m_app.history().size();
        focus("reviewQuestion"); click("revealAnswer"); click("grade3");
        check(waitUntil([this,count] {return !m_app.busy()&&m_app.queueCount()==0&&m_app.history().size()==count+1;}),
              "short_review_commits_last_grade");
        m_app.stopReview();
        check(waitUntil([this] {return !m_app.busy()&&!m_app.reviewing()&&visible("reviewIdle");}),"review_end_restores_overview");
    }
    void review(const QString &theme)
    {
        m_app.stopReview(); check(waitUntil([this] {return !m_app.busy()&&!m_app.reviewing();}),"review_setup_"+theme);
        key(Qt::Key_1,Qt::AltModifier); m_app.startReview(m_deckA);
        if (!check(waitUntil([this] {return !m_app.busy()&&m_app.reviewing()&&!m_app.currentCard().isEmpty();}),"review_started_"+theme))
            throw std::runtime_error("Review did not start.");
        check(visible("reviewWorkspace")&&visible("reviewPause")&&!visible("reviewIdle"),"active_review_workspace_visible_"+theme);
        ensureLongCurrent(); checkReviewQueuePreview(theme+"_initial");
        const QString selected=currentVariant(); const QVariantList pending=m_app.pendingCards();
        click("reviewPause"); check(waitUntil([this] {return m_app.paused();}),"review_pause_control_"+theme);
        const double elapsed=m_app.responseSeconds(); QTest::qWait(100);
        check(std::abs(m_app.responseSeconds()-elapsed)<0.03&&currentVariant()==selected&&m_app.pendingCards()==pending,
              "pause_preserves_timing_and_queue_"+theme);
        click("reviewPause"); check(waitUntil([this] {return !m_app.paused();}),"review_resume_control_"+theme);
        focus("reviewQuestion");
        check(!m_app.answerRevealed(),"review_answer_starts_hidden_"+theme);
        key(Qt::Key_Space);
        check(m_app.answerRevealed()&&visible("reviewAnswer"),"review_keyboard_reveals_answer_"+theme);
        wheel("reviewScroll",theme+"_desktop_review");
        const int history=m_app.history().size(),queue=m_app.queueCount();
        check(m_app.currentCard().value("pointCount").toInt()==3,"partial_grade_three_point_fixture_"+theme);
        focus("reviewQuestion"); key(Qt::Key_2);
        check(waitUntil([this] { return object("answerPart0") && visible("answerPart0"); }),"partial_grade_keyboard_shows_parts_"+theme);
        click("answerPart0");
        click("gradePartialConfirm");
        check(waitUntil([this,history,queue] {return !m_app.busy()&&m_app.history().size()==history+1&&m_app.queueCount()==queue-1&&!visible("partialControls");}),
              "partial_grade_commits_and_advances_"+theme);
        bool partialRecorded=false;
        for (const QVariant &value:m_app.history()) {
            const QVariantMap review=value.toMap();
            if (review.value("variantId").toString()==selected)
                partialRecorded=review.value("grade").toInt()==1&&std::abs(review.value("recallFraction").toDouble()-1.0/3.0)<0.001;
        }
        check(partialRecorded,"partial_grade_records_one_third_recall_"+theme);
        const QString cursor=currentVariant();
        const QVariantList pendingAfterGrade=m_app.pendingCards(),historyAfterGrade=m_app.history(),cardsAfterGrade=m_app.cards();
        const auto selectTimeline=[this](const QString &variant) {
            const QVariantList timeline=m_app.reviewCards();
            int index=-1;
            for (qsizetype position=0;position<timeline.size();++position)
                if (timeline[position].toMap().value("variantId").toString()==variant) index=static_cast<int>(position);
            if (index<0) return false;
            require("reviewQueuePreview")->setProperty("currentIndex",index);
            focus("reviewQueuePreview"); key(Qt::Key_Return);
            return waitUntil([this,variant] {return !m_app.busy()&&currentVariant()==variant;});
        };
        check(selectTimeline(selected)&&m_app.reviewingCompletedCard()&&m_app.answerRevealed()
              &&m_app.pendingCards()==pendingAfterGrade&&m_app.history()==historyAfterGrade&&m_app.cards()==cardsAfterGrade,
              "timeline_inspects_completed_card_without_mutation_"+theme);
        check(selectTimeline(cursor)&&!m_app.reviewingCompletedCard()&&!m_app.answerRevealed()
              &&m_app.pendingCards()==pendingAfterGrade&&m_app.history()==historyAfterGrade&&m_app.cards()==cardsAfterGrade,
              "timeline_returns_to_pending_card_without_mutation_"+theme);
        const QString next=currentVariant(); const QVariantList recorded=m_app.history(),schedules=m_app.cards();
        focus("deferCard"); key(Qt::Key_Space);
        check(waitUntil([this,next] {return !m_app.busy()&&currentVariant()!=next;})
              &&m_app.history()==recorded&&m_app.cards()==schedules,"defer_keyboard_does_not_grade_"+theme);
        focus("postponeCard"); key(Qt::Key_Space);
        check(visible("postponeDialog"),"postpone_keyboard_opens_dialog_"+theme);
        const QString postponed=currentVariant(); const int postponedCount=m_app.queueCount();
        click("postponeConfirm");
        check(waitUntil([this,postponedCount] {return !m_app.busy()&&m_app.queueCount()==postponedCount-1&&!visible("postponeDialog");})
              &&currentVariant()!=postponed&&m_app.history()==recorded,"postpone_commits_without_grade_"+theme);
        click("reviewSummary");
        QObject *const ai=m_engine.rootContext()->contextProperty("ai").value<QObject *>();
        check(visible("aiDialog")&&ai&&!ai->property("busy").toBool(),"summary_requires_explicit_generation_"+theme);
        close("aiDialog");
        const QString beforeNavigation=currentVariant(); const QVariantList navigationQueue=m_app.pendingCards();
        key(Qt::Key_2,Qt::AltModifier);
        check(waitUntil([this] {return m_app.paused();})&&currentVariant()==beforeNavigation&&m_app.pendingCards()==navigationQueue,
              "review_navigation_pauses_and_retains_session_"+theme);
        key(Qt::Key_1,Qt::AltModifier); click("reviewPause");
        check(waitUntil([this] {return !m_app.paused()&&visible("reviewWorkspace");}),"review_navigation_resumes_workspace_"+theme);
        layouts(theme+"_desktop_review");
    }
    void phone(const QString &theme)
    {
        resize(390,780);
        key(Qt::Key_2,Qt::AltModifier);
        call("setDeck",{m_deckA});
        call("pickCard",{m_longCard});
        check(visible("libraryCardList"),"phone_library_cards_available_"+theme);
        check(require("libraryCardList")->property("count").toInt() == m_engine.newQObject(require("libraryPage")).property("visibleCards").toVariant().toList().size(),
              "phone_library_scroll_reaches_all_cards_" + theme);
        wheel("libraryCardList",theme+"_phone_library"); screenshot(theme+"-phone-library");
        call("openSelectedDetail"); check(visible("cardDetailDialog"),"phone_card_detail_opens_"+theme);
        screenshot(theme + "-phone-card-detail");
        click("detailNarrate");
        check(visible("cardNarrationDialog"), "phone_detail_narration_" + theme);
        close("cardNarrationDialog");
        click("detailEdit");
        check(visible("cardDialog"), "phone_editor_modal_" + theme);
        const qreal modalWidth = require("cardDialog")->property("width").toDouble();
        const qreal modalHeight = require("cardDialog")->property("height").toDouble();
        check(modalWidth <= m_window->width() && modalHeight <= m_window->height(), "phone_editor_fits_window_" + theme);
        require("editorTabs")->setProperty("currentIndex", 0);
        focus("editorSource");
        QTest::qWait(100);
        QQuickItem *const source = item("editorSource");
        const bool focusOnPress = source->property("activeFocusOnPress").toBool();
        source->setProperty("activeFocusOnPress", false);
        QSignalSpy keyboard(source, SIGNAL(requestKeyboard()));
        const QPoint press = source->mapToScene(QPointF(40, 24)).toPoint();
        QPointingDevice *const screen = QTest::createTouchDevice();
        QTest::touchEvent(m_window, screen).press(0, press, m_window);
        QTest::qWait(100);
        // Android can deliver a word selection before TextArea recognizes its own hold.
        const QString word = source->property("text").toString().section(' ', 0, 0);
        const int length = static_cast<int>(word.size());
        QInputMethodEvent selection({}, {{QInputMethodEvent::Selection, length, -length, {}}});
        check(QCoreApplication::sendEvent(source, &selection) && !word.isEmpty()
              && source->property("selectedText").toString() == word, "phone_ime_selects_word_" + theme);
        QTest::touchEvent(m_window, screen).release(0, press, m_window);
        QTest::qWait(100);
        check(source->property("selectedText").toString() == word, "phone_selection_survives_release_" + theme);
        check(keyboard.isValid() && keyboard.isEmpty(), "phone_selection_without_keyboard_" + theme);
        screenshot(theme + "-phone-selection");
        click("editorKeyboardButton");
        check(keyboard.count() == 1 && source->property("selectedText").toString() == word,
              "phone_keyboard_action_preserves_selection_" + theme);
        keyboard.clear();
        QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 20);
        QTest::touchEvent(m_window, screen).press(0, press, m_window);
        QTest::touchEvent(m_window, screen).release(0, press, m_window);
        QTest::qWait(100);
        check(source->property("selectedText").toString().isEmpty(), "phone_tap_places_caret_" + theme);
        check(keyboard.count() == 1, "phone_tap_requests_keyboard_" + theme);
        keyboard.clear();
        const QPoint start = press + QPoint(0, 95);
        QTest::touchEvent(m_window, screen).press(0, start, m_window);
        QTest::qWait(30);
        QTest::touchEvent(m_window, screen).move(0, start - QPoint(0, 45), m_window);
        QTest::qWait(30);
        QTest::touchEvent(m_window, screen).move(0, press, m_window);
        QTest::touchEvent(m_window, screen).release(0, press, m_window);
        QTest::qWait(100);
        check(keyboard.isEmpty(), "phone_swipe_without_keyboard_" + theme);
        source->setProperty("activeFocusOnPress", focusOnPress);
        require("editorTabs")->setProperty("currentIndex",1);
        QTest::qWait(100);
        wheel("editorPreviewScroll",theme + "_phone_preview");
        screenshot(theme + "-phone-editor");
        close("cardDialog");
        key(Qt::Key_1,Qt::AltModifier);
        if (m_app.paused()) click("reviewPause");
        check(waitUntil([this] {return m_app.reviewing()&&!m_app.paused()&&visible("reviewWorkspace");}),
              "phone_review_resumes_after_navigation_"+theme);
        QObject *const defer = require("deferCard");
        QObject *const postpone = require("postponeCard");
        const bool deferTouchTips = defer->property("touchToolTips").toBool();
        const bool postponeTouchTips = postpone->property("touchToolTips").toBool();
        defer->setProperty("touchToolTips", true);
        postpone->setProperty("touchToolTips", true);
        const int holdInterval = QGuiApplication::styleHints()->mousePressAndHoldInterval();
        QGuiApplication::styleHints()->setMousePressAndHoldInterval(500);
        const auto tipVisible = [](QObject *button) {
            QQmlExpression expression(qmlContext(button), button, QStringLiteral("ToolTip.visible"));
            const QVariant value = expression.evaluate();
            if (expression.hasError()) throw std::runtime_error(expression.error().toString().toStdString());
            return value.toBool();
        };
        const auto touchButton = [this,screen](const QString &name, bool pressed) {
            const QPoint point = rect(name).center().toPoint();
            if (pressed) QTest::touchEvent(m_window, screen).press(0, point, m_window);
            else QTest::touchEvent(m_window, screen).release(0, point, m_window);
        };
        const QString deferred = currentVariant();
        const QVariantList reviewHistory = m_app.history(), reviewSchedules = m_app.cards();
        touchButton("deferCard", true);
        QTest::qWait(60);
        check(!tipVisible(defer), "phone_short_press_has_no_tooltip_" + theme);
        touchButton("deferCard", false);
        check(waitUntil([this,deferred] { return !m_app.busy() && currentVariant() != deferred; })
              && !m_app.pendingCards().isEmpty()
              && m_app.pendingCards().last().toMap().value("variantId").toString() == deferred
              && m_app.history() == reviewHistory && m_app.cards() == reviewSchedules,
              "phone_first_defer_tap_moves_card_to_queue_end_" + theme);
        const QString afterDefer = currentVariant();
        const QVariantList afterDeferQueue = m_app.pendingCards();
        for (const QString &name : {QStringLiteral("deferCard"), QStringLiteral("postponeCard")}) {
            QObject *const button = require(name);
            touchButton(name, true);
            QTest::qWait(400);
            check(!tipVisible(button), "phone_hold_waits_before_tooltip_" + theme + "_" + name);
            QTest::qWait(170);
            check(tipVisible(button) && !visible("postponeDialog"),
                  "phone_500ms_hold_shows_tooltip_" + theme + "_" + name);
            touchButton(name, false);
            QTest::qWait(80);
            check(!tipVisible(button) && currentVariant() == afterDefer
                  && m_app.pendingCards() == afterDeferQueue && m_app.history() == reviewHistory
                  && m_app.cards() == reviewSchedules && !visible("postponeDialog"),
                  "phone_hold_release_preserves_review_" + theme + "_" + name);
        }
        touchButton("postponeCard", true);
        QTest::qWait(50);
        touchButton("postponeCard", false);
        check(waitUntil([this] { return visible("postponeDialog"); }), "phone_postpone_tap_opens_dialog_" + theme);
        close("postponeDialog");
        defer->setProperty("touchToolTips", deferTouchTips);
        postpone->setProperty("touchToolTips", postponeTouchTips);
        QGuiApplication::styleHints()->setMousePressAndHoldInterval(holdInterval);
        ensureLongCurrent(); if (!m_app.answerRevealed()) {focus("reviewQuestion"); key(Qt::Key_Space);}
        wheel("reviewScroll",theme+"_phone_review"); checkReviewQueuePreview(theme+"_phone");
        layouts(theme+"_phone_review"); screenshot(theme+"-phone-review");
        key(Qt::Key_3,Qt::AltModifier);
        check(waitUntil([this] { return visible("historyPage"); }), "phone_history_available_"+theme);
        screenshot(theme+"-phone-history");
        key(Qt::Key_4,Qt::AltModifier);
        require("settingsPage")->setProperty("section",1);
        QTest::qWait(100);
        wheel("settingsScroll",theme + "_phone_keyboard");
        layouts(theme + "_phone_keyboard");
        screenshot(theme + "-phone-keyboard");
        dialogsFit(theme);
    }
    void compactDesktop(const QString &theme)
    {
        resize(860,600); key(Qt::Key_2,Qt::AltModifier); call("setDeck",{m_deckA}); call("pickCard",{m_longCard});
        check(visible("libraryCardPane"),"compact_library_cards_available_"+theme);
        togglePane(true,false); check(!visible("libraryCardPane"),"compact_card_pane_collapses_"+theme);
        togglePane(true,true);
        check(visible("libraryCardPane")&&m_window->property("selectedCardId").toString()==m_longCard,
              "compact_card_pane_restores_selection_"+theme);
        layouts(theme+"_compact_desktop"); screenshot(theme+"-compact-desktop-library");
    }
    void dialogsFit(const QString &theme)
    {
        const auto checkDialog = [this,&theme](const QString &name) {
            QObject *const dialog = require(name);
            const qreal width = dialog->property("width").toDouble();
            const qreal height = dialog->property("height").toDouble();
            check(visible(name) && width > 0 && width <= m_window->width() && height > 0 && height <= m_window->height(),
                  "phone_modal_fits_" + theme + "_" + name,
                  QStringLiteral("dialog=%1x%2 window=%3x%4").arg(width).arg(height).arg(m_window->width()).arg(m_window->height()));
            close(name);
        };
        call("openDeckEditor",{m_deckA});
        checkDialog("deckDialog");
        call("openRebind",{QStringLiteral("newCard")});
        checkDialog("rebindDialog");
        call("openCredentials",{QStringLiteral("voice")});
        require("credentialValue")->setProperty("text",QStringLiteral("isolated-fixture-secret"));
        checkDialog("credentialDialog");
        check(require("credentialValue")->property("text").toString().isEmpty(), "cancel_clears_credential_field_" + theme);
        for (const QString &action:{QStringLiteral("openVoiceConfig"),QStringLiteral("openAiConfig"),QStringLiteral("openSyncConfig")}) {
            call(action); check(m_window->property("page").toInt()==3&&visible("settingsPage"),"settings_action_opens_page_"+theme+"_"+action);
        }
        call("openPostpone");
        checkDialog("postponeDialog");
        call("openSummary");
        checkDialog("aiDialog");
        call("openAllHistory");
        check(m_window->property("page").toInt()==2,"history_action_opens_history_page_"+theme);
        call("confirmDelete",{QStringLiteral("card"),m_longCard,QStringLiteral("Fixture")});
        checkDialog("deleteDialog");
        call("showError",{QStringLiteral("GUI_FIXTURE"),QStringLiteral("A verification error."),QStringLiteral("Isolated fixture details.")});
        checkDialog("errorDialog");
    }
    void generatedCardVisibility()
    {
        call("setDeck",{m_deckA});
        m_window->setProperty("page",1);
        const int initial = m_app.cards().size();
        check(m_app.saveCard({},m_deckA,QStringLiteral("reverse"),QStringLiteral("Fixture reversible source"),
                            QStringLiteral("Source answer"),{},1)
              && waitUntil([this,initial] {return !m_app.busy()&&m_app.cards().size()==initial+1;}),
              "generation_reverse_source_saved");
        QString sourceId;
        for (const QVariant &value:m_app.cards()) {
            const QVariantMap card=value.toMap();
            if (card.value("front").toString()==QStringLiteral("Fixture reversible source"))
                sourceId=card.value("id").toString();
        }
        m_window->setProperty("cardSearchText",QStringLiteral("Fixture"));
        require("libraryPage")->setProperty("filterKind",QStringLiteral("reverse"));
        call("pickCard",{sourceId});
        call("openSelectedDetail");
        const int before = m_app.cards().size();
        const QVariantMap draft{{"front",QStringLiteral("A distinct generated question?")},
            {"back",QStringLiteral("An answer to the new question.")},{"kind","basic"},
            {"deckId",m_deckA},{"tags","generated"},{"pointCount",1}};
        call("editGeneratedCard",{draft});
        check(visible("cardDialog"),"generated_draft_opens_card_editor");
        require("editorSource")->setProperty("text",QStringLiteral("An edited generated question?\n\n---\n\nAn edited answer."));
        call("submitCard");
        check(waitUntil([this,before] {return !m_app.busy()&&m_app.cards().size()==before+1&&!visible("cardDialog");}),
              "generated_card_save_is_durable");
        const QString saved = m_window->property("selectedCardId").toString();
        check(visible("cardPreviewDialog")&&require("cardPreviewDialog")->property("cardId").toString()==saved,
              "generated_save_opens_saved_preview");
        close("cardPreviewDialog");
        check(waitUntil([this,&saved] {
            const QVariant raw=require("libraryPage")->property("visibleCards");
            const QVariantList cards=raw.metaType()==QMetaType::fromType<QJSValue>()
                ? raw.value<QJSValue>().toVariant().toList() : raw.toList();
            return std::any_of(cards.cbegin(),cards.cend(),[&saved](const QVariant &value) {
                return value.toMap().value("id").toString()==saved;
            });
        }),"generated_saved_card_visible_in_library");
        m_window->setProperty("cardSearchText",QString{});
        require("libraryPage")->setProperty("filterKind",QString{});
    }

    void generatedCardRequest()
    {
        QObject *const ai=m_engine.rootContext()->contextProperty("ai").value<QObject *>();
        QObject *const generator=m_engine.rootContext()->contextProperty("cardGenerator").value<QObject *>();
        if (!ai||!generator) throw std::runtime_error("Generation model contexts are unavailable.");
        LoopbackProvider provider;
        const QString originalEndpoint=ai->property("endpoint").toString();
        const QString originalProvider=ai->property("provider").toString();
        ai->setProperty("provider",QStringLiteral("remote"));
        ai->setProperty("endpoint",provider.endpoint());
        QObject *const binding=ai->property("apiKey").value<QObject *>();
        if (!binding||!waitUntil([binding] {return !binding->property("ownKeyId").toString().isEmpty();}))
            throw std::runtime_error("The isolated generation credential binding is unavailable.");
        check(QMetaObject::invokeMethod(ai,"setApiKey",Q_ARG(QString,QStringLiteral("gui-fixture-only")))
              &&ai->property("hasApiKey").toBool(),"generation_uses_isolated_mock_credential");
        const int initial=m_app.cards().size();
        check(m_app.saveCard({},m_deckA,QStringLiteral("cloze"),QStringLiteral("The capital is [cloze1:Paris]."),{}, {},1)
              &&waitUntil([this,initial] {return !m_app.busy()&&m_app.cards().size()==initial+1;}),"generation_cloze_source_saved");
        QString sourceId;
        for (const QVariant &value:m_app.cards()) {
            const QVariantMap card=value.toMap();
            if (card.value("front").toString()==QStringLiteral("The capital is [cloze1:Paris]."))
                sourceId=card.value("id").toString();
        }
        assert(!sourceId.isEmpty());
        provider.proposal(QJsonObject{{"decision","generate"},{"front","[cloze1:Rome] is in [cloze2:Italy]."},
                                     {"back",""},{"pointCount",1}});
        m_app.startReview(m_deckA);
        check(waitUntil([this] {return !m_app.busy()&&m_app.reviewing();}),"generation_review_started");
        const QVariantList queue=m_app.pendingCards();
        const QString variant=m_app.currentCard().value("variantId").toString();
        call("openGenerateSimilar",{sourceId});
        check(waitUntil([this,generator] {return !generator->property("busy").toBool()&&visible("cardDialog")&&!visible("generateCardDialog");}),
              "generation_action_opens_editable_result");
        check(provider.requests==1&&m_app.paused()&&m_app.cards().size()==initial+1&&m_app.pendingCards()==queue,
              "generation_initial_draft_preserves_collection_and_review");
        require("editorSource")->setProperty("text",QStringLiteral("[cloze1:Madrid] is in [cloze2:Spain]."));
        require("refinementInstructions")->setProperty("text",QStringLiteral("Use a coastal European capital."));
        provider.proposal(QJsonObject{{"decision","generate"},{"front","[cloze1:Lisbon] is in [cloze2:Portugal]."},
                                     {"back",""},{"pointCount",1}});
        click("refineGeneratedCard");
        check(waitUntil([this,generator] {return !generator->property("busy").toBool()
                  &&require("editorSource")->property("text").toString().contains(QStringLiteral("Lisbon"));}),
              "generation_refinement_updates_editable_draft");
        check(provider.lastBody.contains("Madrid")&&provider.lastBody.contains("Use a coastal European capital."),
              "generation_refinement_uses_manual_edits_and_instructions");
        check(require("refinementInstructions")->property("text").toString().isEmpty(),"generation_refinement_consumes_guidance");
        const QString edited=QStringLiteral("[cloze1:Lisbon] is a coastal capital in [cloze2:Portugal].");
        require("editorSource")->setProperty("text",edited);
        require("refinementInstructions")->setProperty("text",QStringLiteral("Try a different example."));
        provider.proposal(QJsonObject{{"decision","refuse"},{"reason","No suitable variation in this fixture."}});
        click("refineGeneratedCard");
        check(waitUntil([generator] {return !generator->property("busy").toBool()&&!generator->property("error").toString().isEmpty();})
              &&require("editorSource")->property("text").toString()==edited&&m_app.cards().size()==initial+1,
              "generation_refusal_preserves_edited_draft");
        resize(390,780);
        check(require("cardDialog")->property("width").toDouble()<=m_window->width()
              &&require("cardDialog")->property("height").toDouble()<=m_window->height(),"generation_phone_editor_fits");
        wheel("editorScroll","generation_phone_draft");
        screenshot("generate-refinement-phone");
        provider.proposal(QJsonObject{{"decision","generate"},{"front","[cloze1:Vienna] is in [cloze2:Austria]."},
                                     {"back",""},{"pointCount",1}});
        click("refineGeneratedCard");
        check(waitUntil([this,generator] {return !generator->property("busy").toBool()
                  &&require("editorSource")->property("text").toString().contains(QStringLiteral("Vienna"));}),
              "generation_repeated_refinement_succeeds");
        check(provider.lastBody.contains("coastal capital"),"generation_later_refinement_uses_latest_draft");
        resize(1320,860);
        screenshot("generate-refinement-desktop");
        const QString accepted=QStringLiteral("[cloze1:Vienna] is the capital of [cloze2:Austria].");
        require("editorSource")->setProperty("text",accepted);
        click("saveCard");
        check(waitUntil([this,initial] {return !m_app.busy()&&!visible("cardDialog")&&m_app.cards().size()==initial+2;}),
              "generation_accept_saves_current_edited_cloze");
        const QString saved=m_window->property("selectedCardId").toString();
        bool valid=false;
        for (const QVariant &value:m_app.cards()) {
            const QVariantMap card=value.toMap();
            if (card.value("id").toString()==saved)
                valid=card.value("kind").toString()==QStringLiteral("cloze")
                    &&card.value("front").toString()==accepted&&card.value("variants").toList().size()==2;
        }
        check(valid&&visible("cardPreviewDialog")&&require("cardPreviewDialog")->property("cardId").toString()==saved,
              "generation_accept_opens_persisted_card_preview");
        check(m_app.paused(),"generation_preview_keeps_review_paused");
        wheel("savedCardPreviewScroll","generation_saved_preview");
        screenshot("generated-card-saved-preview");
        click("previewAddAnotherCard");
        check(visible("cardDialog")&&!visible("cardPreviewDialog")&&!m_window->property("editingGeneratedCard").toBool()
              &&call("currentCardDraft").property("deckId").toString()==m_deckA,"generation_preview_add_another_in_same_deck");
        close("cardDialog");
        check(waitUntil([this] {return !m_app.paused();})&&m_app.pendingCards()==queue
              &&m_app.currentCard().value("variantId").toString()==variant,"generation_preview_flow_resumes_same_review");
        check(provider.requests==4&&provider.onlyFixtureCredentials,"generation_only_explicit_mock_requests");
        m_app.stopReview();
        check(waitUntil([this] {return !m_app.busy()&&!m_app.reviewing();}),"generation_review_finished");
        ai->setProperty("endpoint",originalEndpoint);
        ai->setProperty("provider",originalProvider);
    }

    void atomicize()
    {
        QObject *const ai = m_engine.rootContext()->contextProperty("ai").value<QObject *>();
        QObject *const atomic = m_engine.rootContext()->contextProperty("atomic").value<QObject *>();
        if (!ai || !atomic) throw std::runtime_error("Atomicize contexts were not found.");
        LoopbackProvider provider;
        const QString originalEndpoint = ai->property("endpoint").toString();
        const QString originalProvider = ai->property("provider").toString();
        ai->setProperty("provider",QStringLiteral("remote"));
        ai->setProperty("endpoint",provider.endpoint());
        QObject *const binding=ai->property("apiKey").value<QObject *>();
        if (!binding||!waitUntil([binding] {return !binding->property("ownKeyId").toString().isEmpty();}))
            throw std::runtime_error("The isolated provider credential binding is unavailable.");
        check(QMetaObject::invokeMethod(ai,"setApiKey",Q_ARG(QString,QStringLiteral("gui-fixture-only")))
              &&ai->property("hasApiKey").toBool(),"atomicize_uses_isolated_mock_credential");
        const int before = m_app.cards().size();
        m_app.saveCard({},m_deckA,"basic","Atomicize fixture source","Independent concept A.\n\nIndependent concept B.","verification",2);
        if (!check(waitUntil([this,before] { return !m_app.busy() && m_app.cards().size() == before+1; }), "atomicize_fixture_saved"))
            throw std::runtime_error("Could not persist the Atomicize fixture.");
        QString sourceId;
        for (const QVariant &value : m_app.cards()) {
            const QVariantMap card = value.toMap();
            if (card.value("front").toString() == QStringLiteral("Atomicize fixture source")) sourceId = card.value("id").toString();
        }
        assert(!sourceId.isEmpty());
        const auto sourceExists = [this,&sourceId] {
            for (const QVariant &value : m_app.cards()) if (value.toMap().value("id").toString() == sourceId) return true;
            return false;
        };
        call("setDeck",{m_deckA});
        call("pickCard",{sourceId});
        provider.proposal(QJsonObject{{"decision","keep"},{"reason","The related steps need their shared context."},{"cards",QJsonArray{}}});
        call("openAtomicize",{sourceId});
        check(waitUntil([atomic] { return !atomic->property("busy").toBool() && atomic->property("decision").toString() == QStringLiteral("keep"); }),
              "atomicize_keep_proposal_received");
        check(visible("atomicDialog") && !item("atomicApply")->isVisible() && sourceExists(), "atomicize_keep_never_replaces_source");
        screenshot("atomicize-keep");
        close("atomicDialog");
        check(sourceExists() && m_app.cards().size() == before+1, "atomicize_keep_close_preserves_source");
        const QJsonArray splitCards{
            QJsonObject{{"front","What is concept A?"},{"back","Concept A."},{"pointCount",1}},
            QJsonObject{{"front","What is concept B?"},{"back","Concept B."},{"pointCount",1}}
        };
        provider.proposal(QJsonObject{{"decision","split"},{"reason","Each concept has its own recall target."},{"cards",splitCards}});
        call("openAtomicize",{sourceId});
        check(waitUntil([this,atomic] { return !atomic->property("busy").toBool() && atomic->property("decision").toString() == QStringLiteral("split")
                     && require("atomicTabs")->property("count").toInt() == 3; }), "atomicize_split_proposal_received");
        const QString edited = QStringLiteral("An edited focused question?\n\n---\n\n[part:An edited] [part:focused answer.]");
        require("atomicDraftSource")->setProperty("text",edited);
        require("atomicTabs")->setProperty("currentIndex",2);
        require("atomicTabs")->setProperty("currentIndex",1);
        check(require("atomicDraftSource")->property("text").toString() == edited,
              "atomicize_edits_survive_tab_switching");
        resize(390,780);
        check(require("atomicDialog")->property("width").toDouble() <= 390 && require("atomicDialog")->property("height").toDouble() <= 780,
              "atomicize_phone_modal_fits");
        click("atomicPreviewToggle");
        wheel("atomicPreviewScroll","atomicize_phone");
        screenshot("atomicize-phone-preview");
        close("atomicDialog");
        check(sourceExists() && m_app.cards().size() == before+1, "atomicize_cancel_discards_proposal_preserves_source");
        resize(1320,860);
        call("openAtomicize",{sourceId});
        check(waitUntil([atomic] { return !atomic->property("busy").toBool() && atomic->property("decision").toString() == QStringLiteral("split"); }),
              "atomicize_second_split_received");
        require("atomicDraftSource")->setProperty("text",QStringLiteral("\n\n---\n\nAn answer"));
        click("atomicApply");
        check(visible("atomicDialog") && !atomic->property("applying").toBool() && sourceExists()
              && !require("atomicDialog")->property("localError").toString().isEmpty(), "atomicize_invalid_draft_stays_open");
        require("atomicDraftSource")->setProperty("text",edited);
        const int history = m_app.history().size();
        QSignalSpy applied(atomic,SIGNAL(applied()));
        bool protectedDuringApply = false;
        bool observedApply = false;
        Atomicizer *const native = qobject_cast<Atomicizer *>(atomic);
        if (!native) throw std::runtime_error("The Atomicize native context has the wrong type.");
        const QMetaObject::Connection watch = QObject::connect(native,&Atomicizer::changed,m_window,[this,native,&protectedDuringApply,&observedApply] {
            if (!native->applying()) return;
            observedApply = true;
            protectedDuringApply = visible("atomicDialog") && !item("atomicCancel")->isEnabled()
                && require("atomicDialog")->property("closePolicy").toInt() == 0;
        });
        click("atomicApply");
        check(waitUntil([this,&applied,&sourceExists,before] { return !m_app.busy() && !applied.isEmpty() && !sourceExists()
            && m_app.cards().size() == before+2 && !visible("atomicDialog"); }), "atomicize_apply_waits_for_durable_replacement");
        QObject::disconnect(watch);
        check(observedApply && protectedDuringApply, "atomicize_commit_controls_protected");
        check(m_app.history().size() == history && m_app.selectedDeckId() == m_deckA && m_window->property("page").toInt() == 1,
              "atomicize_commit_preserves_history_and_deck_context");
        bool editedSaved = false;
        for (const QVariant &value : m_app.cards()) {
            const QVariantMap card = value.toMap();
            if (card.value("front").toString() == QStringLiteral("An edited focused question?"))
                editedSaved = card.value("back").toString() == QStringLiteral("[part:An edited] [part:focused answer.]") && card.value("pointCount").toInt() == 2
                    && card.value("kind").toString() == QStringLiteral("basic");
        }
        check(editedSaved, "atomicize_saves_edited_markdown_and_points");
        check(provider.requests == 3 && provider.onlyFixtureCredentials, "atomicize_only_loopback_mock_requests");
        ai->setProperty("endpoint",originalEndpoint);
        ai->setProperty("provider",originalProvider);
    }

    QQmlApplicationEngine &m_engine;
    AppController &m_app;
    VoiceController &m_voice;
    const QString m_directory;
    QQuickWindow *m_window = nullptr;
    QJSValue m_root;
    QString m_deckA;
    QString m_deckB;
    QString m_deckChild;
    QString m_longCard;
    QStringList m_warnings;
    QJsonArray m_checks;
    QJsonArray m_screenshots;
    bool m_success = true;
};
}

void runGuiSweep(QQmlApplicationEngine &engine, AppController &app, VoiceController &voice,
                 const QString &artifactDirectory)
{
    if (!QDir().mkpath(artifactDirectory)) {
        qCritical().noquote() << "GUI_SWEEP_DIRECTORY: Cannot create artifact directory" << artifactDirectory;
        QCoreApplication::exit(1);
        return;
    }
    Sweep sweep(engine,app,voice,artifactDirectory);
    qmlWarnings = &sweep.warnings();
    previousHandler = qInstallMessageHandler(captureMessage);
    bool success = false;
    try { success = sweep.run(); }
    catch (const std::exception &error) { sweep.failure(QString::fromUtf8(error.what()));success = sweep.finish(); }
    qInstallMessageHandler(previousHandler);
    previousHandler = nullptr;
    qmlWarnings = nullptr;
    QCoreApplication::exit(success ? 0 : 1);
}
