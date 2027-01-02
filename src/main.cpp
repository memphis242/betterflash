#include "core/DiagnosticLog.h"
#include "core/appcontroller.h"
#include "core/actionhistory.h"
#include "core/cardmodel.h"
#include "integrations/MediaStore.h"
#include "integrations/Atomicizer.h"
#include "integrations/CardChecker.h"
#include "integrations/CardChat.h"
#include "integrations/DeckChecker.h"
#include "integrations/TagAssistant.h"
#include "integrations/WebSearch.h"
#include "integrations/CardGenerator.h"
#include "integrations/ApiKeyRegistry.h"
#include "integrations/ApiKeyTransfer.h"
#include "integrations/RemoteModelCatalog.h"
#include "integrations/ShortcutManager.h"
#include "integrations/Summarizer.h"
#include "integrations/CheckpointSummary.h"
#include "integrations/StudyAssistant.h"
#include "search/SearchController.h"
#include "integrations/SyncController.h"
#include "integrations/SyncTokenTransfer.h"
#include "render/MarkdownView.h"
#include "render/CodeRendering.h"
#include "voice/VoiceController.h"
#include "voice/CardNarration.h"
#include "voice/CustomSttTests.h"
#include "ui/TextFocusDismissal.h"
#include "ui/PitStopDismissKeys.h"
#include "ui/LocalFilePaths.h"
#include "ui/Clipboard.h"

#include <QCommandLineParser>
#include <QDir>
#include <QFontDatabase>
#include <QHash>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QJSEngine>
#include <QQmlError>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleHints>
#include <QTimer>
#include <memory>

#ifdef BETTERFLASH_GUI_SWEEP
#include "verification/GuiSweep.h"
#include "verification/QueueDesignCapture.h"
#include "verification/ReviewControlCapture.h"
#endif

int main(int argc, char **argv) {
    QCoreApplication::setOrganizationName(QStringLiteral("BetterFlash"));
    QCoreApplication::setApplicationName(QStringLiteral("BetterFlash"));
    QCoreApplication::setApplicationVersion(QStringLiteral(BETTERFLASH_VERSION));
    QGuiApplication::setDesktopFileName(QStringLiteral("org.betterflash.BetterFlash"));
#ifdef Q_OS_ANDROID
    qputenv("ANDROID_OPENSSL_SUFFIX", "_3");
#endif
    QGuiApplication application(argc, argv);
#ifdef Q_OS_ANDROID
    QGuiApplication::styleHints()->setMousePressAndHoldInterval(500);
#endif
    TextFocusDismissal textFocusDismissal(&application);
    const QStringList fontResources{
        QStringLiteral(":/fonts/IBMPlexMono-Regular.ttf"),
        QStringLiteral(":/fonts/IBMPlexMono-Bold.ttf"),
        QStringLiteral(":/fonts/IBMPlexMono-Italic.ttf"),
        QStringLiteral(":/fonts/IBMPlexMono-BoldItalic.ttf")
    };
    for (const QString &resource : fontResources) {
        if (QFontDatabase::addApplicationFont(resource) < 0) {
            qCritical().noquote() << QStringLiteral("FONT_LOAD: Cannot load %1. Rebuild or reinstall BetterFlash.").arg(resource);
            return 1;
        }
    }
    application.setFont(QFont(QStringLiteral("IBM Plex Mono")));
    QIcon applicationIcon;
    for (const int iconSize : {16, 24, 32, 48, 64, 128, 256, 512}) {
        applicationIcon.addFile(QStringLiteral(":/icons/%1x%1/betterflash.png").arg(iconSize));
    }
    application.setWindowIcon(applicationIcon);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    qmlRegisterUncreatableType<ApiKeyTransfer>("BetterFlash.Native", 1, 0, "KeyTransfer", "Use the application transfer controller");
    qmlRegisterUncreatableType<SyncTokenTransfer>("BetterFlash.Native", 1, 0, "SyncTokenTransfer", "Use tokenTransfer");
    qmlRegisterType<PitStopDismissKeys>("BetterFlash.Native", 1, 0, "PitStopDismissKeys");
    qmlRegisterType<RemoteModelCatalog>("BetterFlash.Native", 1, 0, "RemoteModelCatalog");
    qmlRegisterSingletonType<LocalFilePaths>("BetterFlash.Native", 1, 0, "LocalFilePaths",
        [](QQmlEngine *, QJSEngine *) -> QObject * { return new LocalFilePaths; });
    qmlRegisterSingletonType<Clipboard>("BetterFlash.Native", 1, 0, "Clipboard",
        [](QQmlEngine *, QJSEngine *) -> QObject * { return new Clipboard; });
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Native Markdown flashcards for focused review."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({QStringLiteral("data-dir"), QStringLiteral("Use an isolated collection and settings directory."), QStringLiteral("directory")});
    parser.addOption({QStringLiteral("demo"), QStringLiteral("Create the optional example deck in an empty collection.")});
    parser.addOption({QStringLiteral("settings"), QStringLiteral("Open the Settings page at startup.")});
    parser.addOption({QStringLiteral("screenshot"), QStringLiteral("Save a window capture after startup."), QStringLiteral("file")});
    parser.addOption({QStringLiteral("queue-designs"), QStringLiteral("Open the isolated review queue design gallery.")});
    parser.addOption({QStringLiteral("control-designs"), QStringLiteral("Open the isolated review control design gallery.")});
    parser.addOption({QStringLiteral("progress-designs"), QStringLiteral("Open three review progress bar studies on one page.")});
    parser.addOption({QStringLiteral("logo-studies"), QStringLiteral("Compare three steaming teacups with the original blueberry logo.")});
    parser.addOption({QStringLiteral("sidebar-designs"), QStringLiteral("Compare review icons, navigation toggles and sidebar layouts.")});
    parser.addOption({QStringLiteral("deck-graph-designs"), QStringLiteral("Compare Canopy and Branch ledger deck layouts. Add --data-dir to preview a working collection.")});
    parser.addOption({QStringLiteral("deck-graph-variant"), QStringLiteral("Open deck hierarchy study 1 or 2."), QStringLiteral("number"), QStringLiteral("2")});
    parser.addOption({QStringLiteral("card-timeline-designs"), QStringLiteral("Preview calendar-scaled card history with illustrative data.")});
    parser.addOption({QStringLiteral("menu-designs"), QStringLiteral("Compare three shared menu designs without changing the collection.")});
    parser.addOption({QStringLiteral("voice-tab-designs"), QStringLiteral("Compare three speech settings tab styles without changing the collection.")});
    parser.addOption({QStringLiteral("transcript-flow-designs"), QStringLiteral("Compare five transcript correction pipeline styles without changing the collection.")});
#ifdef BETTERFLASH_GUI_SWEEP
    parser.addOption({QStringLiteral("gui-sweep"), QStringLiteral("Run the native scripted interface verification."), QStringLiteral("artifact-directory")});
    parser.addOption({QStringLiteral("export-queue-designs"), QStringLiteral("Capture and verify the isolated queue design gallery, then exit."), QStringLiteral("directory")});
    parser.addOption({QStringLiteral("export-control-designs"), QStringLiteral("Capture and verify the isolated review control gallery, then exit."), QStringLiteral("directory")});
#endif
    parser.process(application);
    bool queueDesigns=parser.isSet(QStringLiteral("queue-designs"));
    bool controlDesigns=parser.isSet(QStringLiteral("control-designs"));
    const bool progressDesigns = parser.isSet(QStringLiteral("progress-designs"));
    const bool logoStudies = parser.isSet(QStringLiteral("logo-studies"));
    const bool transcriptFlowDesigns = parser.isSet(QStringLiteral("transcript-flow-designs"));
#ifdef BETTERFLASH_GUI_SWEEP
    queueDesigns=queueDesigns||parser.isSet(QStringLiteral("export-queue-designs"));
    controlDesigns=controlDesigns||parser.isSet(QStringLiteral("export-control-designs"));
#endif
    struct GalleryMode {
        bool enabled{};
        const char *applicationName{};
        const char *moduleName{};
        const char *warningProperty{};
    };
    const struct GalleryMode galleryModes[] = {
        {queueDesigns, "BetterFlash Queue Designs", "QueueDesignGallery", "queueDesignWarnings"},
        {controlDesigns, "BetterFlash Control Designs", "ReviewControlGallery", "controlDesignWarnings"},
        {progressDesigns, "BetterFlash Progress Designs", "ProgressDesignGallery", "progressDesignWarnings"},
        {logoStudies, "BetterFlash Logo Studies", "TeaLogoGallery", "logoStudyWarnings"},
        {parser.isSet(QStringLiteral("sidebar-designs")), "BetterFlash Sidebar Studies", "SidebarDesignGallery", "sidebarStudyWarnings"},
        {parser.isSet(QStringLiteral("deck-graph-designs")), "BetterFlash Deck Graph Studies", "DeckGraphGallery", "deckGraphWarnings"},
        {parser.isSet(QStringLiteral("card-timeline-designs")), "BetterFlash Card Timeline Studies", "CardTimelineGallery", "cardTimelineWarnings"},
        {parser.isSet(QStringLiteral("menu-designs")), "BetterFlash Menu Studies", "MenuDesignGallery", "menuDesignWarnings"},
        {parser.isSet(QStringLiteral("voice-tab-designs")), "BetterFlash Voice Tab Studies", "VoiceTabsGallery", "voiceTabWarnings"},
        {transcriptFlowDesigns, "BetterFlash Transcript Flow Studies", "TranscriptFlowGallery", "transcriptFlowWarnings"}
    };
    const struct GalleryMode *selectedGallery = nullptr;
    for (const struct GalleryMode &mode : galleryModes) {
        if (!mode.enabled) continue;
        if (selectedGallery) {
            qCritical().noquote() << QStringLiteral("DESIGN_MODE: Choose one design gallery at a time.");
            return 1;
        }
        selectedGallery = &mode;
    }
    if (selectedGallery)
        QCoreApplication::setApplicationName(QString::fromLatin1(selectedGallery->applicationName));
    QString dataDirectory = parser.isSet(QStringLiteral("data-dir")) ? QDir(parser.value(QStringLiteral("data-dir"))).absolutePath()
        : QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (!QDir().mkpath(dataDirectory)) {
        qCritical().noquote() << QStringLiteral("STORAGE_DIRECTORY: Cannot create %1. Choose a writable --data-dir.").arg(dataDirectory);
        return 1;
    }
    if (parser.isSet(QStringLiteral("data-dir")))
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dataDirectory + QStringLiteral("/settings"));

    DiagnosticLog diagnostics(dataDirectory);

    if (selectedGallery) {
        const bool deckGraphs = parser.isSet(QStringLiteral("deck-graph-designs"));
        bool validVariant = false;
        const int deckVariant = parser.value(QStringLiteral("deck-graph-variant")).toInt(&validVariant);
        if (deckGraphs && (!validVariant || deckVariant < 1 || deckVariant > 2)) {
            qCritical().noquote() << QStringLiteral("DESIGN_VARIANT: Choose --deck-graph-variant 1 or 2.");
            return 1;
        }
        std::unique_ptr<AppController> deckStudyApp;
        if (deckGraphs && parser.isSet(QStringLiteral("data-dir")))
            deckStudyApp = std::make_unique<AppController>(dataDirectory);
        QQmlApplicationEngine galleryEngine;
        galleryEngine.rootContext()->setContextProperty(QStringLiteral("codeRendering"), CodeRendering::instance());
        if (deckGraphs) {
            galleryEngine.rootContext()->setContextProperty(QStringLiteral("deckStudyApp"), deckStudyApp.get());
            galleryEngine.rootContext()->setContextProperty(QStringLiteral("deckStudyStartVariant"), deckVariant - 1);
        }
        const char *const warningProperty = selectedGallery->warningProperty;
        galleryEngine.setProperty(warningProperty,QStringList());
        QObject::connect(&galleryEngine,&QQmlApplicationEngine::warnings,&galleryEngine,
            [&galleryEngine,warningProperty](const QList<QQmlError> &errors) {
                QStringList warnings=galleryEngine.property(warningProperty).toStringList();
                for (const QQmlError &error:errors) {
                    warnings.append(error.toString());
                    qWarning().noquote() << QStringLiteral("DESIGN_QML: %1").arg(error.toString());
                }
                galleryEngine.setProperty(warningProperty,warnings);
            });
        QObject::connect(&galleryEngine,&QQmlApplicationEngine::objectCreationFailed,&application,
            [] {QCoreApplication::exit(1);},Qt::QueuedConnection);
        const QString galleryModule = QString::fromLatin1(selectedGallery->moduleName);
        galleryEngine.loadFromModule(QStringLiteral("BetterFlash"), galleryModule);
        if (galleryEngine.rootObjects().isEmpty()) {
            qCritical().noquote() << QStringLiteral("DESIGN_LOAD: Could not open the design window. Rebuild BetterFlash and inspect the DESIGN_QML details.");
            return 1;
        }
        if (parser.isSet(QStringLiteral("screenshot"))) {
            const QString output=parser.value(QStringLiteral("screenshot"));
            QTimer::singleShot(1000,&application,[&galleryEngine,output] {
                auto *const window=qobject_cast<QQuickWindow *>(galleryEngine.rootObjects().first());
                if (!window||!window->grabWindow().save(output))
                    qWarning().noquote()<<QStringLiteral("CAPTURE_WRITE: Could not save %1.").arg(output);
            });
        }
#ifdef BETTERFLASH_GUI_SWEEP
        if (parser.isSet(QStringLiteral("export-queue-designs"))) {
            const QString directory=QDir(parser.value(QStringLiteral("export-queue-designs"))).absolutePath();
            QTimer::singleShot(250,&application,[&galleryEngine,directory] {runQueueDesignCapture(galleryEngine,directory);});
        }
        if (parser.isSet(QStringLiteral("export-control-designs"))) {
            const QString directory=QDir(parser.value(QStringLiteral("export-control-designs"))).absolutePath();
            QTimer::singleShot(250,&application,[&galleryEngine,directory] {runReviewControlCapture(galleryEngine,directory);});
        }
#endif
        return application.exec();
    }

    AppController app(dataDirectory);
    QObject::connect(&app, &AppController::lastErrorChanged, &diagnostics, [&app, &diagnostics] {
        if (!app.lastError().isEmpty()) {
            const QString path = diagnostics.record(QStringLiteral("warning"), QStringLiteral("application.error"), QJsonObject::fromVariantMap(app.lastError()));
            (void)path; // Logging failures are exposed through the diagnostic settings and notice.
        }
    });
    MediaStore media(dataDirectory);
    ShortcutManager shortcuts;
    ApiKeyRegistry apiKeys;
    ApiKeyTransfer keyTransfer(&apiKeys);
    Summarizer ai(&app, nullptr, &apiKeys, dataDirectory);
    SearchController librarySearch(&app, &ai, dataDirectory, nullptr, &apiKeys);
    Atomicizer atomic(&app, &ai);
    CardGenerator cardGenerator(&app, &ai);
    WebSearch webSearch(&app, &apiKeys);
    WebSearch chatWebSearch(&app, &apiKeys);
    QObject::connect(&webSearch, &WebSearch::changed, &chatWebSearch,
                     [&webSearch, &chatWebSearch] { chatWebSearch.setEnabled(webSearch.enabled()); });
    CardChat cardChat(&app, &ai, &chatWebSearch, dataDirectory);
    CardChecker cardChecker(&app, &ai, &webSearch);
    DeckChecker deckChecker(&app, &ai, &webSearch, &cardChecker);
    TagAssistant tagAssistant(&app, &ai);
    CheckpointSummary checkpointSummary(&ai);
    StudyAssistant studyAssistant(&ai, &app);
    SyncController sync(&app, media.rootPath());
    SyncTokenTransfer tokenTransfer(&sync);
    VoiceController voice(nullptr, &apiKeys);
    QObject::connect(&voice, &VoiceController::errorOccurred, &diagnostics, [&diagnostics](const QString &code, const QString &message) {
        const QString path = diagnostics.record(QStringLiteral("warning"), QStringLiteral("voice.error"),
            QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}});
        (void)path; // Logging failures are exposed independently of the voice error.
    });
    CardNarration narration(&app, &voice, dataDirectory, &application);
    voice.attachLanguageModel(&ai);
    voice.attachCollection(&app);
    QObject::connect(&app, &AppController::decksSnapshotChanged, &voice, &VoiceController::refreshContentPolicy);
    QObject::connect(&app, &AppController::cardsSnapshotChanged, &voice, &VoiceController::refreshContentPolicy);
    // Registered before the handlers that speak or listen for the new card.
    const auto currentCardScope = [&app] {
        const QVariantMap card = app.currentCard();
        return app.reviewing() && !card.isEmpty()
            ? ContentScope::of({card.value(QStringLiteral("cardId"), card.value(QStringLiteral("id"))).toString()},
                               {card.value(QStringLiteral("deckId")).toString()})
            : ContentScope::withoutCollection();
    };
    const auto refreshCaptureScope = [&voice, currentCardScope] { voice.setCaptureScope(currentCardScope()); };
    QObject::connect(&app, &AppController::currentCardChanged, &voice, refreshCaptureScope);
    QObject::connect(&app, &AppController::reviewingChanged, &voice, refreshCaptureScope);
    ActionHistory actionHistory(&app);
    actionHistory.watchProperties(&app, QStringLiteral("Change review order"), {"reviewOrder"});
    actionHistory.watchProperties(&ai, QStringLiteral("Change language model settings"),
        {"provider", "localProfile", "acceleration", "endpoint", "model"});
    actionHistory.watchProperties(&voice, QStringLiteral("Change Voice Control settings"),
        {"sttProvider", "sttProfile", "sttModel", "sttAcceleration", "modelPath",
         "recognitionVocabulary", "ttsProvider", "ttsProfile", "reviewMode", "enabled"});
    actionHistory.watchProperties(voice.remoteTts(), QStringLiteral("Change speech output settings"),
        {"endpoint", "model", "voice"});
    actionHistory.watchProperties(voice.transcriptCorrector(), QStringLiteral("Change transcript correction"),
        {"enabled", "vocabulary"});
    actionHistory.watchProperties(&sync, QStringLiteral("Change sync settings"), {"endpoint"});
    QObject::connect(&sync, &SyncController::connectionReset, &app, &AppController::historyInvalidated);
    actionHistory.watchProperties(&librarySearch, QStringLiteral("Change search settings"),
        {"semanticEnabled", "provider", "localProfile"});
    actionHistory.watchState(&librarySearch, QStringLiteral("Change embedding connection"),
        [&librarySearch]() -> QVariant { return QVariantMap{{"endpoint", librarySearch.remoteEndpoint()}, {"model", librarySearch.remoteModel()}}; },
        [&librarySearch](const QVariant &value) {
            const QVariantMap state = value.toMap();
            return librarySearch.setRemoteConnection(state.value("endpoint").toString(), state.value("model").toString());
        });
    QObject::connect(&librarySearch, &SearchController::changed, &actionHistory, &ActionHistory::observe);
    auto *const rendering = CodeRendering::instance();
    actionHistory.watchProperties(rendering, QStringLiteral("Change code rendering settings"),
        {"darkTheme", "lightTheme", "languageServerEnabled"});
    actionHistory.watchState(rendering, QStringLiteral("Change language server path"),
        [rendering]() -> QVariant { return rendering->clangdPath(); },
        [rendering](const QVariant &value) { return rendering->restoreClangdPath(value.toString()); });
    QObject::connect(rendering, &CodeRendering::changed, &actionHistory, &ActionHistory::observe);
    actionHistory.watchState(&shortcuts, QStringLiteral("Change key bindings"),
        [&shortcuts]() -> QVariant { return shortcuts.bindings(); },
        [&shortcuts](const QVariant &value) { return shortcuts.restoreBindings(value.toMap()); });
    QObject::connect(&shortcuts, &ShortcutManager::changed, &actionHistory, &ActionHistory::observe);
    auto *const customTests = qobject_cast<CustomSttTests *>(voice.customSttTests());
    Q_ASSERT(customTests);
    actionHistory.watchState(customTests, QStringLiteral("Change custom speech recording"),
        [customTests]() -> QVariant { return customTests->userConfiguration(); },
        [customTests](const QVariant &value) { return customTests->restoreUserConfiguration(value); });
    QObject::connect(customTests, &CustomSttTests::entriesChanged, &actionHistory, &ActionHistory::observe);
#ifdef Q_OS_ANDROID
    QObject::connect(&application, &QGuiApplication::applicationStateChanged, &voice,
        [&voice](Qt::ApplicationState state) {
            if (state != Qt::ApplicationActive) voice.setEnabled(false);
        });
#endif
    qmlRegisterType<MarkdownView>("BetterFlash.Native", 1, 0, "MarkdownView");
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("textFocusDismissal"), &textFocusDismissal);
    engine.rootContext()->setContextProperty(QStringLiteral("app"), &app);
    engine.rootContext()->setContextProperty(QStringLiteral("actionHistory"), &actionHistory);
    engine.rootContext()->setContextProperty(QStringLiteral("keyTransfer"), &keyTransfer);
    engine.rootContext()->setContextProperty(QStringLiteral("voice"), &voice);
    engine.rootContext()->setContextProperty(QStringLiteral("narration"), &narration);
    engine.rootContext()->setContextProperty(QStringLiteral("ai"), &ai);
    engine.rootContext()->setContextProperty(QStringLiteral("librarySearch"), &librarySearch);
    engine.rootContext()->setContextProperty(QStringLiteral("diagnostics"), &diagnostics);
    engine.rootContext()->setContextProperty(QStringLiteral("codeRendering"), CodeRendering::instance());
    engine.rootContext()->setContextProperty(QStringLiteral("atomic"), &atomic);
    engine.rootContext()->setContextProperty(QStringLiteral("cardGenerator"), &cardGenerator);
    engine.rootContext()->setContextProperty(QStringLiteral("webSearch"), &webSearch);
    engine.rootContext()->setContextProperty(QStringLiteral("tagAssistant"), &tagAssistant);
    engine.rootContext()->setContextProperty(QStringLiteral("cardChecker"), &cardChecker);
    engine.rootContext()->setContextProperty(QStringLiteral("cardChat"), &cardChat);
    engine.rootContext()->setContextProperty(QStringLiteral("deckChecker"), &deckChecker);
    engine.rootContext()->setContextProperty(QStringLiteral("checkpointSummary"), &checkpointSummary);
    engine.rootContext()->setContextProperty(QStringLiteral("studyAssistant"), &studyAssistant);
    engine.rootContext()->setContextProperty(QStringLiteral("sync"), &sync);
    engine.rootContext()->setContextProperty(QStringLiteral("tokenTransfer"), &tokenTransfer);
    engine.rootContext()->setContextProperty(QStringLiteral("media"), &media);
    engine.rootContext()->setContextProperty(QStringLiteral("shortcuts"), &shortcuts);
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &application,
        [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);

    const auto speakSide = [&](const QString &side, const QString &markdown) {
        if (narration.sessionActive() || app.startupReviewActive()) return;
        narration.stopPlayback();
        voice.stopSpeaking();
        const QVariantMap card = app.currentCard();
        const QString cardId = card.value(QStringLiteral("cardId"), card.value(QStringLiteral("id"))).toString();
        const QString variantKey = card.value(QStringLiteral("variantKey"), QStringLiteral("forward")).toString();
        const QVariantMap recorded = card.value(QStringLiteral("narrations")).toMap();
        const QString mediaName = recorded.value(variantKey + QLatin1Char('/') + side).toString();
        if (!mediaName.isEmpty()) {
            if (!narration.playSaved(cardId, variantKey, side))
                voice.reportNarrationError(QStringLiteral("The saved narration could not be opened. Open this card's narration editor and record this side again."));
            return;
        }
        voice.speak(MarkdownView::spokenText(markdown), ContentScope::of({cardId}));
    };
    const auto speakQuestion = [&] {
        if (voice.enabled() && app.reviewing() && !app.paused() && !app.startupReviewActive()) {
            const bool answerVisible = app.answerRevealed();
            speakSide(answerVisible ? QStringLiteral("back") : QStringLiteral("front"),
                app.currentCard().value(answerVisible ? QStringLiteral("answer") : QStringLiteral("question")).toString());
        }
    };
    bool startupWasArmed = false;
    QString startupVoiceMode{};
    QObject::connect(&app, &AppController::startupReviewActiveChanged, &application, [&] {
        if (app.startupReviewActive()) {
            startupWasArmed = voice.microphoneArmed();
            startupVoiceMode = voice.reviewMode();
            voice.stopListening();
            narration.stopPlayback();
            voice.stopSpeaking();
        } else {
            const bool resumeCapture = startupWasArmed && voice.enabled()
                && startupVoiceMode == voice.reviewMode();
            startupWasArmed = false;
            startupVoiceMode.clear();
            if (resumeCapture) {
                if (voice.reviewMode() == QStringLiteral("trigger")) voice.triggerMicrophone();
                else voice.startListening();
            }
        }
    });
    bool voiceSummaryPending = false;
    QObject::connect(&ai, &Summarizer::changed, &application, [&] {
        if (!voiceSummaryPending || ai.busy()) return;
        voiceSummaryPending = false;
        if (voice.enabled() && !app.startupReviewActive()) voice.speak(ai.summary().isEmpty() ? ai.error() : MarkdownView::spokenText(ai.summary()),
            ai.summary().isEmpty() ? ContentScope::withoutCollection() : ai.summaryScope());
    });
    QObject::connect(&voice, &VoiceController::readyChanged, &application, [&] {
        if (voice.ready() && !app.startupReviewActive()) {
            if (app.reviewing()) speakQuestion();
            else voice.startListening();
        }
    });
    QVariantMap narratedCard;
    QObject::connect(&app, &AppController::currentCardChanged, &application, [&] {
        const QVariantMap card = app.currentCard();
        const bool contentChanged = card.value(QStringLiteral("variantId")) != narratedCard.value(QStringLiteral("variantId"))
            || card.value(QStringLiteral("question")) != narratedCard.value(QStringLiteral("question"))
            || card.value(QStringLiteral("answer")) != narratedCard.value(QStringLiteral("answer"));
        const bool ratingChanged = card.value(QStringLiteral("sessionGrade")) != narratedCard.value(QStringLiteral("sessionGrade"))
            || card.value(QStringLiteral("sessionRecall")) != narratedCard.value(QStringLiteral("sessionRecall"));
        narratedCard = card;
        if (app.startupReviewActive()) return;
        if (contentChanged) {
            narration.stopPlayback();
            voice.stopSpeaking();
            voice.cancelPendingRecognition();
            QTimer::singleShot(0, &application, speakQuestion);
        } else if (ratingChanged && voice.enabled() && card.value(QStringLiteral("sessionGrade"), -1).toInt() >= 0) {
            voice.speak(betterflash::model::gradeLabel(card.value(QStringLiteral("sessionGrade")).toInt())
                + (app.queueCount() == 0
                    ? QStringLiteral(" selected. All cards are reviewed. Say end review to finish, or previous card to revisit a result.")
                    : QStringLiteral(" selected. Say next card to continue.")), ContentScope::withoutCollection());
        }
    });
    QObject::connect(&app, &AppController::pendingGradeCorrectionChanged, &application, [&] {
        if (voice.enabled() && !app.startupReviewActive() && !app.pendingGradeCorrection().isEmpty())
            voice.speak(QStringLiteral("Change the earlier rating? Say confirm rating to change it, or keep rating to cancel. The original review time will be kept."), ContentScope::withoutCollection());
    });
    QObject::connect(&app, &AppController::answerRevealedChanged, &application, [&] {
        if (voice.enabled() && !app.startupReviewActive() && app.answerRevealed() && !app.reviewingCompletedCard()) {
            speakSide(QStringLiteral("back"), app.currentCard().value(QStringLiteral("answer")).toString());
        }
    });
    QObject::connect(&app, &AppController::pausedChanged, &application, [&] {
        if (app.startupReviewActive()) return;
        if (app.paused()) {
            narration.stopPlayback();
            voice.stopSpeaking();
        } else {
            QTimer::singleShot(0, &application, speakQuestion);
        }
    });
    QObject::connect(&app, &AppController::reviewingChanged, &application, [&] {
        if (!app.reviewing()) {
            narration.stopPlayback();
            voice.cancelPendingRecognition();
            voice.stopSpeaking();
        }
        if (voice.enabled() && !app.startupReviewActive() && !app.reviewing() && app.sessionTotal() > 0)
            voice.speak(QStringLiteral("Review ended. %1 of %2 items reviewed. Say start review to begin again.")
                .arg(app.reviewedCount()).arg(app.sessionTotal()), ContentScope::withoutCollection());
    });
    QObject::connect(&app, &AppController::lastErrorChanged, &application, [&] {
        if (voice.enabled() && !app.startupReviewActive() && !app.lastError().isEmpty()
            && !app.lastError().value(QStringLiteral("code")).toString().startsWith(QStringLiteral("STARTUP_REVIEW_")))
            // An error message can quote saved content of unknown origin.
            voice.speak(voice.maySpeak(ContentScope::unattributed()) ? app.lastError().value(QStringLiteral("message")).toString()
                            : QStringLiteral("An error occurred. The message is on the screen."),
                        voice.maySpeak(ContentScope::unattributed()) ? ContentScope::unattributed() : ContentScope::withoutCollection());
    });
    QObject::connect(&voice, &VoiceController::answerRecognized, &application, [&](const QString &answer) {
        if (app.startupReviewActive() || !app.reviewing() || app.paused() || !app.pendingGradeCorrection().isEmpty()) return;
        app.setSpokenAnswer(answer);
        if (!app.answerRevealed()) app.revealAnswer();
    });
    enum class VoiceCommand : quint8 {
        Unknown, StartReview, ShowAnswer, Repeat, GradeMissed, GradePartial, GradeHard,
        GradeGood, GradeEasy, Defer, Postpone, Pause, Resume, Summarize, Stop,
        Next, Previous, ConfirmRating, CancelRating
    };
    const QHash<QString, VoiceCommand> commandKinds{
        {QStringLiteral("start_review"), VoiceCommand::StartReview},
        {QStringLiteral("show_answer"), VoiceCommand::ShowAnswer},
        {QStringLiteral("repeat"), VoiceCommand::Repeat},
        {QStringLiteral("missed"), VoiceCommand::GradeMissed},
        {QStringLiteral("again"), VoiceCommand::GradeMissed},
        {QStringLiteral("partial"), VoiceCommand::GradePartial},
        {QStringLiteral("hard"), VoiceCommand::GradeHard},
        {QStringLiteral("good"), VoiceCommand::GradeGood},
        {QStringLiteral("easy"), VoiceCommand::GradeEasy},
        {QStringLiteral("defer"), VoiceCommand::Defer},
        {QStringLiteral("postpone"), VoiceCommand::Postpone},
        {QStringLiteral("pause"), VoiceCommand::Pause},
        {QStringLiteral("resume"), VoiceCommand::Resume},
        {QStringLiteral("summarize"), VoiceCommand::Summarize},
        {QStringLiteral("stop"), VoiceCommand::Stop},
        {QStringLiteral("next"), VoiceCommand::Next},
        {QStringLiteral("previous"), VoiceCommand::Previous},
        {QStringLiteral("confirm_rating"), VoiceCommand::ConfirmRating},
        {QStringLiteral("cancel_rating"), VoiceCommand::CancelRating}
    };
    QObject::connect(&voice, &VoiceController::commandRecognized, &application,
        [&](const QString &command, const QVariant &argument) {
            if (app.startupReviewActive()) return;
            if (!app.pendingGradeCorrection().isEmpty()
                && command != QStringLiteral("confirm_rating") && command != QStringLiteral("cancel_rating")
                && command != QStringLiteral("stop")) {
                voice.speak(QStringLiteral("Say confirm rating to change the rating, or keep rating to cancel."), ContentScope::withoutCollection());
                return;
            }
            switch (commandKinds.value(command, VoiceCommand::Unknown)) {
            case VoiceCommand::StartReview: {
                QString deckId = app.selectedDeckId();
                const QString name = argument.toString().trimmed();
                if (!name.isEmpty()) {
                    deckId.clear();
                    for (const QVariant &entry : app.decks()) {
                        const QVariantMap deck = entry.toMap();
                        if (deck.value(QStringLiteral("name")).toString().compare(name, Qt::CaseInsensitive) == 0)
                            deckId = deck.value(QStringLiteral("id")).toString();
                    }
                    if (deckId.isEmpty()) { voice.speak(QStringLiteral("That deck was not found. Say start review to review the selected deck."), ContentScope::withoutCollection()); return; }
                }
                app.startReview(deckId);
                break;
            }
            case VoiceCommand::ShowAnswer: app.revealAnswer(); break;
            case VoiceCommand::Repeat: {
                if (app.answerRevealed()) speakSide(QStringLiteral("back"), app.currentCard().value(QStringLiteral("answer")).toString());
                else speakQuestion();
                break;
            }
            case VoiceCommand::GradeMissed: app.grade(0); break;
            case VoiceCommand::GradePartial: app.grade(1, argument.isValid() ? argument.toDouble() : 0.5); break;
            case VoiceCommand::GradeHard: app.grade(2); break;
            case VoiceCommand::GradeGood: app.grade(3); break;
            case VoiceCommand::GradeEasy: app.grade(4); break;
            case VoiceCommand::Next: app.navigateReview(1); break;
            case VoiceCommand::Previous: app.navigateReview(-1); break;
            case VoiceCommand::ConfirmRating: app.confirmGradeCorrection(); break;
            case VoiceCommand::CancelRating: app.cancelGradeCorrection(); break;
            case VoiceCommand::Defer: app.deferCard(); break;
            case VoiceCommand::Postpone: app.postponeDays(argument.toInt()); break;
            case VoiceCommand::Pause:
                app.pauseReview(); voice.speak(QStringLiteral("Review paused. Say resume to continue."), ContentScope::withoutCollection()); break;
            case VoiceCommand::Resume: app.resumeReview(); break;
            case VoiceCommand::Summarize:
                if (ai.busy()) { voice.speak(QStringLiteral("A summary is being generated."), ContentScope::withoutCollection()); return; }
                voiceSummaryPending = true;
                ai.summarizeRemaining();
                break;
            case VoiceCommand::Stop: {
                const bool active = app.reviewing();
                app.stopReview();
                if (!active) voice.speak(QStringLiteral("No review is active. Say start review to begin."), ContentScope::withoutCollection());
                break;
            }
            case VoiceCommand::Unknown: break;
            }
        });

    if (parser.isSet(QStringLiteral("demo"))) {
        auto *const initialization = new QTimer(&application);
        initialization->setInterval(50);
        QObject::connect(initialization, &QTimer::timeout, &application, [&app, initialization] {
            if (app.busy()) return;
            initialization->stop();
            if (app.decks().isEmpty()) app.loadExampleDeck();
        });
        initialization->start();
    }
    engine.loadFromModule(QStringLiteral("BetterFlash"), QStringLiteral("Main"));
    if (parser.isSet(QStringLiteral("settings")) && !engine.rootObjects().isEmpty())
        engine.rootObjects().first()->setProperty("page", 3);
    if (parser.isSet(QStringLiteral("screenshot"))) {
        const QString output = parser.value(QStringLiteral("screenshot"));
        QTimer::singleShot(2500, &application, [&engine, output] {
            if (engine.rootObjects().isEmpty()) return;
            if (auto *const window = qobject_cast<QQuickWindow *>(engine.rootObjects().first())) {
                if (!window->grabWindow().save(output))
                    qWarning().noquote() << QStringLiteral("CAPTURE_WRITE: Could not save %1.").arg(output);
            }
        });
    }
#ifdef BETTERFLASH_GUI_SWEEP
    if (parser.isSet(QStringLiteral("gui-sweep"))) {
        if (!parser.isSet(QStringLiteral("data-dir"))) {
            qCritical().noquote() << QStringLiteral("SWEEP_STORAGE: Supply an isolated --data-dir for interface verification.");
            return 1;
        }
        const QString directory = parser.value(QStringLiteral("gui-sweep"));
        QTimer::singleShot(1000, &application, [&engine, &app, &voice, directory] {
            runGuiSweep(engine, app, voice, directory);
        });
    }
#endif
    return application.exec();
}
