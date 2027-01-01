import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import QtCore
import QtQml
import "CardDifficulty.js" as CardDifficulty
import BetterFlash.Native 1.0 as Native

ApplicationWindow {
    id: window
    Component.onCompleted: {
        Qt.callLater(window.reportLoggingError)
        actionHistory.watchProperties(Theme.preferences, "Change appearance", ["reducedMotion", "savedDark", "hasThemeChoice", "showUndoRedo"])
        actionHistory.watchProperties(reviewPreferences, "Change review settings", ["pitStopEnabled"])
        Qt.callLater(window.requestStartupReviewWhenReady)
    }
    property alias reviewPitStopEnabled: reviewPreferences.pitStopEnabled
    readonly property bool pitStopToolOpen: generateCardDialog.visible || studyGuidanceDialog.visible
        || cardDialog.visible || cardPreviewDialog.visible
        || imageDialog.visible || errorDialog.visible || review.correctionDialogVisible
    property bool startupReviewRequested: false
    onReviewPitStopEnabledChanged: {
        if (!reviewPitStopEnabled && !app.startupReviewActive)
            window.abandonStartupReviewOffer()
    }
    property bool startupReviewOffered: false

    function requestStartupReviewWhenReady() {
        if (startupReviewRequested || !app.collectionLoaded || app.busy)
            return
        startupReviewRequested = true
        if (reviewPitStopEnabled && !app.reviewing && !modalOpen && !typing)
            app.requestStartupReview()
    }
    function abandonStartupReviewOffer() {
        if (!startupReviewRequested || startupReviewOffered || app.startupReviewActive)
            return
        startupReviewOffered = true
        app.dismissStartupReview()
    }
    function maybeOfferStartupReview() {
        if (startupReviewOffered || !startupReviewRequested || !app.collectionLoaded
            || !app.startupReviewCard.variantId || app.busy)
            return
        startupReviewOffered = true
        if (!reviewPitStopEnabled || modalOpen || app.reviewing || typing) {
            app.dismissStartupReview()
            return
        }
        startupReviewDialog.open()
    }
    objectName: "mainWindow"
    visible: true
    width: 1320
    height: 860
    minimumWidth: 360
    minimumHeight: 520
    title: "BetterFlash"
    color: Theme.canvas
    font.family: Theme.uiFont
    font.pixelSize: 14
    palette.window: Theme.canvas
    palette.windowText: Theme.ink
    palette.base: Theme.canvas
    palette.alternateBase: Theme.surface
    palette.text: Theme.ink
    palette.button: Theme.surfaceRaised
    palette.buttonText: Theme.ink
    palette.highlight: Theme.accentSoft
    palette.highlightedText: Theme.ink
    palette.placeholderText: Theme.inkMuted
    palette.mid: Theme.rule
    palette.dark: Theme.rule
    palette.light: Theme.surfaceRaised
    palette.toolTipBase: Theme.surfaceRaised
    palette.toolTipText: Theme.ink

    readonly property bool compactLayout: width <= 600
    readonly property bool androidPlatform: Qt.platform.os === "android"
    readonly property int gutter: compactLayout ? 12 : 24
    readonly property int collapsedNavigationWidth: 96
    readonly property var voiceController: voice
    readonly property var cardNarrationController: narration
    property int page: preferences.page
    property bool navCollapsed: preferences.navCollapsed
    property string deckBrowserParentId: preferences.deckBrowserParentId
    property bool deckTreeExpanded: preferences.deckTreeExpanded
    readonly property bool effectiveNavCollapsed: navCollapsed || width < 700
    property bool detailOpen: preferences.detailOpen
    property string selectedCardId: preferences.selectedCardId
    property real libraryScrollY: preferences.libraryY
    property string cardSearchText: ""
    property string editingDeckId: ""
    property string editingDeckParentId: ""
    property string editingCardId: ""
    property string editorDestinationDeckId: ""
    property var generatedCardDraft: null
    // The unsaved draft derives from local only content, so the new card keeps the mark.
    property bool editorDraftLocalOnly: false
    property bool editingGeneratedCard: false
    property bool refinementPending: false
    property string generatedErrorOperation: "refinement"
    property string generationDifficulty: "similar"
    readonly property var generationDifficultyChoices: [
        {label: cardGenerator.deckGeneration ? "Similar to draft" : "Similar to source", key: "similar"},
        {label: cardGenerator.deckGeneration ? "Easier than draft" : "Easier than source", key: "easier"},
        {label: cardGenerator.deckGeneration ? "Harder than draft" : "Harder than source", key: "harder"}
    ]
    readonly property bool repairingStoredCard: !!editingCardId && !!((editingCard().loadError || {}).code)
    readonly property int unreadableCardCount: app.cards.filter(card => !!(card.loadError && card.loadError.code)).length
    readonly property bool editorModelBusy: editingGeneratedCard && cardGenerator.busy
    readonly property bool generationContextOpen: cardDialog.visible || detailDialog.visible || cardPreviewDialog.visible || editorReturnToPreview
    property bool cardInverted: false
    property bool initializingDeckParent: false
    property string localCardError: ""
    property string editorExitHint: ""
    property var retainedCheckReports: ({})
    property var retainedDeckCheckRows: []
    property string retainedDeckCheckMode: ""
    readonly property var editorCheckReports: {
        if (!cardDialog.visible) return ({})
        const reports = {}
        if (editingCardId) {
            for (const row of retainedDeckCheckRows) {
                if (row.cardId !== editingCardId || !row.report?.verdict) continue
                const snapshot = row.snapshot || {}
                reports[retainedDeckCheckMode] = {front: snapshot.front || "", back: snapshot.back || "", kind: snapshot.kind || "basic", report: row.report}
            }
        }
        const retained = retainedCheckReports[editorCheckKey] || {}
        for (const mode of Object.keys(retained)) {
            if (retained[mode]) reports[mode] = retained[mode]
            else delete reports[mode]
        }
        return reports
    }
    property string checkRetentionNotice: ""
    readonly property string editorCheckKey: editingCardId ? "card:" + editingCardId : "draft:" + editorSession
    function retainCheckReport(key, mode, front, back, kind, report) {
        if (!key || !report || !report.verdict) return
        if (key.startsWith("card:") && mode === retainedDeckCheckMode) {
            const cardId = key.slice(5)
            retainedDeckCheckRows = retainedDeckCheckRows.flatMap(row => {
                if (row.cardId !== cardId) return [row]
                if (report.verdict === "no_issues") return []
                return [Object.assign({}, row, {report: report, snapshot: Object.assign({}, row.snapshot || {}, {front: front, back: back, kind: kind})})]
            })
        }
        const entries = Object.assign({}, retainedCheckReports)
        const reports = Object.assign({}, entries[key] || {})
        reports[mode] = {front: front, back: back, kind: kind, report: report}
        delete entries[key]
        entries[key] = reports
        const keys = Object.keys(entries)
        while (keys.length > 48) {
            delete entries[keys.shift()]
            checkRetentionNotice = "Earlier session-only check reports were released at the 48-card limit. Results from the current deck check remain available; rerun older checks when needed."
        }
        retainedCheckReports = entries
    }
    function dismissEditorCheck(mode) {
        if (editingCardId && mode === retainedDeckCheckMode)
            retainedDeckCheckRows = retainedDeckCheckRows.filter(row => row.cardId !== editingCardId)
        const entries = Object.assign({}, retainedCheckReports)
        const reports = Object.assign({}, entries[editorCheckKey] || {})
        reports[mode] = null
        entries[editorCheckKey] = reports
        retainedCheckReports = entries
    }
    property string localDeckError: ""
    property string pendingDeckName: ""
    property var knownDeckIds: []
    property int imageCursor: 0
    property int editorSession: 0
    property bool editorSavePending: false
    property string editorSaveCardId: ""
    property int editorSaveSession: -1
    property var editorSaveFields: ({})
    property string editorSaveDestination: ""
    property bool editorReturnToPreview: false
    property var editorDetailDrafts: ({})
    property string editorSaveRequestId: ""
    property int editorSaveSerial: 0
    readonly property bool editorDraftDirty: editingCardId.length > 0 && cardDialog.visible
                                           && !cardFieldsMatch(editingCard(), currentCardDraft())
    readonly property bool editorEscapeDirty: {
        if (!editingCardId || !cardDialog.visible) return false
        const saved = editingCard()
        const draft = currentCardDraft()
        const savedSource = (saved.front || "") + (saved.back ? "\n\n---\n\n" + saved.back : "")
        return editorSource.text !== savedSource || draft.deckId !== saved.deckId || draft.kind !== saved.kind
            || !CardDifficulty.matches(draft.tags, saved.tags) || Number(draft.points) !== Number(saved.pointCount || 1)
    }
    onEditorEscapeDirtyChanged: if (!editorEscapeDirty) editorExitHint = ""
    readonly property var editorNarrationWarnings: {
        if (!editingCardId || !cardDialog.visible || !cardNarrationController)
            return {hasStale: false, front: false, back: false, count: 0}
        return cardNarrationController.warningsForCard(currentCardDraft())
    }
    property int imageSession: -1
    property string globalErrorCode: ""
    property string globalErrorMessage: ""
    property string globalErrorDetails: ""
    property string rebindAction: ""
    property string rebindSequence: ""
    property string rebindError: ""
    property string credentialTarget: "voice"
    property string deleteTarget: ""
    property string deleteId: ""
    property string deleteName: ""
    property int deleteDescendantCount: 0
    property string summarizedQueue: ""
    readonly property string currentQueue: JSON.stringify(app.pendingCards.map(card => card.variantId || card.id))
    property bool restoringDeck: false
    property bool deckSelectionRestored: false
    readonly property bool historyBlockingModalOpen: startupReviewDialog.visible || cardPreviewDialog.visible || generateCardDialog.visible || studyGuidanceDialog.visible || checkpointDialog.visible || deckDialog.visible || cardDialog.visible || moveCardDialog.visible || postponeDialog.visible || commandPalette.visible || deckPicker.visible || rebindDialog.visible || credentialDialog.visible || voiceConfigDialog.visible || aiConfigDialog.visible || syncConfigDialog.visible || aiDialog.visible || atomicDialog.visible || cardCheckDialog.visible || deckCheckDialog.visible || tagAssistantDialog.visible || errorDialog.visible || cacheWarningDialog.visible || deleteDialog.visible || resetDialog.visible || narrationDialog.visible || deckHeatmapDialog.visible || imageDialog.visible || exportDialog.visible || importDialog.visible || review.correctionDialogVisible || detailDialog.chatConfirmationOpen || settings.modalDialogOpen
    readonly property bool modalOpen: historyBlockingModalOpen || detailDialog.visible
    readonly property bool typing: activeFocusItem !== null && activeFocusItem.text !== undefined && activeFocusItem.cursorPosition !== undefined
    onHistoryBlockingModalOpenChanged: {
        if (historyBlockingModalOpen && !startupReviewDialog.visible)
            window.abandonStartupReviewOffer()
    }
    onTypingChanged: {
        if (typing)
            window.abandonStartupReviewOffer()
    }
    readonly property var selectedDeck: deckById(app.selectedDeckId)
    readonly property var selectedCard: cardById(selectedCardId)
    Binding {
        target: app
        property: "navigationContext"
        value: ({page: window.page, card: window.selectedCardId, detail: window.detailOpen,
                 libraryY: window.libraryScrollY, search: window.cardSearchText})
    }
    readonly property var shortcutCommands: [
        {
            action: "undo",
            label: "Undo last action"
        },
        {
            action: "redo",
            label: "Redo last undone action"
        },
        {
            action: "redoAlternate",
            label: "Redo last undone action (alternate)"
        },
        {
            action: "commandPalette",
            label: "Open command palette"
        },
        {
            action: "deckSearch",
            label: "Find a deck"
        },
        {
            action: "newCard",
            label: "New card"
        },
        {
            action: "newDeck",
            label: "New deck"
        },
        {
            action: "editCard",
            label: "Edit selected card"
        },
        {
            action: "editReviewCard",
            label: "Edit revealed review card"
        },
        {
            action: "review",
            label: "Reveal answer"
        },
        {
            action: "previousCard",
            label: "Previous review card"
        },
        {
            action: "nextCard",
            label: "Next review card"
        },
        {
            action: "gradeMissed",
            label: "Grade: missed"
        },
        {
            action: "gradePartial",
            label: "Grade: partial recall"
        },
        {
            action: "gradeHard",
            label: "Grade: hard"
        },
        {
            action: "gradeGood",
            label: "Grade: good"
        },
        {
            action: "gradeEasy",
            label: "Grade: easy"
        },
        {
            action: "defer",
            label: "Defer to the queue's end"
        },
        {
            action: "postpone",
            label: "Postpone review date"
        },
        {
            action: "pause",
            label: "Pause or resume review"
        },
        {
            action: "microphone",
            label: "Trigger microphone"
        },
        {
            action: "reviewPage",
            label: "Open Review"
        },
        {
            action: "libraryPage",
            label: "Open Library"
        },
        {
            action: "historyPage",
            label: "Open History"
        },
        {
            action: "settingsPage",
            label: "Open Settings"
        },
        {
            action: "editorCorrectness",
            label: "Check correctness"
        },
        {
            action: "editorCompleteness",
            label: "Check completeness"
        },
        {
            action: "editorSplit",
            label: "Split front and back, or move between them"
        },
        {
            action: "editorCloze",
            label: "Hide selected words (cloze)"
        },
        {
            action: "editorImage",
            label: "Insert image"
        },
        {
            action: "saveCard",
            label: "Save card"
        }
    ]
    readonly property var paletteCommands: [
        {
            action: "undo",
            label: "Undo last action"
        },
        {
            action: "redo",
            label: "Redo last undone action"
        },
        {
            action: "deckSearch",
            label: "Find a deck"
        },
        {
            action: "newCard",
            label: "New card"
        },
        {
            action: "newDeck",
            label: "New deck"
        },
        {
            action: "editCard",
            label: "Edit selected card"
        },
        {
            action: "startReview",
            label: "Start review"
        },
        {
            action: "summary",
            label: "Summarize remaining cards"
        },
        {
            action: "atomicize",
            label: "Atomicize selected card"
        },
        {
            action: "reviewPage",
            label: "Open Review"
        },
        {
            action: "libraryPage",
            label: "Open Library"
        },
        {
            action: "historyPage",
            label: "Open History"
        },
        {
            action: "settingsPage",
            label: "Open Settings"
        }
    ]
    Settings {
        id: reviewPreferences
        category: "review"
        property bool pitStopEnabled: true
    }
    Settings {
        id: preferences
        category: "layout"
        property int page: 0
        property bool navCollapsed: false
        property string deckBrowserParentId: ""
        property bool deckTreeExpanded: false
        property bool detailOpen: false
        property int detailWidth: 380
        property string selectedDeckId: ""
        property bool libraryAllDecks: false
        property string selectedCardId: ""
        property real libraryY: 0
        property int settingsSection: 0
        property string deckContexts: "{}"
        property string pinnedDecks: "[]"
    }
    onPageChanged: {
        window.abandonStartupReviewOffer()
        preferences.page = page
        if (page !== 0 && app.reviewing && !app.startupReviewActive) {
            app.pauseReview()
            voice.enabled = false
        }
    }
    onNavCollapsedChanged: preferences.navCollapsed = navCollapsed
    onDeckBrowserParentIdChanged: preferences.deckBrowserParentId = deckBrowserParentId
    onDeckTreeExpandedChanged: preferences.deckTreeExpanded = deckTreeExpanded
    onDetailOpenChanged: preferences.detailOpen = detailOpen
    onSelectedCardIdChanged: {
        window.abandonStartupReviewOffer()
        preferences.selectedCardId = selectedCardId
    }
    onLibraryScrollYChanged: preferences.libraryY = libraryScrollY

    readonly property bool canNavigateBack: Qt.inputMethod.visible
        || (page === 1 && library.compactLayout && library.cardsVisible)
        || page !== 0 || review.phoneDetailsOpen || (app.reviewing && !app.paused)

    function navigateBack() {
        if (Qt.inputMethod.visible) {
            Qt.inputMethod.hide()
            return true
        }
        if (modalOpen)
            return false
        if (page === 1 && library.goBack())
            return true
        if (page !== 0) {
            page = 0
            return true
        }
        if (review.phoneDetailsOpen) {
            review.closePhoneDetails()
            return true
        }
        if (app.reviewing && !app.paused) {
            app.pauseReview()
            voice.enabled = false
            return true
        }
        return false
    }

    onClosing: function(close) {
        if (androidPlatform && startupReviewDialog.visible) {
            startupReviewDialog.requestClose()
            close.accepted = false
            return
        }
        if (androidPlatform && (modalOpen || navigateBack()))
            close.accepted = false
    }

    Shortcut {
        sequence: "Back"
        context: Qt.ApplicationShortcut
        autoRepeat: false
        enabled: window.androidPlatform && !window.modalOpen && window.canNavigateBack
        onActivated: window.navigateBack()
    }

    function deckById(id) {
        for (const d of app.decks)
            if (d.id === id)
                return d
        return ({})
    }
    function cardById(id) {
        for (const c of app.cards)
            if (c.id === id)
                return c
        return ({})
    }
    function compactText(source) {
        const paragraph = app.clozePlainText(String(source || "")).split(/\n\s*\n/)[0]
        return paragraph.replace(/!\[([^\]]*)\]\([^)]*\)/g, "$1").replace(/[#*_`{}]/g, "").replace(/\s+/g, " ").trim()
    }

    function dateTime(value) {
        const d = new Date(value)
        return isNaN(d.getTime()) ? String(value || "") : Qt.formatDateTime(d, "yyyy-MM-dd HH:mm")
    }
    function localPath(url) {
        if (String(url).startsWith("content://"))
            return String(url)
        return decodeURIComponent(String(url).replace(/^file:\/\//, ""))
    }
    function gradeLabel(value) {
        return typeof value === "number" ? ["Missed", "Partial", "Hard", "Good", "Easy"][value] || String(value) : String(value || "")
    }
    function actionLabel(action) {
        for (const c of shortcutCommands)
            if (c.action === action)
                return c.label
        return action
    }
    function pinnedDeckIds() {
        try {
            return JSON.parse(preferences.pinnedDecks)
        } catch (e) {
            return []
        }
    }
    function deckIsPinned(id) {
        return pinnedDeckIds().indexOf(id) >= 0
    }
    function toggleDeckPin(id) {
        const pins = pinnedDeckIds()
        const index = pins.indexOf(id)
        if (index >= 0)
            pins.splice(index, 1)
        else
            pins.push(id)
        preferences.pinnedDecks = JSON.stringify(pins)
    }
    function deckChoices(query, showAll) {
        const pins = pinnedDeckIds()
        const text = query.toLowerCase().trim()
        const decks = app.decks.filter(d => !text || (d.name + " " + (d.description || "")).toLowerCase().indexOf(text) >= 0)
        decks.sort((a, b) => {
            const pa = pins.indexOf(a.id) >= 0, pb = pins.indexOf(b.id) >= 0
            if (pa !== pb)
                return pa ? -1 : 1
            return String(b.createdAt || "").localeCompare(String(a.createdAt || "")) || a.name.localeCompare(b.name)
        })
        return text || showAll ? decks : decks.filter((d, i) => pins.indexOf(d.id) >= 0 || i < 6)
    }
    function setDeck(id, stayOnPage) {
        if (id === app.selectedDeckId) {
            if (!stayOnPage) {
                page = 1
                library.showDeck(id)
            }
            return
        }
        let contexts = ({})
        try {
            contexts = JSON.parse(preferences.deckContexts)
        } catch (e) {}
        contexts[app.selectedDeckId || "__library__"] = {
            card: selectedCardId,
            detail: detailOpen,
            scroll: libraryScrollY,
            search: cardSearchText
        }
        preferences.deckContexts = JSON.stringify(contexts)
        const saved = contexts[id || "__library__"] || ({})
        restoringDeck = true
        app.selectedDeckId = id
        preferences.selectedDeckId = id
        selectedCardId = saved.card || ""
        detailOpen = saved.detail || false
        cardSearchText = saved.search || ""
        libraryScrollY = saved.scroll || 0
        Qt.callLater(function () {
            library.restoreScroll(window.libraryScrollY)
            window.restoringDeck = false
        })
        if (!stayOnPage) {
            page = 1
            library.showDeck(id)
        }
    }
    function pickCard(id) {
        selectedCardId = id
        library.showDeck(app.selectedDeckId)
    }
    function deckIsDescendant(id, ancestorId) {
        let current = deckById(id)
        const visited = []
        while (current && current.id && current.parentId && visited.indexOf(current.id) < 0) {
            if (current.parentId === ancestorId)
                return true
            visited.push(current.id)
            current = deckById(current.parentId)
        }
        return false
    }
    function deckPath(id) {
        const names = []
        const visited = []
        let deck = deckById(id)
        while (deck.id && visited.indexOf(deck.id) < 0) {
            visited.push(deck.id)
            names.unshift(deck.name)
            deck = deckById(deck.parentId || "")
        }
        return names.join("::")
    }
    function deckPathChoices() {
        return app.decks.map(deck => Object.assign({}, deck, {name: deckPath(deck.id)}))
            .sort((a, b) => a.name.localeCompare(b.name) || a.id.localeCompare(b.id))
    }
    function deckParentChoices() {
        return [{ id: "", name: "Top level" }].concat(deckPathChoices().filter(d => d.id !== editingDeckId && !deckIsDescendant(d.id, editingDeckId)))
    }
    function openDeckEditor(id, parentId) {
        initializingDeckParent = true
        editingDeckId = id || ""
        editingDeckParentId = parentId || ""
        deckDialog.open()
    }
    function openCardEditor(id, returnToPreview) {
        if (editorSavePending)
            return
        if (!app.decks.length) {
            openDeckEditor("")
            return
        }
        editingCardId = id || ""
        editorReturnToPreview = !!returnToPreview && !!editingCardId
        cardDialog.open()
    }
    function editorCardVersion(card) {
        return JSON.stringify([card.deckId, card.kind, card.front, card.back, card.tags || "", Number(card.pointCount || 1)])
    }
    function returnEditorToDetail() {
        const id = editingCardId
        const saved = cardById(id)
        if (!id || !saved.id || editorSavePending || editorModelBusy || app.busy || media.busy) return
        const drafts = Object.assign({}, editorDetailDrafts)
        drafts[id] = {
            source: editorSource.text, deckId: editorDestinationDeckId,
            kindIndex: cardKind.currentIndex, inverted: cardInverted,
            tags: cardTags.text, difficulty: cardDifficulty.currentIndex,
            tab: editorTabs.currentIndex, cursor: editorSource.cursorPosition,
            sourceY: editorScroll.contentItem.contentY || 0,
            previewY: editorPreviewScroll.contentItem.contentY || 0,
            savedVersion: editorCardVersion(saved)
        }
        editorDetailDrafts = drafts
        editorReturnToPreview = false
        cardDialog.close()
        selectedCardId = id
        openSelectedDetail()
    }
    function openCardNarration(id) {
        const target = String(id || selectedCardId || "")
        if (target.length > 0)
            narrationDialog.openFor(target)
    }
    function clearPendingEditorSave() {
        editorSavePending = false
        editorSaveCardId = ""
        editorSaveSession = -1
        editorSaveFields = ({})
        editorSaveDestination = ""
        editorSaveRequestId = ""
    }
    function failEditorSave(code, message) {
        clearPendingEditorSave()
        localCardError = code + ": " + message
    }
    readonly property int markedPoints: app.answerPartCount(splitSource(editorSource.text).back)
    readonly property int effectivePoints: Math.max(1, markedPoints)
    readonly property int maxAnswerParts: 1000
    function markAnswerSelection() {
        const source = editorSource.text
        const parts = splitSource(source)
        const selected = editorSource.selectedText
        const at = editorSource.selectionStart
        const end = editorSource.selectionEnd
        if (parts.start < 0 || at < parts.after || !selected.trim() || /[\[\]\n]/.test(selected)) {
            localCardError = "ANSWER_PART_SELECTION: Select nonempty answer text below --- without brackets or line breaks."
            return
        }
        const marker = "[part:" + selected + "]"
        const proposed = source.slice(0, at) + marker + source.slice(end)
        const prefix = source.slice(parts.after, at)
        if (prefix.lastIndexOf("[part:") > prefix.lastIndexOf("]")
                || app.answerPartCount(splitSource(proposed).back) !== markedPoints + 1) {
            localCardError = "ANSWER_PART_SELECTION: Select plain answer text outside code, links and existing parts."
            return
        }
        if (markedPoints >= maxAnswerParts) {
            localCardError = "ANSWER_PART_LIMIT: Remove an answer part before adding another. The limit is " + maxAnswerParts + "."
            return
        }
        editorSource.remove(at, end)
        editorSource.insert(at, marker)
        localCardError = ""
        editorSource.forceActiveFocus()
    }
    function currentCardDraft() {
        const parts = splitSource(editorSource.text)
        const cloze = app.hasClozeMarkers(parts.front)
        const stored = editingCard()
        return {
            id: editingCardId,
            deckId: editorDestinationDeckId,
            kind: cloze || cardKind.currentValue === "cloze" ? "cloze" : cardInverted ? "reverse" : "basic",
            front: parts.front,
            back: parts.back,
            tags: CardDifficulty.withValue(cardTags.text, cardDifficulty.currentIndex),
            points: effectivePoints,
            pointCount: effectivePoints,
            narrations: stored && stored.narrations ? stored.narrations : ({}),
            narrationFingerprints: stored && stored.narrationFingerprints ? stored.narrationFingerprints : ({})
        }
    }
    function cardSubmission() {
        const draft = currentCardDraft()
        if (cardTags.text.split(",").some(tag => /^betterflash:difficulty:/i.test(tag.trim()))) {
            localCardError = "CARD_TAGS: The betterflash:difficulty: namespace is reserved. Use the Difficulty selector."
            return null
        }
        if (!draft.deckId || !deckById(draft.deckId).id) {
            localCardError = "CARD_DECK: Choose a deck for this card."
            return null
        }
        if (!draft.front) {
            localCardError = "CARD_FRONT: Write a question before the separator."
            return null
        }
        if (draft.kind !== "cloze" && !draft.back) {
            localCardError = "CARD_BACK: Add the answer after a standalone --- line."
            return null
        }
        return draft
    }
    function cardFieldsMatch(card, fields) {
        return card.id && card.deckId === fields.deckId && card.kind === fields.kind
                && card.front === fields.front && card.back === fields.back
                && CardDifficulty.matches(card.tags, fields.tags) && Number(card.pointCount || 1) === Number(fields.points)
    }
    function finishEditorSave(cardId, requestId, success) {
        if (!editorSavePending || requestId !== editorSaveRequestId)
            return
        if (!cardDialog.visible || editorSaveSession !== editorSession || editorSaveCardId !== editingCardId) {
            clearPendingEditorSave()
            return
        }
        if (!success) {
            failEditorSave(app.lastError.code || "CARD_SAVE", app.lastError.message
                           || "Could not save this card. Check the card fields and storage, then try again.")
            return
        }
        if (!cardId || (editorSaveCardId && cardId !== editorSaveCardId)) {
            failEditorSave("CARD_SAVE_TARGET", "The saved card could not be identified. Refresh the collection before saving again.")
            return
        }
        if (!editorSaveCardId)
            editingCardId = cardId
        if (app.lastError.message) {
            failEditorSave(app.lastError.code || "CARD_SAVE_REFRESH", app.lastError.message)
            return
        }
        const saved = cardById(cardId)
        if (!saved.id) {
            failEditorSave("CARD_SAVE_REFRESH", "The saved card is unavailable in the refreshed collection. Refresh the collection before trying again.")
            return
        }
        if (!cardFieldsMatch(saved, editorSaveFields)) {
            failEditorSave("CARD_SAVE_CHANGED", "The saved card differs from this draft. Review the card fields and try saving again.")
            return
        }
        const destination = editorSaveDestination
        const created = !editorSaveCardId
        const deckId = editorSaveFields.deckId
        clearPendingEditorSave()
        if (destination === "narration") {
            openCardNarration(cardId)
            return
        }
        if (app.selectedDeckId && deckId !== app.selectedDeckId)
            setDeck(deckId, true)
        if (editingGeneratedCard) {
            setDeck(deckId, true)
            cardSearchText = ""
            library.clearFilters()
        }
        pickCard(cardId)
        if (editingGeneratedCard)
            Qt.callLater(function () { library.restoreScroll(0) })
        editorReturnToPreview = false
        cardDialog.close()
        if (created || destination === "preview")
            cardPreviewDialog.openFor(cardId)
        else
            openSelectedDetail()
    }
    function beginEditorSave(submission, destination) {
        if (!cardDialog.visible || editorSavePending || editorModelBusy || app.busy || media.busy)
            return
        if (submission.points > maxAnswerParts) {
            localCardError = "ANSWER_PART_LIMIT: Reduce the number of marked answer parts to " + maxAnswerParts + " or fewer."
            return
        }
        const target = editingCardId
        const requestId = "card-editor-" + Date.now() + "-" + (++editorSaveSerial)
        const fields = Object.freeze({
            deckId: submission.deckId, kind: submission.kind,
            front: submission.front, back: submission.back,
            tags: target ? app.withoutCheckFollowUpTags(submission.tags) : submission.tags, points: submission.points
        })
        localCardError = ""
        editorSaveCardId = target
        editorSaveSession = editorSession
        editorSaveFields = fields
        editorSaveDestination = destination
        editorSaveRequestId = requestId
        editorSavePending = true
        const queued = app.saveCard(target, fields.deckId, fields.kind, fields.front, fields.back,
                                   fields.tags, fields.points, requestId, !target && editorDraftLocalOnly)
        if (!queued && editorSaveRequestId === requestId)
            failEditorSave(app.lastError.code || "CARD_SAVE_QUEUE", app.lastError.message
                           || "Could not queue this save. Restart the application and try again.")
    }
    function requestCardNarration() {
        if (!editingCardId || editorSavePending || app.busy || media.busy)
            return
        const submission = cardSubmission()
        if (!submission)
            return
        const stored = editingCard()
        if (cardFieldsMatch(stored, submission)) {
            openCardNarration(editingCardId)
            return
        }
        beginEditorSave(submission, "narration")
    }
    function openMoveCard(id) {
        if (!cardById(id).id)
            return
        if (detailDialog.visible)
            detailDialog.close()
        moveCardDialog.openFor([id])
    }
    function focusEditorSource() {
        if (!cardDialog.visible || editorTabs.currentIndex !== 0)
            return
        Qt.callLater(function() {
            if (cardDialog.visible && editorTabs.currentIndex === 0) {
                editorSource.forceActiveFocus()
                editorSource.cursorPosition = Math.min(editorSource.cursorPosition, editorSource.length)
            }
        })
    }
    function editingCard() {
        return cardById(editingCardId)
    }
    function splitSource(source) {
        const text = source.replace(/\r\n?/g, "\n")
        const match = /(^|\n)---[ \t]*(?=\n|$)/.exec(text)
        if (!match)
            return {
                front: text.trim(),
                back: "",
                start: -1,
                after: -1
            }
        const start = match.index + match[1].length
        const end = match.index + match[0].length
        return {
            front: text.slice(0, start).trim(),
            back: text.slice(end).trim(),
            start: start,
            after: end + (text.charAt(end) === "\n" ? 1 : 0)
        }
    }
    function isEditorTabNavigationKey(event) {
        return (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab)
            && (event.modifiers & Qt.ControlModifier) !== 0
            && (event.modifiers & (Qt.AltModifier | Qt.MetaModifier)) === 0
    }
    function popupOwnsKeyboardFocus(popup) {
        if (!popup || !popup.visible || !popup.contentItem) return false
        let item = activeFocusItem
        while (item) {
            if (item === popup.contentItem || item === popup.header || item === popup.footer) return true
            item = item.parent
        }
        return popup.activeFocus && activeFocusItem === popup.contentItem.parent
    }
    function editorKeyboardContext() {
        return cardDialog.visible && popupOwnsKeyboardFocus(cardDialog) && !editorSavePending && !editorModelBusy
            && !cardDeck.popup.visible && !cardKind.popup.visible && !cardDifficulty.popup.visible
            && !narrationDialog.visible && !imageDialog.visible && !errorDialog.visible
            && !cardCheckDialog.visible && !deckCheckDialog.visible && !tagAssistantDialog.visible
    }
    function navigateEditorTab(step) {
        if (!editorKeyboardContext() || editorTabs.count < 1) return
        editorTabs.currentIndex = (editorTabs.currentIndex + step + editorTabs.count) % editorTabs.count
        if (editorTabs.currentIndex === 0) editorSource.forceActiveFocus()
        else editorPreviewScroll.forceActiveFocus()
    }
    function escapeCardEditor() {
        if (!editorKeyboardContext() || !editingCardId || editingGeneratedCard || app.busy || media.busy) return
        if (editorEscapeDirty) {
            editorExitHint = "Unsaved changes. Press " + (shortcuts.displayBindings.saveCard || "Ctrl+S")
                + " to save and return to the card."
            return
        }
        if (editorReturnToPreview) cardDialog.close()
        else returnEditorToDetail()
    }
    function splitOrMove() {
        const parts = splitSource(editorSource.text)
        if (parts.start >= 0)
            editorSource.cursorPosition = editorSource.cursorPosition < parts.start ? parts.after : 0
        else {
            const at = editorSource.cursorPosition
            const insertion = "\n\n---\n\n"
            editorSource.insert(at, insertion)
            editorSource.cursorPosition = at + insertion.length
        }
        editorSource.forceActiveFocus()
    }
    function hideSelection() {
        editorErrorBlock.dismissed = false
        if (!editorSource.selectedText.length) {
            localCardError = "CLOZE_SELECTION: Select the words to hide, then try again."
            editorSource.forceActiveFocus()
            return
        }
        const parts = splitSource(editorSource.text)
        if (parts.start >= 0 && editorSource.selectionEnd > parts.start) {
            localCardError = "CLOZE_SELECTION: Select words on the front side."
            editorSource.forceActiveFocus()
            return
        }
        const selected = editorSource.selectedText
        const at = editorSource.selectionStart
        const clozeSource = parts.start >= 0 ? editorSource.text.slice(0, parts.start) : editorSource.text
        if (app.clozeSelectionOverlaps(clozeSource, at, editorSource.selectionEnd)) {
            localCardError = "CLOZE_OVERLAP: Select text outside existing cloze spans and finish incomplete markers. Edit a marker directly to change its group."
            return
        }
        const expression = /\[cloze(\d+):/g
        let maximum = 0
        let match
        while ((match = expression.exec(editorSource.text)) !== null) {
            let slashes = 0
            for (let i = match.index - 1; i >= 0 && editorSource.text[i] === "\\"; --i)
                ++slashes
            if (slashes % 2 === 0)
                maximum = Math.max(maximum, Number(match[1]))
        }
        if (maximum >= 999) {
            localCardError = "CLOZE_LIMIT: Use an existing cloze group, or create another card."
            return
        }
        const escaped = selected.replace(/[\\[\]|]/g, function (character) { return "\\" + character })
        const insertion = "[cloze" + (maximum + 1) + ":" + escaped + "]"
        editorSource.remove(editorSource.selectionStart, editorSource.selectionEnd)
        editorSource.insert(at, insertion)
        editorSource.cursorPosition = at + insertion.length
        cardKind.currentIndex = 1
        localCardError = ""
        editorSource.forceActiveFocus()
    }
    function chooseImage() {
        if (media.busy) {
            localCardError = "IMAGE_BUSY: Wait for the current image to finish importing."
            return
        }
        imageCursor = editorSource.cursorPosition
        imageSession = editorSession
        imageDialog.open()
    }
    function submitCard() {
        if (editorSavePending || editorModelBusy || app.busy || media.busy)
            return
        const submission = cardSubmission()
        if (!submission)
            return
        beginEditorSave(submission, editorReturnToPreview ? "preview" : "detail")
    }
    function refineGeneratedCard() {
        if (!editingGeneratedCard || editorSavePending || app.busy || media.busy)
            return
        if (editorModelBusy) {
            if (!cardGenerator.verifying) {
                cardGenerator.cancel()
                refinementPending = false
            }
            return
        }
        const draft = cardSubmission()
        if (!draft)
            return
        localCardError = ""
        refinementPending = true
        generatedErrorOperation = "refinement"
        cardGenerator.refine(draft, refinementInstructions.text, generationDifficulty)
    }
    function checkGeneratedAnswer() {
        if (!editingGeneratedCard || editorSavePending || app.busy || media.busy)
            return
        if (cardGenerator.verifying) {
            cardGenerator.cancel()
            return
        }
        if (editorModelBusy)
            return
        const draft = cardSubmission()
        if (!draft)
            return
        localCardError = ""
        generatedErrorOperation = "verification"
        cardGenerator.verify(draft)
    }
    function addAnotherCard(deckId) {
        setDeck(deckId, true)
        openCardEditor("")
    }
    function showUnreadableCards() {
        setDeck("", true)
        page = 1
        cardSearchText = ""
        library.cardScope = "collection"
        library.clearFilters()
        library.filterState = "unreadable"
        library.showDeck("", false)
    }
    function showCollectionIssues() {
        const details = app.collectionIssues.map(issue => (issue.code || "COLLECTION_RECORD") + ": "
            + (issue.message || "") + "\n" + (issue.detail || "")).join("\n\n")
        showError("COLLECTION_RECORDS", "Some collection records or supporting features need attention. Saved card content remains available.", details)
    }
    function submitDeck() {
        if (app.busy) return
        if (!deckName.text.trim()) {
            localDeckError = "DECK_NAME: Enter a deck name."
            deckName.forceActiveFocus()
            return
        }
        if (editingDeckParentId && !deckById(editingDeckParentId).id) {
            localDeckError = "DECK_PARENT: The chosen parent deck is no longer available. Choose an existing parent or Top level."
            return
        }
        if (editingDeckId)
            app.updateDeck(editingDeckId, deckName.text.trim(), deckDescription.text, editingDeckParentId)
        else {
            knownDeckIds = app.decks.map(deck => deck.id)
            pendingDeckName = deckName.text.trim()
            app.createDeck(deckName.text.trim(), deckDescription.text, editingDeckParentId)
        }
        deckDialog.close()
    }
    function confirmDelete(target, id, name) {
        deleteTarget = target
        deleteId = id
        deleteName = name
        deleteDescendantCount = target === "deck" ? app.decks.filter(d => d.id !== id && deckIsDescendant(d.id, id)).length : 0
        deleteDialog.open()
    }
    function confirmReset(target, id, name) {
        if (!app.developmentToolsEnabled || app.busy || !id)
            return
        resetDialog.target = target
        resetDialog.targetId = id
        resetDialog.targetName = name
        resetDialog.submitted = false
        resetDialog.resumeOnCancel = app.reviewing && !app.paused
        if (resetDialog.resumeOnCancel)
            app.pauseReview()
        resetDialog.open()
    }
    function openCredentials(target) {
        credentialTarget = target
        credentialDialog.open()
    }
    function showError(code, message, details) {
        globalErrorCode = code
        globalErrorMessage = message
        globalErrorDetails = details || ""
        errorDialog.open()
    }
    function reportLoggingError() {
        const error = diagnostics.errorInfo
        if (!error.message || errorDialog.visible)
            return
        showError(error.code || "LOG_WRITE", error.message, error.detail || "")
        diagnostics.acknowledgeError()
    }
    Connections {
        target: diagnostics
        function onChanged() { Qt.callLater(window.reportLoggingError) }
    }
    function historyActionAllowed(action) {
        return !detailDialog.actionMenuOpen && historyActionAvailable(action)
    }
    function historyActionAvailable(action) {
        if (typing || historyBlockingModalOpen || app.busy || actionHistory.busy)
            return false
        return action === "undo" ? actionHistory.canUndo : actionHistory.canRedo
    }
    function historyActionHint(action) {
        const undo = action === "undo"
        const label = undo ? actionHistory.undoLabel : actionHistory.redoLabel
        const bindings = undo ? [shortcuts.bindings.undo] : [shortcuts.bindings.redo, shortcuts.bindings.redoAlternate]
        const keys = bindings.filter(value => !!value).join(" / ")
        return Theme.shortcutHint((undo ? "Undo" : "Redo") + (label ? ": " + label : ""), keys)
    }
    function shortcutAllowed(action) {
        if (review.choosingParts && (action.startsWith("grade") || action === "review")) return false
        if (action === "undo" || action === "redo" || action === "redoAlternate")
            return historyActionAllowed(action)
        if (action === "editorSplit" || action === "editorCloze" || action === "editorImage" || action === "saveCard")
            return editorKeyboardContext() && !narrationDialog.visible
                    && !imageDialog.visible && !errorDialog.visible && !cardCheckDialog.visible && !deckCheckDialog.visible && !tagAssistantDialog.visible
                    && (action === "saveCard" || editorTabs.currentIndex === 0)
        if (action === "microphone") {
            const tests = voice.customSttTests
            if (typing || app.busy || voice.modelTestBusy || voice.sttTestBusy || voice.ttsTestBusy
                || tests && (tests.busy || tests.recording))
                return false
        }
        if (modalOpen)
            return false
        switch (action) {
        case "editReviewCard":
            return page === 0 && !typing && app.reviewing && app.answerRevealed && !app.busy && !!app.currentCard.id
        case "review":
        case "previousCard":
        case "nextCard":
        case "gradeMissed":
        case "gradePartial":
        case "gradeHard":
        case "gradeGood":
        case "gradeEasy":
        case "defer":
        case "postpone":
        case "pause":
            if (page !== 0 || typing || !app.reviewing || app.busy)
                return false
            if (action === "pause")
                return true
            if (!app.currentCard.id)
                return false
            if (action === "defer" || action === "postpone")
                return !app.reviewingCompletedCard
            if (app.paused)
                return false
            if ((action === "previousCard" || action === "nextCard") && review.timelineScrollHasFocus)
                return false
            if (action === "review" && (review.previewHasFocus || review.reviewUtilityHasFocus
                || activeFocusItem && activeFocusItem.pressed !== undefined && activeFocusItem.checkable !== undefined))
                return false
            return action.indexOf("grade") !== 0 || app.answerRevealed
        default:
            return true
        }
    }
    function runAction(action) {
        switch (action) {
        case "undo":
            if (historyActionAllowed(action))
                actionHistory.undo()
            break
        case "redo":
        case "redoAlternate":
            if (historyActionAllowed(action))
                actionHistory.redo()
            break
        case "commandPalette":
            commandPalette.open()
            break
        case "deckSearch":
            page = 1
            library.focusDeckSearch()
            break
        case "newCard":
            openCardEditor("")
            break
        case "newDeck":
            openDeckEditor("")
            break
        case "editReviewCard":
        case "editCard":
            {
                const id = page === 0 && app.currentCard.id ? (app.currentCard.cardId || app.currentCard.id) : selectedCardId
                if (id)
                    openCardEditor(id)
                else {
                    page = 1
                    library.focusCards()
                }
                break
            }
        case "startReview":
            page = 0
            if (!app.reviewing)
                app.startReview(app.selectedDeckId)
            else {
                if (app.paused)
                    app.resumeReview()
            }
            break
        case "summary":
            if (app.reviewing)
                aiDialog.open()
            break
        case "atomicize":
            openAtomicize(selectedCardId)
            break
        case "reviewPage":
            page = 0
            break
        case "libraryPage":
            page = 1
            break
        case "historyPage":
            page = 2
            break
        case "settingsPage":
            page = 3
            break
        case "review":
            app.revealAnswer()
            break
        case "previousCard":
            app.navigateReview(-1)
            break
        case "nextCard":
            app.navigateReview(1)
            break
        case "gradeMissed":
            if (!app.currentCard.syncConflict) app.grade(0)
            break
        case "gradePartial":
            if (!app.currentCard.syncConflict) review.openPartial()
            break
        case "gradeHard":
            if (!app.currentCard.syncConflict) app.grade(2)
            break
        case "gradeGood":
            if (!app.currentCard.syncConflict) app.grade(3)
            break
        case "gradeEasy":
            if (!app.currentCard.syncConflict) app.grade(4)
            break
        case "defer":
            app.deferCard()
            break
        case "postpone":
            postponeDialog.open()
            break
        case "pause":
            review.releasePauseFocus()
            if (app.paused)
                app.resumeReview()
            else
                app.pauseReview()
            break
        case "microphone":
            voice.triggerMicrophone()
            break
        case "editorSplit":
            splitOrMove()
            break
        case "editorCloze":
            hideSelection()
            break
        case "editorImage":
            chooseImage()
            break
        case "saveCard":
            submitCard()
            break
        }
    }
    function paletteResults(query) {
        const text = query.trim().toLowerCase()
        const actions = paletteCommands.filter(c => c.label.toLowerCase().indexOf(text) >= 0
            && (c.action !== "summary" || app.reviewing)
            && (c.action !== "atomicize" || !!selectedCard.id)
            && (c.action !== "undo" || actionHistory.canUndo)
            && (c.action !== "redo" || actionHistory.canRedo))
        const decks = app.decks.filter(d => d.name.toLowerCase().indexOf(text) >= 0).map(d => ({
                    action: "deck:" + d.id,
                    label: d.name,
                    deck: true
                }))
        const cards = text.length >= 2 ? app.cards.filter(c => (c.front + " " + c.back + " " + c.tags).toLowerCase().indexOf(text) >= 0).map(c => ({
                    action: "card:" + c.id,
                    label: compactText(c.front),
                    card: true,
                    deckId: c.deckId
                })) : []
        return actions.concat(decks, cards)
    }
    function choosePaletteResult() {
        const result = paletteList.model[paletteList.currentIndex]
        if (!result)
            return
        commandPalette.close()
        if (result.deck)
            setDeck(result.action.slice(5))
        else if (result.card) {
            setDeck(result.deckId)
            pickCard(result.action.slice(5))
        } else
            Qt.callLater(function () {
                runAction(result.action)
            })
    }
    function chooseDeckResult() {
        const d = deckResultList.model[deckResultList.currentIndex]
        if (d) {
            setDeck(d.id)
            deckPicker.close()
        }
    }

    header: ToolBar {
        objectName: "globalHeader"
        visible: !(window.compactLayout && window.page === 0 && app.reviewing && !app.startupReviewActive)
        implicitHeight: (window.compactLayout ? 48 : 76) + topPadding + bottomPadding
        background: Rectangle {
            color: Theme.canvas
            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: Theme.rule
            }
        }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: window.compactLayout ? window.gutter : 0
            anchors.rightMargin: window.gutter
            spacing: window.compactLayout ? 8 : 10
            Item {
                objectName: "appMark"
                visible: !window.compactLayout
                Layout.preferredWidth: window.collapsedNavigationWidth
                Layout.minimumWidth: Layout.preferredWidth
                Layout.maximumWidth: Layout.preferredWidth
                Layout.fillHeight: true
                BrandMark {
                    anchors.centerIn: parent
                    width: 48
                    height: 48
                }
                Rectangle {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: 1
                    height: 40
                    color: Theme.rule
                }
            }
            Label {
                objectName: "pageTitle"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.leftMargin: window.compactLayout ? 0 : 14
                text: ["Review", "Library", "History", "Settings"][window.page] || ""
                textFormat: Text.PlainText
                color: Theme.ink
                font.family: Theme.uiFont
                font.pixelSize: window.compactLayout ? 21 : 24
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            AppButton {
                objectName: "syncConflictNavigation"
                visible: sync.openConflictCount > 0
                text: window.compactLayout ? String(sync.openConflictCount)
                    : sync.openConflictCount + (sync.openConflictCount === 1 ? " conflict" : " conflicts")
                hint: "Open synchronization conflicts"
                Accessible.name: "Open " + sync.openConflictCount + " synchronization conflicts"
                onClicked: window.openConflictReview()
            }
            Label {
                textFormat: Text.PlainText
                visible: window.width >= 700
                text: app.statusMessage
                color: Theme.inkMuted
                font.family: Theme.monoFont
                font.pixelSize: 11
                elide: Text.ElideRight
                Layout.maximumWidth: Math.min(360, window.width * (microphoneStatus.visible ? 0.18 : 0.3))
            }
            AppButton {
                objectName: "modelCacheWarningButton"
                visible: !!ai.cacheErrorInfo.message
                text: window.compactLayout ? "Cache" : "Cache warning"
                foreground: Theme.warning
                outline: Theme.warning
                hint: "Model response cache warning. A model response may still be available. Open details or dismiss the notice."
                onClicked: cacheWarningDialog.open()
            }
            MicrophoneStatus {
                id: microphoneStatus
                objectName: "microphoneStatus"
                voice: window.voiceController
                narration: window.cardNarrationController
                compact: window.width < 700
            }
            GlyphButton {
                objectName: "commandPaletteButton"
                glyph: "keyboard"
                hint: Theme.shortcutHint("Command palette", shortcuts.displayBindings.commandPalette)
                onClicked: commandPalette.open()
            }
            AppButton {
                objectName: "recoverUnsavedChat"
                visible: cardChat.dirty
                text: "Unsaved chat"
                hint: "Recover an unsaved AI reply"
                onClicked: window.openCardChat(cardChat.cardId)
            }
            GlyphButton {
                objectName: "themeToggle"
                visible: !window.compactLayout || !Theme.preferences.showUndoRedo
                glyph: Theme.dark ? "sun" : "moon"
                hint: Theme.dark ? "Switch to light theme" : "Switch to dark theme"
                onClicked: Theme.toggle()
            }
            HistoryActionButton {
                objectName: "undoButton"
                ui: window
                visible: Theme.preferences.showUndoRedo && (!window.compactLayout || (!cardChat.dirty && !microphoneStatus.visible && !ai.cacheErrorInfo.message))
                action: "undo"
            }
            HistoryActionButton {
                objectName: "redoButton"
                ui: window
                visible: Theme.preferences.showUndoRedo && (!window.compactLayout || (!cardChat.dirty && !microphoneStatus.visible && !ai.cacheErrorInfo.message))
                action: "redo"
            }
        }
    }
    footer: ToolBar {
        objectName: "phoneNavigation"
        visible: window.compactLayout
        implicitHeight: visible ? 60 + topPadding + bottomPadding : 0
        background: Rectangle { color: Theme.surface; border.color: Theme.rule }
        RowLayout {
            anchors.fill: parent
            anchors.margins: 6
            spacing: 6
            Repeater {
                model: ["Review", "Library", "History", "Settings"]
                delegate: AppTabButton {
                    required property string modelData
                    required property int index
                    objectName: "phoneNav" + modelData
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumWidth: 0
                    text: modelData
                    checked: window.page === index
                    autoExclusive: false
                    font.pixelSize: 12
                    Accessible.name: "Open " + modelData
                    onClicked: window.page = index
                }
            }
        }
    }
    RowLayout {
        id: mainContent
        objectName: "mainContent"
        anchors.fill: parent
        spacing: 0
        SidebarNavigation {
            id: navigation
            objectName: "sideNavigation"
            visible: !window.compactLayout
            Layout.fillHeight: true
            Layout.preferredWidth: window.effectiveNavCollapsed ? window.collapsedNavigationWidth : 218
            Layout.minimumWidth: Layout.preferredWidth
            Layout.maximumWidth: Layout.preferredWidth
            collapsed: window.effectiveNavCollapsed
            distributed: true
            reviewGlyph: "review-flip"
            toggleVariant: 0
            toggleVisible: window.width >= 700
            currentIndex: window.page
            bindings: shortcuts.displayBindings
            onToggleRequested: window.navCollapsed = !window.navCollapsed
            onPageRequested: index => window.page = index
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0
            SyncStatusBanner {
                objectName: "syncStatusBanner"
                Layout.fillWidth: true
                controller: sync
                onViewConflictsRequested: window.openConflictReview()
                onConnectionRequested: window.openSyncConnectionDialog()
                onSignInRequested: window.openCredentials("sync")
                onSynchronizeRequested: sync.synchronize()
            }
            Rectangle {
                objectName: "collectionIssueNotice"
                visible: app.collectionLoaded && app.collectionIssues.length > 0
                Layout.fillWidth: true
                Layout.preferredHeight: issueContents.implicitHeight + 24
                color: Theme.accentSoft
                border.color: Theme.warning
                ColumnLayout {
                    id: issueContents
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 6
                    Label {
                        Layout.fillWidth: true
                        text: window.unreadableCardCount > 0
                            ? window.unreadableCardCount + " card(s) need repair. Your other saved cards remain available."
                            : "Collection notice: some supporting features need attention. Your saved cards remain available."
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: Theme.ink
                    }
                    Flow {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 8
                        AppButton { objectName: "showUnreadableCards"; visible: window.unreadableCardCount > 0; text: "Show affected cards"; onClicked: window.showUnreadableCards() }
                        AppButton { text: "Details"; onClicked: window.showCollectionIssues() }
                    }
                }
            }
            ColumnLayout {
                objectName: "collectionUnavailable"
                visible: !app.collectionLoaded && window.page !== 3
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: window.gutter
                spacing: 16
                Item { Layout.fillHeight: true }
                Label {
                    Layout.fillWidth: true
                    text: app.busy ? "Loading collection..." : "The collection could not be opened. No cards have been deleted by this failed load."
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: Theme.ink
                    font.pixelSize: 19
                }
                ErrorBlock {
                    Layout.fillWidth: true
                    message: app.lastError.message || ""
                    code: app.lastError.code || ""
                    details: (app.lastError.detail || "") + "\nCollection file: " + app.storagePath
                }
                AppButton { text: "Retry loading"; visible: !app.busy; onClicked: app.refresh() }
                Item { Layout.fillHeight: true }
            }
            StackLayout {
                id: pageStack
                visible: app.collectionLoaded || window.page === 3
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: window.page
                ReviewPage { id: review; ui: window; objectName: "reviewPage" }
                LibraryPage { id: library; ui: window; objectName: "libraryPage" }
                HistoryPage { ui: window; objectName: "historyPage" }
                SettingsPage { id: settings; ui: window; objectName: "settingsPage" }
            }
        }
    }

    component Sheet: Dialog {
        parent: Overlay.overlay
        property bool fitEditor: false
        readonly property real safeTop: fitEditor && parent ? parent.SafeArea.margins.top : 0
        readonly property real safeBottom: fitEditor && parent ? parent.SafeArea.margins.bottom : 0
        readonly property rect keyboard: Qt.inputMethod.keyboardRectangle
        readonly property bool typingOnPhone: fitEditor && window.androidPlatform && Qt.inputMethod.visible
        readonly property real bottomEdge: typingOnPhone && keyboard.height > 0 && keyboard.y > safeTop
            ? Math.min(parent.height - safeBottom, keyboard.y) : parent.height - safeBottom
        readonly property real editorSpace: Math.max(0, bottomEdge - safeTop - 2 * window.gutter)
        x: Math.round((parent.width - width) / 2)
        y: Math.round(safeTop + (bottomEdge - safeTop - height) / 2)
        modal: true
        width: Math.min(560, window.width - 2 * window.gutter)
        height: Math.min(implicitHeight, window.height - 2 * window.gutter)
        padding: window.width < 600 ? 14 : 20
        closePolicy: Popup.CloseOnEscape
        background: Rectangle {
            color: Theme.surface
            radius: 6
            border.color: Theme.rule
        }
        Overlay.modal: Rectangle {
            color: Theme.scrim
        }
    }
    Sheet {
        id: commandPalette
        objectName: "commandPalette"
        title: "Commands and decks"
        width: Math.min(650, window.width - 2 * window.gutter)
        height: Math.min(550, window.height - 40)
        onOpened: {
            commandSearch.text = ""
            paletteList.currentIndex = 0
            commandSearch.forceActiveFocus()
        }
        standardButtons: Dialog.Close
        contentItem: ColumnLayout {
            spacing: 12
            TextField {
                id: commandSearch
                objectName: "commandSearch"
                Layout.fillWidth: true
                placeholderText: "Find an action or deck"
                selectByMouse: true
                onTextChanged: paletteList.currentIndex = 0
                Keys.onDownPressed: paletteList.currentIndex = Math.min(paletteList.count - 1, paletteList.currentIndex + 1)
                Keys.onUpPressed: paletteList.currentIndex = Math.max(0, paletteList.currentIndex - 1)
                onAccepted: choosePaletteResult()
            }
            ListView {
                id: paletteList
                objectName: "commandResults"
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: window.paletteResults(commandSearch.text)
                keyNavigationEnabled: true
                ScrollBar.vertical: ScrollBar {}
                delegate: ItemDelegate {
                    required property var modelData
                    required property int index
                    width: ListView.view.width
                    height: 48
                    highlighted: index === paletteList.currentIndex
                    onClicked: {
                        paletteList.currentIndex = index
                        choosePaletteResult()
                    }
                    contentItem: RowLayout {
                        Label {
                            textFormat: Text.PlainText
                            text: modelData.label
                            color: Theme.ink
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        Label {
                            textFormat: Text.PlainText
                            text: modelData.deck ? "Deck" : modelData.card ? "Card" : (shortcuts.displayBindings[modelData.action] || "")
                            color: Theme.inkMuted
                            font.family: Theme.monoFont
                            font.pixelSize: 11
                        }
                    }
                    background: Rectangle {
                        color: parent.highlighted || parent.hovered ? Theme.accentSoft : Theme.transparent
                        border.color: parent.highlighted ? Theme.accent : Theme.transparent
                    }
                }
                Keys.onReturnPressed: choosePaletteResult()
                Keys.onEnterPressed: choosePaletteResult()
                Label {
                    textFormat: Text.PlainText
                    visible: paletteList.count === 0
                    text: "No matching actions or decks."
                    color: Theme.inkMuted
                    anchors.centerIn: parent
                }
            }
        }
    }
    Sheet {
        id: deckPicker
        objectName: "deckPicker"
        title: "Find a deck"
        property bool showAll: false
        height: Math.min(570, window.height - 40)
        onOpened: {
            deckSearch.text = ""
            showAll = false
            deckResultList.currentIndex = 0
            deckSearch.forceActiveFocus()
        }
        standardButtons: Dialog.Close
        contentItem: ColumnLayout {
            spacing: 12
            TextField {
                id: deckSearch
                objectName: "deckSearch"
                Layout.fillWidth: true
                placeholderText: "Search decks"
                selectByMouse: true
                onTextChanged: deckResultList.currentIndex = 0
                Keys.onDownPressed: deckResultList.currentIndex = Math.min(deckResultList.count - 1, deckResultList.currentIndex + 1)
                Keys.onUpPressed: deckResultList.currentIndex = Math.max(0, deckResultList.currentIndex - 1)
                onAccepted: chooseDeckResult()
            }
            ListView {
                id: deckResultList
                objectName: "deckResults"
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: window.deckChoices(deckSearch.text, deckPicker.showAll)
                ScrollBar.vertical: ScrollBar {}
                delegate: ItemDelegate {
                    required property var modelData
                    required property int index
                    width: ListView.view.width
                    height: 54
                    highlighted: index === deckResultList.currentIndex
                    onClicked: {
                        deckResultList.currentIndex = index
                        chooseDeckResult()
                    }
                    contentItem: RowLayout {
                        Label {
                            textFormat: Text.PlainText
                            text: modelData.name
                            color: Theme.ink
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                        }
                        GlyphButton {
                            glyph: "pin"
                            hint: window.deckIsPinned(modelData.id) ? "Unpin deck" : "Pin deck"
                            selected: window.deckIsPinned(modelData.id)
                            onClicked: window.toggleDeckPin(modelData.id)
                        }
                    }
                    background: Rectangle {
                        color: parent.highlighted || parent.hovered ? Theme.accentSoft : Theme.transparent
                        border.color: parent.highlighted ? Theme.accent : Theme.transparent
                    }
                }
                Keys.onReturnPressed: chooseDeckResult()
                Keys.onEnterPressed: chooseDeckResult()
                Label {
                    textFormat: Text.PlainText
                    visible: deckResultList.count === 0
                    text: app.decks.length ? "No matching decks." : "Create a deck to begin."
                    color: Theme.inkMuted
                    anchors.centerIn: parent
                }
            }
            RowLayout {
                Layout.fillWidth: true
                AppButton {
                    text: "New deck"
                    onClicked: {
                        deckPicker.close()
                        openDeckEditor("")
                    }
                }
                Item {
                    Layout.fillWidth: true
                }
                AppButton {
                    visible: !deckSearch.text && !deckPicker.showAll && app.decks.length > deckResultList.count
                    text: "All decks"
                    onClicked: deckPicker.showAll = true
                }
            }
        }
    }
    Sheet {
        id: deckDialog
        objectName: "deckDialog"
        title: editingDeckId ? "Edit deck" : "New deck"
        closePolicy: window.androidPlatform ? Popup.NoAutoClose : Popup.CloseOnEscape
        onOpened: {
            const d = deckById(editingDeckId)
            localDeckError = ""
            initializingDeckParent = true
            editingDeckParentId = d.parentId || editingDeckParentId || ""
            deckName.text = d.name || ""
            deckDescription.text = d.description || ""
            deckParent.currentIndex = Math.max(0, deckParent.indexOfValue(editingDeckParentId))
            initializingDeckParent = false
            deckName.forceActiveFocus()
        }
        Shortcut {
            sequences: ["Ctrl+Return", "Ctrl+Enter"]
            autoRepeat: false
            enabled: deckDialog.visible && window.popupOwnsKeyboardFocus(deckDialog) && !deckParent.popup.visible && !app.busy
            onActivated: window.submitDeck()
        }
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                textFormat: Text.PlainText
                text: "Name"
                color: Theme.inkMuted
            }
            TextField {
                id: deckName
                Keys.priority: Keys.BeforeItem
                objectName: "deckName"
                Layout.fillWidth: true
                selectByMouse: true
                maximumLength: 256
                onAccepted: deckDescription.forceActiveFocus()
                ContextMenu.menu: TextEditingMenu { editor: deckName }
                Keys.onPressed: event => {
                    if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && event.modifiers === Qt.ControlModifier) {
                        event.accepted = true
                        if (!event.isAutoRepeat) window.submitDeck()
                    }
                }
            }
            Label {
                textFormat: Text.PlainText
                text: "Description (optional)"
                color: Theme.inkMuted
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: 100
                contentWidth: availableWidth
                TextArea {
                    id: deckDescription
                    Keys.priority: Keys.BeforeItem
                    objectName: "deckDescription"
                    ContextMenu.menu: TextEditingMenu { editor: deckDescription }
                    Keys.onPressed: event => {
                        if (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter) return
                        if (event.modifiers === Qt.ControlModifier) {
                            event.accepted = true
                            if (!event.isAutoRepeat) window.submitDeck()
                        } else if (event.modifiers === Qt.NoModifier) {
                            event.accepted = true
                            deckParent.forceActiveFocus()
                        }
                    }
                    wrapMode: TextEdit.Wrap
                    selectByMouse: true
                }
            }
            Label {
                textFormat: Text.PlainText
                text: "Parent deck (optional)"
                color: Theme.inkMuted
            }
            AppComboBox {
                id: deckParent
                objectName: "deckParent"
                model: window.deckParentChoices()
                textRole: "name"
                valueRole: "id"
                Layout.fillWidth: true
                ToolTip.visible: hovered
                ToolTip.text: "Place this deck under another deck"
                onActivated: if (!initializingDeckParent) editingDeckParentId = currentValue || ""
                onModelChanged: Qt.callLater(function () {
                    if (deckDialog.visible)
                        deckParent.currentIndex = deckParent.indexOfValue(window.editingDeckParentId)
                })
            }
            ErrorBlock {
                message: localDeckError
                Layout.fillWidth: true
            }
        }
        footer: RowLayout {
            spacing: 10
            Item {
                Layout.fillWidth: true
            }
            AppButton {
                text: "Cancel"
                onClicked: deckDialog.close()
            }
            AppButton {
                objectName: "saveDeck"
                enabled: !app.busy && deckName.text.trim().length > 0
                text: "Save deck"
                primary: true
                onClicked: submitDeck()
            }
        }
    }
    Sheet {
        id: cardDialog
        fitEditor: window.androidPlatform
        readonly property bool narrow: width < 600
        property bool sourceKeyboardFocus: false
        readonly property bool composing: typingOnPhone && sourceKeyboardFocus && editorTabs.currentIndex === 0
        objectName: "cardDialog"
        focus: true
        title: editingGeneratedCard ? "Generated card draft" : repairingStoredCard ? "Repair card" : editingCardId ? "Edit card" : "New card"
        closePolicy: Popup.NoAutoClose
        width: Math.min(1440, window.width - 2 * window.gutter)
        height: Math.min(editingGeneratedCard ? 1120 : 800, editorSpace)
        padding: narrow ? 10 : 24
        background: Rectangle {
            color: Theme.surface
            radius: 16
            border.color: Theme.ledgerRule
        }
        header: Item {
            implicitHeight: cardDialog.narrow ? 50 : 76
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: cardDialog.padding
                anchors.rightMargin: cardDialog.padding
                anchors.topMargin: cardDialog.narrow ? 5 : 18
                anchors.bottomMargin: cardDialog.narrow ? 5 : 12
                spacing: cardDialog.narrow ? 6 : 16
                Label {
                    Layout.minimumWidth: 0
                    text: cardDialog.title
                    font.family: Theme.uiFont
                    font.pixelSize: cardDialog.narrow ? 19 : 24
                    font.bold: true
                    color: Theme.ink
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                AppButton {
                    visible: cardDialog.typingOnPhone
                    text: window.editingGeneratedCard ? "Accept" : "Save"
                    primary: true
                    enabled: saveCardButton.enabled
                    onClicked: window.submitCard()
                }
                AppButton {
                    objectName: "cardNarrationButton"
                    glyph: "mic"
                    visible: !!editingCardId && !cardDialog.typingOnPhone
                    text: editorSavePending ? "Saving card..." : editorDraftDirty
                          ? (window.width < 600 ? "Save + narrate" : "Save and record narration")
                          : (window.width < 600 ? "Narrate" : "Record narration")
                    hint: editorSavePending ? (editorSaveDestination === "narration"
                          ? "Saving card before opening narration" : "Saving card before opening detail")
                          : editorDraftDirty ? "Save this card, then record narration"
                          : "Record narration for this card"
                    enabled: !editorSavePending && !app.busy && !media.busy && !window.repairingStoredCard
                    onClicked: requestCardNarration()
                }
                NarrationWarning {
                    shown: window.editorNarrationWarnings.hasStale
                    reason: "A narration may no longer match the edited card text. Save the card, then confirm each affected side in Record narration."
                }
                GlyphButton { glyph: "close"; hint: "Close card editor"; enabled: !editorSavePending; onClicked: cardDialog.close() }
            }
        }
        onOpened: {
            clearPendingEditorSave()
            window.editorSession += 1
            const c = generatedCardDraft || editingCard()
            editingGeneratedCard = !!generatedCardDraft
            editorDraftLocalOnly = !!(generatedCardDraft && generatedCardDraft.localOnly)
            refinementPending = false
            refinementInstructions.text = ""
            localCardError = ""
            editorExitHint = ""
            editorDestinationDeckId = c.deckId || app.selectedDeckId
            cardDeck.currentIndex = cardDeck.indexOfValue(editorDestinationDeckId)
            cardKind.currentIndex = c.kind === "cloze" ? 1 : 0
            cardInverted = c.kind === "reverse"
            editorSource.text = (c.id || generatedCardDraft) ? c.front + (c.back ? "\n\n---\n\n" + c.back : "") : "\n\n---\n\n"
            cardTags.text = CardDifficulty.ordinaryTags(c.tags).join(", ")
            cardDifficulty.currentIndex = CardDifficulty.value(c.tags)
            generatedCardDraft = null
            editorTabs.currentIndex = 0
            editorSource.cursorPosition = 0
            const retained = !editingGeneratedCard && editingCardId ? editorDetailDrafts[editingCardId] : null
            if (retained) {
                const drafts = Object.assign({}, editorDetailDrafts)
                delete drafts[editingCardId]
                editorDetailDrafts = drafts
                editorDestinationDeckId = retained.deckId
                cardDeck.currentIndex = cardDeck.indexOfValue(retained.deckId)
                cardKind.currentIndex = retained.kindIndex
                cardInverted = retained.inverted
                editorSource.text = retained.source
                cardTags.text = retained.tags
                cardDifficulty.currentIndex = retained.difficulty || 0
                editorTabs.currentIndex = retained.tab
                editorSource.cursorPosition = Math.min(retained.cursor, editorSource.length)
                const session = editorSession
                Qt.callLater(function () {
                    if (!cardDialog.visible || editorSession !== session) return
                    const restore = (view, y) => {
                        const area = view.contentItem
                        area.contentY = Math.max(0, Math.min(y, area.contentHeight - area.height))
                    }
                    restore(editorScroll, retained.sourceY)
                    restore(editorPreviewScroll, retained.previewY)
                })
                if (retained.savedVersion !== editorCardVersion(c))
                    window.showError("CARD_DRAFT_CHANGED", "The saved card changed while this draft was retained. Your draft has been restored. Compare it with the saved detail view before saving.", "Card: " + editingCardId)
            }
            window.focusEditorSource()
        }
        onClosed: {
            window.imageSession = -1
            if (editingGeneratedCard)
                cardGenerator.cancel()
            refinementPending = false
            editingGeneratedCard = false
            clearPendingEditorSave()
            if (window.editorReturnToPreview) {
                cardPreviewDialog.openFor(window.editingCardId)
                window.editorReturnToPreview = false
            }
        }
        contentItem: ScrollView {
            id: cardForm
            contentHeight: cardFields.height
            contentWidth: availableWidth
            clip: true
            enabled: !editorSavePending
            ColumnLayout {
            id: cardFields
            width: cardForm.availableWidth
            height: Math.max(cardForm.availableHeight, Layout.minimumHeight)
            spacing: cardDialog.narrow ? 6 : 10
            Shortcut {
                sequence: "Ctrl+Tab"
                context: Qt.WindowShortcut
                autoRepeat: false
                enabled: window.editorKeyboardContext()
                onActivated: window.navigateEditorTab(1)
            }
            Shortcut {
                sequence: "Ctrl+Shift+Tab"
                context: Qt.WindowShortcut
                autoRepeat: false
                enabled: window.editorKeyboardContext()
                onActivated: window.navigateEditorTab(-1)
            }
            Shortcut {
                sequence: "Escape"
                context: Qt.WindowShortcut
                autoRepeat: false
                enabled: window.editorKeyboardContext() && !!window.editingCardId && !window.editingGeneratedCard
                    && !app.busy && !media.busy
                onActivated: window.escapeCardEditor()
            }
            Instantiator {
                model: ["editorSplit", "editorCloze", "editorImage", "saveCard"]
                delegate: Shortcut {
                    required property string modelData
                    sequence: shortcuts.bindings[modelData] || ""
                    context: Qt.WindowShortcut
                    enabled: window.shortcutAllowed(modelData)
                    onActivated: window.runAction(modelData)
                }
            }
            GenerationErrorNotice {
                objectName: "generatedCardErrorNotice"
                message: window.editingGeneratedCard ? cardGenerator.error : ""
                details: cardGenerator.errorDetail
                operation: window.generatedErrorOperation
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(implicitHeight, cardDialog.availableHeight * 0.35)
                Layout.maximumHeight: cardDialog.availableHeight * 0.35
            }
            RowLayout {
                Layout.fillWidth: true
                visible: !cardDialog.composing
                AppComboBox {
                    Layout.minimumWidth: 0
                    id: cardDeck
                    enabled: !window.editorModelBusy
                    objectName: "cardDeck"
                    model: window.deckPathChoices()
                    onActivated: window.editorDestinationDeckId = currentValue || ""
                    onModelChanged: Qt.callLater(function () {
                        if (cardDialog.visible)
                            cardDeck.currentIndex = cardDeck.indexOfValue(window.editorDestinationDeckId)
                    })
                    textRole: "name"
                    valueRole: "id"
                    displayText: currentIndex < 0 ? "Choose a deck" : currentText
                    Layout.fillWidth: true
                    ToolTip.visible: hovered
                    ToolTip.text: "Deck containing this card"
                }
                AppComboBox {
                    id: cardKind
                    enabled: !window.editorModelBusy
                    objectName: "cardKind"
                    model: [
                        {
                            label: "Basic",
                            key: "basic"
                        },
                        {
                            label: "Cloze",
                            key: "cloze"
                        }
                    ]
                    textRole: "label"
                    valueRole: "key"
                    Layout.preferredWidth: cardDialog.narrow ? 110 : 175
                    Layout.minimumWidth: 0
                    ToolTip.visible: hovered
                    ToolTip.text: "Choose Basic or Cloze card behavior."
                    onCurrentValueChanged: if (currentValue === "cloze") cardInverted = false
                }
            }
            RowLayout {
                Layout.fillWidth: true
                visible: !cardDialog.composing && (cardKind.currentValue !== "cloze" || (!editingCardId && !editingGeneratedCard))
                CheckBox {
                    id: createInverted
                    enabled: !window.editorModelBusy
                    objectName: "createInverted"
                    text: cardDialog.narrow ? "Both directions" : "Create inverted form"
                    Layout.fillWidth: cardDialog.narrow
                    Layout.minimumWidth: 0
                    visible: cardKind.currentValue !== "cloze"
                    checked: cardInverted
                    onToggled: cardInverted = checked
                    ToolTip.visible: hovered
                    ToolTip.text: "Schedule the card in both directions"
                }
                AppButton {
                    objectName: "generateFromNewCard"
                    text: cardDialog.narrow ? "Generate" : "Generate card"
                    visible: !editingCardId && !editingGeneratedCard
                    enabled: !app.busy && !media.busy && !cardGenerator.busy && !!window.deckById(window.editorDestinationDeckId).id
                    hint: "Replace this unsaved draft with the generation prompt for the selected deck."
                    onClicked: {
                        const deckId = window.editorDestinationDeckId
                        cardDialog.close()
                        window.openGenerateNewCard(deckId)
                    }
                }
                Item { visible: !cardDialog.narrow; Layout.fillWidth: true }
            }
            RowLayout {
                Layout.fillWidth: true
                TabBar {
                    Layout.minimumWidth: 0
                    id: editorTabs
                    objectName: "editorTabs"
                    Layout.fillWidth: true
                    TabButton {
                        id: sourceTab
                        text: "Source"
                        background: Rectangle {
                            radius: 7
                            color: sourceTab.checked ? Theme.editorTabActive : Theme.editorTabInactive
                            border.color: sourceTab.checked ? Theme.editorTabActive : Theme.rule
                        }
                        contentItem: Label {
                            text: sourceTab.text
                            color: sourceTab.checked ? Theme.editorTabActiveInk : Theme.inkMuted
                            font.family: Theme.monoFont
                            font.pixelSize: 16
                            font.bold: sourceTab.checked
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                    TabButton {
                        id: previewTab
                        text: "Preview"
                        background: Rectangle {
                            radius: 7
                            color: previewTab.checked ? Theme.editorTabActive : Theme.editorTabInactive
                            border.color: previewTab.checked ? Theme.editorTabActive : Theme.rule
                        }
                        contentItem: Label {
                            text: previewTab.text
                            color: previewTab.checked ? Theme.editorTabActiveInk : Theme.inkMuted
                            font.family: Theme.monoFont
                            font.pixelSize: 16
                            font.bold: previewTab.checked
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                    onCurrentIndexChanged: window.focusEditorSource()
                }
                GlyphButton {
                    glyph: "image"
                    focusPolicy: Qt.NoFocus
                    hint: Theme.shortcutHint("Insert image", shortcuts.displayBindings.editorImage)
                    enabled: editorTabs.currentIndex === 0 && !media.busy && !window.editorModelBusy
                    onClicked: chooseImage()
                }
                GlyphButton {
                    glyph: "eye-closed-lashes"
                    objectName: "editorClozeButton"
                    focusPolicy: Qt.NoFocus
                    hint: Theme.shortcutHint("Hide selected words", shortcuts.displayBindings.editorCloze)
                    enabled: editorTabs.currentIndex === 0 && !window.editorModelBusy
                    onClicked: hideSelection()
                }
            }
            RowLayout {
                visible: editorTabs.currentIndex === 0 && window.editorNarrationWarnings.hasStale
                Layout.fillWidth: true
                spacing: 16
                Label {
                    text: "Narration alignment"
                    color: Theme.inkMuted
                    font.family: Theme.monoFont
                    font.pixelSize: 11
                }
                RowLayout {
                    spacing: 6
                    Label { text: "Front"; color: Theme.inkMuted; font.pixelSize: 11 }
                    NarrationWarning {
                        shown: window.editorNarrationWarnings.front
                        reason: "A recording may no longer match this front text. Save the card, then check the affected forms in Record narration."
                    }
                }
                RowLayout {
                    spacing: 6
                    Label { text: "Back"; color: Theme.inkMuted; font.pixelSize: 11 }
                    NarrationWarning {
                        shown: window.editorNarrationWarnings.back
                        reason: "A recording may no longer match this back text. Save the card, then check the affected forms in Record narration."
                    }
                }
                Item { Layout.fillWidth: true }
            }
            GridLayout {
                columns: cardDialog.width >= 1000 ? 2 : 1
                columnSpacing: 14
                rowSpacing: 10
                Layout.fillWidth: true
                Layout.fillHeight: true
            StackLayout {
                currentIndex: editorTabs.currentIndex
                Layout.minimumWidth: 0
                Layout.minimumHeight: cardDialog.composing ? 96 : 120
                Layout.fillWidth: true
                Layout.fillHeight: true
                ScrollView {
                    id: editorScroll
                    objectName: "editorScroll"
                    onAvailableHeightChanged: Qt.callLater(editorSource.followCursor)
                    clip: true
                    contentWidth: availableWidth
                    background: Rectangle {
                        radius: 10
                        color: Theme.editorField
                        border.width: editorSource.activeFocus ? 2 : 1
                        border.color: editorSource.activeFocus ? Theme.timelineDue : Theme.rule
                    }
                    // Process the touch press before Android sends its native word selection.
                    TextEdit {
                        id: editorSource
                        activeFocusOnTab: true
                        selectionColor: Theme.accent
                        selectedTextColor: Theme.onAccent
                        activeFocusOnPress: !window.androidPlatform
                        readonly property bool selectionActions: !activeFocusOnPress && selectionStart >= 0
                                                                 && selectionEnd > selectionStart && selectionEnd <= length
                        inputMethodHints: selectionActions ? Qt.ImhNoEditMenu : Qt.ImhNone
                        SourceSelectionMenu {
                            id: selectionMenu
                            editor: editorSource
                            viewport: editorScroll.contentItem
                        }
                        signal requestKeyboard()
                        onRequestKeyboard: {
                            forceActiveFocus(Qt.MouseFocusReason)
                            Qt.inputMethod.show()
                            Qt.callLater(followCursor)
                        }
                        // Android needs a focused input target for native selection handles.
                        // Only a completed tap should also open the keyboard.
                        TapHandler {
                            enabled: !editorSource.activeFocusOnPress && !editorSource.readOnly
                            gesturePolicy: TapHandler.DragThreshold
                            property bool menuPress: false
                            onPressedChanged: if (pressed) {
                                menuPress = selectionMenu.visible && selectionMenu.contains(
                                    selectionMenu.mapFromItem(editorSource, point.position))
                                if (!menuPress) editorSource.forceActiveFocus(Qt.MouseFocusReason)
                            }
                            onTapped: Qt.callLater(function() {
                                if (!menuPress && editorSource.activeFocus && !editorSource.readOnly
                                        && editorSource.selectionStart === editorSource.selectionEnd)
                                    editorSource.requestKeyboard()
                            })
                        }
                        persistentSelection: true
                        ContextMenu.menu: window.androidPlatform ? null : editorTextMenu
                        TextEditingMenu {
                            id: editorTextMenu
                            editor: editorSource
                            AppMenuItem {
                                text: "Mark answer part"
                                glyph: "check"
                                enabled: !editorSource.readOnly && editorSource.selectionStart !== editorSource.selectionEnd
                                onTriggered: window.markAnswerSelection()
                            }
                        }
                        readOnly: window.editorModelBusy
                        objectName: "editorSource"
                        function followCursor() {
                            if (!activeFocus || !editorScroll.visible) return
                            const view = editorScroll.contentItem
                            const maximum = Math.max(0, view.contentHeight - view.height)
                            const top = cursorRectangle.y - topPadding
                            const bottom = cursorRectangle.y + cursorRectangle.height + bottomPadding
                            let position = view.contentY
                            if (bottom > position + view.height) position = bottom - view.height
                            if (top < position) position = top
                            view.contentY = Math.max(0, Math.min(maximum, position))
                        }
                        onCursorRectangleChanged: Qt.callLater(followCursor)
                        onActiveFocusChanged: if (activeFocus) cardDialog.sourceKeyboardFocus = true
                        Keys.priority: Keys.BeforeItem
                        Keys.onShortcutOverride: function(event) {
                            if (window.editorKeyboardContext() && window.isEditorTabNavigationKey(event))
                                event.accepted = true
                        }
                        Keys.onPressed: function(event) {
                            if (!window.editorKeyboardContext() || !window.isEditorTabNavigationKey(event))
                                return
                            event.accepted = true
                            if (!event.isAutoRepeat)
                                window.navigateEditorTab(event.key === Qt.Key_Backtab || (event.modifiers & Qt.ShiftModifier) !== 0 ? -1 : 1)
                        }
                        font.family: Theme.monoFont
                        font.pixelSize: 17
                        wrapMode: TextEdit.Wrap
                        selectByMouse: true
                        textFormat: TextEdit.PlainText
                        width: editorScroll.availableWidth
                        height: Math.max(editorScroll.availableHeight, implicitHeight)
                        leftPadding: 14
                        rightPadding: 14
                        topPadding: 14
                        bottomPadding: 14
                        color: Theme.ink
                        Label {
                            visible: !editorSource.length && !editorSource.preeditText.length
                            x: editorSource.leftPadding
                            y: editorSource.topPadding
                            width: editorSource.width - x - editorSource.rightPadding
                            text: "Question in Markdown\n\n---\n\nAnswer in Markdown"
                            color: Theme.inkMuted
                            font: editorSource.font
                            wrapMode: Text.Wrap
                        }
                    }
                }
                ScrollView {
                    id: editorPreviewScroll
                    objectName: "editorPreviewScroll"
                    clip: true
                    contentWidth: availableWidth
                    ColumnLayout {
                        width: parent.width
                        spacing: 16
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Label {
                                textFormat: Text.PlainText
                                text: "Front"
                                color: Theme.inkMuted
                                font.family: Theme.monoFont
                                font.pixelSize: 11
                            }
                            NarrationWarning {
                                shown: window.editorNarrationWarnings.front
                                reason: "A recording may no longer match this front text. Save the card, then check the affected forms in Record narration."
                            }
                            Item { Layout.fillWidth: true }
                        }
                        MarkdownPane {
                            markdown: splitSource(editorSource.text).front
                            clozePreview: currentCardDraft().kind === "cloze"
                            mediaRoot: media.rootPath
                            Layout.fillWidth: true
                            Layout.preferredHeight: implicitHeight
                            baseFontSize: 18
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            height: 1
                            color: Theme.rule
                        }
                        RowLayout {
                            id: editorBackPreviewHeading
                            Layout.fillWidth: true
                            spacing: 8
                            Label {
                                textFormat: Text.PlainText
                                text: "Back"
                                color: Theme.inkMuted
                                font.family: Theme.monoFont
                                font.pixelSize: 11
                            }
                            NarrationWarning {
                                shown: window.editorNarrationWarnings.back
                                reason: "A recording may no longer match this back text. Save the card, then check the affected forms in Record narration."
                            }
                            Item { Layout.fillWidth: true }
                        }
                        MarkdownPane {
                            markdown: splitSource(editorSource.text).back
                            mediaRoot: media.rootPath
                            Layout.fillWidth: true
                            Layout.preferredHeight: implicitHeight
                            baseFontSize: 18
                        }
                        ColumnLayout {
                            visible: cardInverted && cardKind.currentValue !== "cloze"
                            Layout.fillWidth: true
                            spacing: 8
                            Label {
                                textFormat: Text.PlainText
                                text: "Inverted front"
                                color: Theme.inkMuted
                                font.family: Theme.monoFont
                                font.pixelSize: 11
                            }
                            MarkdownPane {
                                objectName: "invertedFrontPreview"
                                markdown: "Ask the question that this answers based on deck context: \n\n" + splitSource(editorSource.text).back
                                mediaRoot: media.rootPath
                                Layout.fillWidth: true
                                Layout.preferredHeight: implicitHeight
                                baseFontSize: 18
                            }
                            Label {
                                textFormat: Text.PlainText
                                text: "Inverted back"
                                color: Theme.inkMuted
                                font.family: Theme.monoFont
                                font.pixelSize: 11
                            }
                            MarkdownPane {
                                objectName: "invertedBackPreview"
                                markdown: splitSource(editorSource.text).front
                                mediaRoot: media.rootPath
                                Layout.fillWidth: true
                                Layout.preferredHeight: implicitHeight
                                baseFontSize: 18
                            }
                        }
                    }
                }
            }
            EditorCheckFindings {
                reports: window.editorCheckReports
                draft: window.currentCardDraft()
                visible: Object.keys(reports).length > 0
                Layout.fillWidth: true
                Layout.fillHeight: cardDialog.width >= 1000
                Layout.preferredWidth: cardDialog.width >= 1000 ? 330 : -1
                Layout.maximumWidth: cardDialog.width >= 1000 ? 420 : Infinity
                Layout.preferredHeight: cardDialog.width >= 1000 ? -1 : 170
                onDismissRequested: mode => window.dismissEditorCheck(mode)
            }
            }
            Label {
                textFormat: Text.PlainText
                visible: !cardDialog.narrow
                text: "Ctrl+Tab / Ctrl+Shift+Tab switches Source and Preview. " + shortcuts.displayBindings.editorSplit + " separates front and back or moves between them. " + shortcuts.displayBindings.editorCloze + " hides a selection."
                color: Theme.inkMuted
                font.pixelSize: 11
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            RowLayout {
                Layout.fillWidth: true
                visible: !cardDialog.composing
                TextField {
                    Layout.minimumWidth: 0
                    id: cardTags
                    onActiveFocusChanged: if (activeFocus) cardDialog.sourceKeyboardFocus = false
                    readOnly: window.editorModelBusy
                    objectName: "cardTags"
                    placeholderText: "Tags, separated by commas"
                    Layout.fillWidth: true
                    selectByMouse: true
                }
                AppComboBox {
                    id: cardDifficulty
                    Layout.preferredWidth: cardDialog.narrow ? 130 : 210
                    Layout.minimumWidth: 0
                    displayText: currentIndex > 0 ? currentText : "Difficulty"
                    comboHint: "Optional card difficulty. Does not change scheduling."
                    objectName: "cardDifficulty"
                    enabled: !window.editorModelBusy
                    Accessible.name: "Card difficulty"
                    model: CardDifficulty.labels()
                }
            }
            RowLayout {
                Layout.fillWidth: true
                visible: !cardDialog.composing
                Label {
                    text: window.markedPoints === 1 ? "1 marked part" : window.markedPoints + " marked parts"
                    color: Theme.ink
                    font.pixelSize: 14
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                }
                AppButton {
                    objectName: "markAnswerPart"
                    text: "Mark answer part"
                    focusPolicy: Qt.NoFocus
                    enabled: editorTabs.currentIndex === 0 && !window.editorModelBusy && editorSource.selectionStart !== editorSource.selectionEnd
                    onClicked: window.markAnswerSelection()
                    hint: "Count selected answer text as one point. Remove the [part: ] wrapper to unmark it."
                }
            }
            ScrollView {
                id: editorErrors
                readonly property var sourceIssue: window.editingCardId ? (window.editingCard().loadError || {}) : ({})
                readonly property string message: localCardError || media.error || sourceIssue.message || ""
                visible: message.length > 0 && !editorErrorBlock.dismissed
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(96, editorErrorBlock.implicitHeight)
                contentWidth: availableWidth
                clip: true
                ErrorBlock {
                    id: editorErrorBlock
                    width: editorErrors.availableWidth
                    message: editorErrors.message
                    code: editorErrors.sourceIssue.code || ""
                    details: (editorErrors.sourceIssue.detail || "") + (window.repairingStoredCard ? "\nSaving a repair first creates a recovery copy beside the collection, in its recovery folder, and clears session Undo/Redo. Existing learning records are retained." : "")
                }
            }
            ScrollView {
                id: generatedControlsViewport
                visible: window.editingGeneratedCard
                Layout.fillWidth: true
                Layout.minimumHeight: 0
                Layout.preferredHeight: Math.min(generatedControls.implicitHeight,
                    Math.max(72, cardDialog.availableHeight * 0.35))
                contentWidth: availableWidth
                clip: true
                ColumnLayout {
                    id: generatedControls
                    width: generatedControlsViewport.availableWidth
                    spacing: 6
                    RowLayout {
                        Layout.fillWidth: true
                        Label { text: "Difficulty"; color: Theme.ink }
                        AppComboBox {
                            objectName: "refinementDifficulty"
                            model: window.generationDifficultyChoices
                            textRole: "label"
                            valueRole: "key"
                            currentIndex: Math.max(0, indexOfValue(window.generationDifficulty))
                            onActivated: window.generationDifficulty = currentValue
                            enabled: !window.editorModelBusy && !window.editorSavePending
                            Layout.fillWidth: true
                            comboHint: cardGenerator.deckGeneration
                                ? "Requested challenge relative to the current draft. Review scheduling is unchanged."
                                : "Requested challenge relative to the source card. Review scheduling is unchanged."
                        }
                    }
                    Label {
                        text: "Refinement instructions (optional)"
                        color: Theme.ink
                        font.bold: true
                    }
                    ScrollView {
                        id: refinementScroll
                        Layout.fillWidth: true
                        Layout.preferredHeight: 72
                        contentWidth: availableWidth
                        clip: true
                        TextArea {
                            id: refinementInstructions
                            onActiveFocusChanged: if (activeFocus) cardDialog.sourceKeyboardFocus = false
                            objectName: "refinementInstructions"
                            width: refinementScroll.availableWidth
                            height: Math.max(refinementScroll.availableHeight, implicitHeight)
                            readOnly: window.editorModelBusy
                            textFormat: TextEdit.PlainText
                            wrapMode: TextEdit.Wrap
                            selectByMouse: true
                            padding: 10
                            color: Theme.ink
                            placeholderText: "Describe what to change in this draft."
                            Accessible.name: "Refinement instructions"
                            background: Rectangle {
                                radius: 8
                                color: Theme.editorField
                                border.color: refinementInstructions.activeFocus ? Theme.accent : Theme.rule
                                border.width: refinementInstructions.activeFocus ? 2 : 1
                            }
                        }
                    }
                    ModelCacheControl {
                        operation: cardGenerator
                        policyEnabled: !window.editorSavePending
                        Layout.fillWidth: true
                    }
                    Flow {
                        Layout.fillWidth: true
                        spacing: 12
                        AppButton {
                            objectName: "refineGeneratedCard"
                            text: window.editorModelBusy && !cardGenerator.verifying ? "Cancel refinement" : "Generate refinement"
                            hint: "Refine the edited draft with the selected difficulty and instructions. Nothing is saved until you accept."
                            enabled: !app.busy && !media.busy && !window.editorSavePending && !cardGenerator.verifying
                            onClicked: window.refineGeneratedCard()
                        }
                        AppButton {
                            objectName: "checkGeneratedAnswer"
                            text: cardGenerator.verifying ? "Cancel check" : "Check answer"
                            hint: "Ask the configured model to solve the question without the draft answer, then compare the two answers. Review the result before saving."
                            enabled: !app.busy && !media.busy && !window.editorSavePending
                                && (!window.editorModelBusy || cardGenerator.verifying)
                            onClicked: window.checkGeneratedAnswer()
                        }
                    }
                    Label {
                        visible: cardGenerator.verifying
                        text: "Checking the answer with the selected model..."
                        color: Theme.inkMuted
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                    }
                    ColumnLayout {
                        id: answerCheck
                        readonly property var result: cardGenerator.verification
                        readonly property bool current: !!result.verdict
                            && cardGenerator.verificationMatches(window.currentCardDraft())
                        property bool expanded: false
                        visible: !!result.verdict
                        Layout.fillWidth: true
                        spacing: 6
                        onCurrentChanged: expanded = false
                        RowLayout {
                            Layout.fillWidth: true
                            Label {
                                Layout.fillWidth: true
                                color: Theme.ink
                                font.bold: true
                                wrapMode: Text.Wrap
                                text: {
                                    if (!answerCheck.current) return "Draft changed. Check the answer again."
                                    switch (answerCheck.result.verdict) {
                                    case "agrees": return window.currentCardDraft().kind === "reverse"
                                        ? "Answer check: model agrees (Front to Back)" : "Answer check: model agrees"
                                    case "issues": return "Answer check: issues found"
                                    default: return "Answer check: uncertain"
                                    }
                                }
                            }
                            AppButton {
                                text: answerCheck.expanded ? "Hide details" : "Show details"
                                visible: answerCheck.current
                                onClicked: answerCheck.expanded = !answerCheck.expanded
                            }
                        }
                        ScrollView {
                            id: answerCheckDetails
                            visible: answerCheck.current && answerCheck.expanded
                            Layout.fillWidth: true
                            Layout.preferredHeight: Math.min(120, answerCheckText.implicitHeight)
                            contentWidth: availableWidth
                            clip: true
                            Label {
                                id: answerCheckText
                                width: answerCheckDetails.availableWidth
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                color: Theme.ink
                                text: (answerCheck.result.reason || "")
                                    + (answerCheck.result.independentAnswer ? "\n\nIndependent answer:\n" + answerCheck.result.independentAnswer : "")
                            }
                        }
                        Label {
                            visible: answerCheck.current
                            text: window.currentCardDraft().kind === "reverse"
                                ? "The check covers Front to Back only. Review the inverted form separately. Model checks can be wrong."
                                : "Model checks can be wrong. Review before accepting."
                            color: Theme.inkMuted
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
        }
        }
        footer: ColumnLayout {
            spacing: cardDialog.narrow ? 5 : 10
            CardCheckActions {
                visible: !cardDialog.typingOnPhone
                keyboardContext: window.editorKeyboardContext()
                Layout.fillWidth: true
                enabled: !window.editorSavePending && !window.editorModelBusy && !media.busy && !app.busy
                onCheckRequested: mode => {
                    const draft = window.currentCardDraft()
                    window.openCardCheck(mode, draft.front, draft.back, draft.kind, false, window.editingCardId,
                        {id: window.editingCardId, deckId: draft.deckId, localOnly: window.editorDraftLocalOnly})
                }
            }
            Label {
                text: window.checkRetentionNotice
                visible: text.length > 0
                textFormat: Text.PlainText
                color: Theme.inkMuted
                wrapMode: Text.Wrap
                Layout.fillWidth: true
                font.pixelSize: 11
            }
            Label {
                text: window.editorExitHint
                visible: text.length > 0
                textFormat: Text.PlainText
                color: Theme.warning
                wrapMode: Text.Wrap
                Layout.fillWidth: true
                Accessible.role: Accessible.AlertMessage
            }
            GridLayout {
                Layout.fillWidth: true
                visible: !cardDialog.typingOnPhone
                columns: cardDialog.width < 600 ? 1 : 3
                columnSpacing: 10
                rowSpacing: 10
                AppButton {
                    objectName: "returnEditorToDetail"
                    text: "Return to detail view"
                    glyph: "chevron-left-bold"
                    visible: !!editingCardId && !editingGeneratedCard
                    Layout.alignment: Qt.AlignLeft
                    enabled: !editorSavePending && !editorModelBusy && !app.busy && !media.busy && !!window.cardById(editingCardId).id
                    hint: "View the saved card without saving. Your draft is retained until you reopen this editor during this session."
                    onClicked: window.returnEditorToDetail()
                }
                Item { visible: cardDialog.width >= 600; Layout.fillWidth: true }
                RowLayout {
                    Layout.fillWidth: cardDialog.width < 600
                    Layout.alignment: Qt.AlignRight
                    spacing: 10
                    Item { visible: cardDialog.width < 600; Layout.fillWidth: true }
                    AppButton {
                        text: "Cancel"
                        enabled: !editorSavePending
                        onClicked: cardDialog.close()
                    }
                    AppButton {
                        id: saveCardButton
                        objectName: "saveCard"
                        text: editorSavePending ? "Saving card..." : editingGeneratedCard ? "Accept generated card" : repairingStoredCard ? "Repair card" : "Save card"
                        primary: true
                        hint: Theme.shortcutHint("Save card", shortcuts.displayBindings.saveCard)
                        enabled: !media.busy && !editorSavePending && !editorModelBusy && !app.busy
                        onClicked: submitCard()
                    }
                }
            }
        }
    }
    Sheet {
        id: postponeDialog
        objectName: "postponeDialog"
        title: "Postpone review"
        property string validation: ""
        onOpened: {
            validation = ""
            postponeDate.text = Qt.formatDate(new Date(Date.now() + 86400000), "yyyy-MM-dd")
            postponeDate.forceActiveFocus()
            postponeDate.selectAll()
        }
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                textFormat: Text.PlainText
                text: "Move this review to a later date. No grade will be recorded."
                color: Theme.inkMuted
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            TextField {
                id: postponeDate
                objectName: "postponeDate"
                Layout.fillWidth: true
                placeholderText: "YYYY-MM-DD"
                selectByMouse: true
                font.family: Theme.monoFont
            }
            ErrorBlock {
                message: postponeDialog.validation
                Layout.fillWidth: true
            }
        }
        footer: RowLayout {
            Item {
                Layout.fillWidth: true
            }
            AppButton {
                text: "Cancel"
                onClicked: postponeDialog.close()
            }
            AppButton {
                objectName: "postponeConfirm"
                text: "Postpone"
                primary: true
                onClicked: {
                    const value = postponeDate.text.trim()
                    const valid = /^\d{4}-\d{2}-\d{2}$/.test(value) && !isNaN(Date.parse(value)) && Qt.formatDate(new Date(value + "T12:00:00"), "yyyy-MM-dd") === value && value > Qt.formatDate(new Date(), "yyyy-MM-dd")
                    if (!valid) {
                        postponeDialog.validation = "POSTPONE_DATE: Enter a real date later than today, in YYYY-MM-DD format."
                        return
                    }
                    app.postponeCard(value)
                    postponeDialog.close()
                }
            }
        }
    }
    Sheet {
        id: rebindDialog
        objectName: "rebindDialog"
        title: "Change key binding"
        onOpened: {
            rebindSequence = ""
            rebindError = ""
            keyCapture.forceActiveFocus()
        }
        contentItem: ColumnLayout {
            spacing: 16
            Label {
                textFormat: Text.PlainText
                text: window.actionLabel(window.rebindAction)
                color: Theme.ink
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            Label {
                textFormat: Text.PlainText
                text: "Press a key combination, then save it. Escape closes this dialog."
                color: Theme.inkMuted
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            FocusScope {
                id: keyCapture
                objectName: "keyCapture"
                Layout.fillWidth: true
                Layout.preferredHeight: 70
                focus: true
                Rectangle {
                    anchors.fill: parent
                    radius: 4
                    color: Theme.canvas
                    border.width: keyCapture.activeFocus ? 2 : 1
                    border.color: keyCapture.activeFocus ? Theme.accent : Theme.rule
                }
                Label {
                    textFormat: Text.PlainText
                    anchors.centerIn: parent
                    text: window.rebindSequence || "Press keys"
                    font.family: Theme.monoFont
                    color: Theme.ink
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: keyCapture.forceActiveFocus()
                }
                Keys.onPressed: function (event) {
                    if (event.key === Qt.Key_Escape) {
                        rebindDialog.close()
                        event.accepted = true
                        return
                    }
                    const sequence = shortcuts.sequenceForKey(event.key, event.modifiers)
                    if (sequence) {
                        window.rebindSequence = sequence
                        window.rebindError = ""
                    }
                    event.accepted = true
                }
            }
            ErrorBlock {
                message: window.rebindError
                Layout.fillWidth: true
            }
        }
        footer: RowLayout {
            Item {
                Layout.fillWidth: true
            }
            AppButton {
                text: "Cancel"
                onClicked: rebindDialog.close()
            }
            AppButton {
                objectName: "saveBinding"
                text: "Save binding"
                primary: true
                enabled: !!window.rebindSequence
                onClicked: {
                    if (shortcuts.rebind(window.rebindAction, window.rebindSequence))
                        rebindDialog.close()
                    else {
                        window.rebindError = shortcuts.lastError
                        keyCapture.forceActiveFocus()
                    }
                }
            }
        }
    }
    Sheet {
        id: credentialDialog
        objectName: "credentialDialog"
        title: credentialTarget === "voice" ? "Groq API key" : credentialTarget === "ai" ? "Language model API key" : "Sync access token"
        onOpened: {
            credentialValue.text = ""
            credentialValue.forceActiveFocus()
        }
        onClosed: credentialValue.text = ""
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                textFormat: Text.PlainText
                text: "The credential is kept in the system keyring when available. It is never shown after saving."
                color: Theme.inkMuted
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            TextField {
                id: credentialValue
                objectName: "credentialValue"
                echoMode: TextInput.Password
                selectByMouse: true
                Layout.fillWidth: true
                placeholderText: "Paste credential"
            }
        }
        footer: RowLayout {
            Item {
                Layout.fillWidth: true
            }
            AppButton {
                text: "Cancel"
                onClicked: credentialDialog.close()
            }
            AppButton {
                text: "Save credential"
                primary: true
                enabled: credentialValue.text.trim().length > 0
                onClicked: {
                    switch (credentialTarget) {
                    case "voice":
                        voice.setApiKey(credentialValue.text.trim())
                        break
                    case "ai":
                        ai.setApiKey(credentialValue.text.trim())
                        break
                    case "sync":
                        sync.setToken(credentialValue.text.trim())
                        break
                    }
                    credentialDialog.close()
                }
            }
        }
    }
    Sheet {
        id: voiceConfigDialog
        objectName: "voiceConfigDialog"
        title: "Voice connection"
        onOpened: {
            sttProvider.currentIndex = voice.sttProvider === "groq" ? 1 : 0
            sttModel.text = voice.sttModel
            localModel.text = voice.modelPath
        }
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                textFormat: Text.PlainText
                text: "Speech recognition"
                color: Theme.inkMuted
            }
            ModelLocationPicker {
                id: sttProvider
                localHint: "Runs speech recognition on this machine using the configured local model."
                remoteHint: "Sends microphone audio to the configured cloud speech provider."
                Layout.fillWidth: true
                onActivated: currentIndex = index
            }
            Label {
                textFormat: Text.PlainText
                text: sttProvider.currentIndex === 1 ? "Model" : "Local model folder"
                color: Theme.inkMuted
            }
            TextField {
                id: sttModel
                visible: sttProvider.currentIndex === 1
                Layout.fillWidth: true
                selectByMouse: true
                placeholderText: "whisper-large-v3-turbo"
            }
            TextField {
                id: localModel
                visible: sttProvider.currentIndex === 0
                Layout.fillWidth: true
                selectByMouse: true
                placeholderText: "/path/to/vosk/model"
            }
            Label {
                textFormat: Text.PlainText
                text: "Speech output uses the selected speech engine. With Groq, microphone audio is sent to Groq while Voice Control is enabled."
                color: Theme.inkMuted
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
        }
        footer: RowLayout {
            Item {
                Layout.fillWidth: true
            }
            AppButton {
                text: "Cancel"
                onClicked: voiceConfigDialog.close()
            }
            AppButton {
                text: "Save connection"
                primary: true
                onClicked: {
                    voice.sttProvider = sttProvider.currentIndex === 1 ? "groq" : "local"
                    voice.sttModel = sttModel.text.trim()
                    voice.modelPath = localModel.text.trim()
                    voiceConfigDialog.close()
                }
            }
        }
    }
    Sheet {
        id: aiConfigDialog
        objectName: "aiConfigDialog"
        title: "Language model connection"
        onOpened: {
            aiEndpoint.text = ai.endpoint
            aiModel.text = ai.model
        }
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                textFormat: Text.PlainText
                text: "Chat completions endpoint"
                color: Theme.inkMuted
                Layout.fillWidth: true
                wrapMode: Text.Wrap
            }
            TextField {
                id: aiEndpoint
                objectName: "aiEndpoint"
                Layout.fillWidth: true
                selectByMouse: true
                placeholderText: "https://api.groq.com/openai/v1/chat/completions"
            }
            Label {
                textFormat: Text.PlainText
                text: "Model"
                color: Theme.inkMuted
            }
            TextField {
                id: aiModel
                objectName: "aiModel"
                Layout.fillWidth: true
                selectByMouse: true
                placeholderText: "llama-3.3-70b-versatile"
            }
        }
        footer: RowLayout {
            Item {
                Layout.fillWidth: true
            }
            AppButton {
                text: "Cancel"
                onClicked: aiConfigDialog.close()
            }
            AppButton {
                text: "Save connection"
                primary: true
                onClicked: {
                    ai.endpoint = aiEndpoint.text.trim()
                    ai.model = aiModel.text.trim()
                    aiConfigDialog.close()
                }
            }
        }
    }
    Sheet {
        id: syncConfigDialog
        objectName: "syncConfigDialog"
        title: "Sync connection"
        onOpened: syncEndpoint.text = sync.endpoint
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                textFormat: Text.PlainText
                text: "Server address"
                color: Theme.inkMuted
            }
            TextField {
                id: syncEndpoint
                objectName: "syncEndpoint"
                Layout.fillWidth: true
                selectByMouse: true
                placeholderText: "https://sync.example.com"
            }
            Label {
                textFormat: Text.PlainText
                text: sync.error || "Use a separate device token for the same collection."
                color: Theme.inkMuted
                Layout.fillWidth: true
                wrapMode: Text.Wrap
            }
        }
        footer: RowLayout {
            Item {
                Layout.fillWidth: true
            }
            AppButton {
                text: "Cancel"
                onClicked: syncConfigDialog.close()
            }
            AppButton {
                text: "Save connection"
                primary: true
                onClicked: {
                    if (sync.saveEndpoint(syncEndpoint.text.trim())) syncConfigDialog.close()
                }
            }
        }
    }
    Sheet {
        id: aiDialog
        objectName: "aiDialog"
        title: "Remaining cards"
        width: Math.min(760, window.width - 2 * window.gutter)
        height: Math.min(650, window.height - 40)
        onClosed: if (ai.busy)
            ai.cancel()
        contentItem: ColumnLayout {
            spacing: 14
            Label {
                textFormat: Text.PlainText
                text: ai.provider === "local" ? "Summarize the cards remaining in this queue on this device using " + ai.localModelLabel + "."
                    : "Generate a summary of the cards still in this queue. Their question prompts will be sent to " + ai.endpoint + " using " + ai.model + "."
                color: Theme.inkMuted
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            Label {
                textFormat: Text.PlainText
                visible: ai.summary.length > 0 && window.summarizedQueue !== window.currentQueue
                text: "This result is from an earlier queue. Generate again to summarize the cards remaining now."
                color: Theme.warning
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            ModelCacheControl { operation: ai; Layout.fillWidth: true }
            ErrorBlock {
                message: ai.error
                details: ai.errorDetail
                Layout.fillWidth: true
            }
            BusyIndicator {
                running: ai.busy
                visible: running
                Layout.alignment: Qt.AlignHCenter
            }
            ScrollView {
                objectName: "summaryScroll"
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: availableWidth
                MarkdownPane {
                    width: parent.width
                    markdown: ai.summary
                    mediaRoot: media.rootPath
                    baseFontSize: 18
                }
            }
            Label {
                textFormat: Text.PlainText
                visible: ai.summary.length > 0
                text: ai.status
                color: Theme.inkMuted
                wrapMode: Text.Wrap
                Layout.fillWidth: true
                font.pixelSize: 11
            }
        }
        footer: RowLayout {
            Item {
                Layout.fillWidth: true
            }
            AppButton {
                text: ai.busy ? "Cancel request" : "Close"
                onClicked: {
                    if (ai.busy)
                        ai.cancel()
                    aiDialog.close()
                }
            }
            AppButton {
                objectName: "generateSummary"
                text: "Generate summary"
                primary: true
                enabled: !ai.busy && app.reviewing && app.queueCount > 0
                onClicked: {
                    window.summarizedQueue = window.currentQueue
                    ai.summarizeRemaining()
                }
            }
        }
    }
    Sheet {
        id: cacheWarningDialog
        objectName: "modelCacheWarningDialog"
        title: "Model response cache warning"
        height: Math.min(500, window.height - 2 * window.gutter)
        standardButtons: Dialog.Close
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onClosed: ai.acknowledgeCacheError()
        contentItem: ScrollView {
            id: cacheNoticeViewport
            contentWidth: availableWidth
            clip: true
            ModelCacheNotice {
                service: ai
                width: cacheNoticeViewport.availableWidth
                acknowledgeOnDismiss: false
                onDismissRequested: cacheWarningDialog.close()
            }
        }
    }
    Sheet {
        id: errorDialog
        objectName: "errorDialog"
        onClosed: Qt.callLater(window.reportLoggingError)
        title: "Action could not complete"
        height: Math.min(430, window.height - 2 * window.gutter)
        standardButtons: Dialog.Close
        header: Item {
            implicitHeight: errorHeaderRow.implicitHeight + 16
            RowLayout {
                id: errorHeaderRow
                anchors.fill: parent
                anchors.leftMargin: window.width < 600 ? 14 : 20
                anchors.rightMargin: window.width < 600 ? 14 : 20
                anchors.topMargin: 8
                anchors.bottomMargin: 8
                spacing: 12
                Label {
                    text: errorDialog.title
                    color: Theme.ink
                    font.family: Theme.uiFont
                    font.pixelSize: 17
                    font.bold: true
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                }
                ErrorCopyButton {
                    objectName: "copyError"
                    report: globalErrorBody.copyReport
                    Layout.maximumWidth: errorHeaderRow.width
                }
            }
        }
        contentItem: ScrollView {
            clip: true
            contentWidth: availableWidth
            ErrorBlock {
                id: globalErrorBody
                dismissible: false
                width: parent.width
                code: globalErrorCode
                message: globalErrorMessage
                details: globalErrorDetails
                showCopyAction: false
            }
        }
    }
    DeckCheckpointDialog {
        id: checkpointDialog
        ui: window
    }
    function openDeckCheckpoint(deckId, restore) {
        checkpointDialog.openFor(deckId, restore)
    }
    GenerateCardDialog {
        id: generateCardDialog
        ui: window
    }
    AtomicizeDialog {
        id: atomicDialog
        ui: window
    }
    CardCheckDialog {
        id: cardCheckDialog
        ui: window
        onReportAvailable: (key, mode, front, back, kind, report) => window.retainCheckReport(key, mode, front, back, kind, report)
    }
    DeckCheckDialog {
        id: deckCheckDialog
        ui: window
    }
    TagAssistantDialog {
        id: tagAssistantDialog
        ui: window
    }
    Connections {
        target: deckChecker
        function onChanged() {
            if (deckChecker.busy && deckChecker.completed === 0) {
                window.retainedDeckCheckRows = []
                window.retainedDeckCheckMode = deckChecker.mode
            }
            if (deckChecker.results.length > 0) {
                window.retainedDeckCheckRows = deckChecker.results
                window.retainedDeckCheckMode = deckChecker.mode
            }
        }
        function onCardChecked(snapshot, mode, report) {
            if (report.verdict === "no_issues" && !window.retainedCheckReports["card:" + snapshot.id]?.[mode]) return
            window.retainCheckReport("card:" + snapshot.id, mode, snapshot.front || "", snapshot.back || "", snapshot.kind || "basic", report)
        }
    }
    function openDeckTags(deckId) {
        if (!tagAssistant.busy) tagAssistantDialog.openFor(deckId, "")
    }
    function openCardTags(cardId) {
        const card = cardById(cardId)
        if (card.id && !tagAssistant.busy) tagAssistantDialog.openFor(card.deckId, cardId)
    }
    function openDeckCheck(deckId, mode) {
        if (!cardChecker.busy && !deckChecker.busy) deckCheckDialog.openFor(deckId, mode)
    }
    function showDeckCheckFollowUp(deckId, mode) {
        page = 1
        library.showDeck(deckId, true)
        cardSearchText = ""
        library.cardScope = "subdecks"
        library.clearFilters()
        library.filterTags = ["check-" + mode]
    }
    function openCardChat(cardId) {
        const card = cardById(cardId)
        const recovering = cardChat.dirty && cardChat.cardId === cardId
        if (cardChat.dirty && !recovering) {
            showError("CARD_CHAT_UNSAVED", "Save or discard the unsaved chat changes before opening another card's chat.", "Click Unsaved chat in the top bar, then use Retry saving or Discard unsaved changes.")
            return
        }
        if (!recovering && (!card.id || (card.loadError && card.loadError.code))) return
        if (cardPreviewDialog.visible) cardPreviewDialog.close()
        selectedCardId = cardId
        detailOpen = true
        detailDialog.openFor(cardId)
        detailDialog.showChat()
    }
    function hasCheckFollowUp(card) {
        return String(card.tags || "").split(",").some(tag => {
            const value = tag.trim()
            return value === "check-correctness" || value === "check-completeness"
        })
    }
    function dismissCheckFollowUp(cardId) {
        if (!app.busy) app.dismissCheckFollowUp(cardId)
    }
    function openCardCheck(mode, front, back, kind, saved = false, cardId = "", origin = {}) {
        if (deckChecker.busy || deckCheckDialog.visible || tagAssistantDialog.visible) return
        const draft = cardDialog.visible ? window.currentCardDraft() : ({})
        const key = cardId ? "card:" + cardId
            : cardDialog.visible && draft.front === front && draft.back === back && draft.kind === kind ? window.editorCheckKey : ""
        cardCheckDialog.openFor(mode, front, back, kind, saved, cardId, key, origin)
    }
    Sheet {
        id: resetDialog
        objectName: "resetReviewDialog"
        property string target: "deck"
        property string targetId: ""
        property string targetName: ""
        property bool submitted: false
        property bool resumeOnCancel: false
        title: "Reset " + target
        implicitHeight: 300
        onClosed: if (!submitted && resumeOnCancel && app.reviewing && app.paused)
            app.resumeReview()
        contentItem: ScrollView {
            clip: true
            contentWidth: availableWidth
            Label {
                width: parent.width
                textFormat: Text.PlainText
                text: "Return \"" + resetDialog.targetName + "\" to new and due now? "
                    + (resetDialog.target === "deck" ? "This includes every card in its subdecks. " : "This includes all reverse and cloze variants. ")
                    + "Difficulty, intervals and review counts will be reset. Card content and past history remain. Any active review will end."
                color: Theme.ink
                wrapMode: Text.Wrap
            }
        }
        footer: RowLayout {
            Item { Layout.fillWidth: true }
            AppButton {
                text: "Cancel"
                onClicked: resetDialog.close()
            }
            AppButton {
                text: "Reset " + resetDialog.target
                primary: true
                enabled: !app.busy
                onClicked: {
                    resetDialog.submitted = true
                    if (resetDialog.target === "deck")
                        app.resetDeck(resetDialog.targetId)
                    else
                        app.resetCard(resetDialog.targetId)
                    resetDialog.close()
                }
            }
        }
    }
    Sheet {
        id: deleteDialog
        objectName: "deleteDialog"
        title: "Delete " + deleteTarget
        implicitHeight: 280
        height: Math.min(implicitHeight, window.height - 2 * window.gutter)
        contentItem: ScrollView {
            clip: true
            contentWidth: availableWidth
            Label {
                textFormat: Text.PlainText
                width: parent.width
                text: "Delete \"" + deleteName + "\"" + (deleteTarget === "deck" ? " and all its cards" + (deleteDescendantCount ? " and " + deleteDescendantCount + " child decks" : "") : "") + "? Completed review records will remain in history."
                color: Theme.ink
                wrapMode: Text.Wrap
            }
        }
        footer: RowLayout {
            Item {
                Layout.fillWidth: true
            }
            AppButton {
                text: "Cancel"
                onClicked: deleteDialog.close()
            }
            AppButton {
                text: "Delete " + deleteTarget
                primary: true
                fill: Theme.destructiveFill
                foreground: Theme.destructiveInk
                outline: Theme.error
                focusOutline: Theme.error
                enabled: !app.busy
                onClicked: {
                    if (deleteTarget === "deck")
                        app.deleteDeck(deleteId)
                    else
                        app.deleteCard(deleteId)
                    deleteDialog.close()
                    if (deleteTarget === "card") {
                        selectedCardId = ""
                        detailOpen = false
                    }
                }
            }
        }
    }
    DeckHeatmapDialog {
        id: deckHeatmapDialog
        ui: window
    }
    StudyGuidanceDialog {
        id: studyGuidanceDialog
        ui: window
        property bool resumeOnClose: false
        property bool resumePending: false
        property string pausedVariantId: ""
        function resumeIfReady() {
            if (!resumePending || app.busy || visible)
                return
            resumePending = false
            if (window.page === 0 && app.reviewing && app.paused
                && app.currentCard.variantId === pausedVariantId)
                app.resumeReview()
        }
        onClosed: {
            studyAssistant.cancel()
            resumePending = resumeOnClose
            resumeOnClose = false
            resumeIfReady()
        }
        Connections {
            target: app
            function onBusyChanged() { studyGuidanceDialog.resumeIfReady() }
        }
    }
    CardPreviewDialog {
        id: cardPreviewDialog
        ui: window
    }
    StartupReviewDialog {
        id: startupReviewDialog
        ui: window
    }
    CardDetailDialog {
        id: detailDialog
        objectName: "cardDetailDialog"
        ui: window
    }
    CardNarrationDialog {
        id: narrationDialog
        objectName: "cardNarrationDialog"
        ui: window
        narration: window.cardNarrationController
    }
    MoveCardDialog {
        id: moveCardDialog
        ui: window
    }
    FileDialog {
        id: imageDialog
        objectName: "imageDialog"
        title: "Insert image"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Images (*.png *.jpg *.jpeg *.gif *.webp)"]
        onAccepted: media.importImage(selectedFile, "image")
    }
    FileDialog {
        id: exportDialog
        objectName: "exportDialog"
        title: "Export collection"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: ["BetterFlash collection (*.json)"]
        onAccepted: app.exportCollection(localPath(selectedFile))
    }
    FileDialog {
        id: importDialog
        objectName: "importDialog"
        title: "Import collection"
        fileMode: FileDialog.OpenFile
        nameFilters: ["BetterFlash collection (*.json)"]
        onAccepted: app.importCollection(localPath(selectedFile))
    }
    Connections {
        target: media
        function onImageImported(markdown) {
            if (!cardDialog.visible || window.imageSession !== window.editorSession)
                return
            const at = Math.min(window.imageCursor, editorSource.length)
            editorSource.insert(at, "\n" + markdown + "\n")
            editorSource.cursorPosition = at + markdown.length + 2
            window.imageSession = -1
            editorSource.forceActiveFocus()
        }
    }
    Connections {
        target: cardGenerator
        function onGenerated() {
            if (!cardDialog.visible || !window.editingGeneratedCard || !window.refinementPending)
                return
            const draft = cardGenerator.draft
            window.editorDraftLocalOnly = window.editorDraftLocalOnly || !!draft.localOnly
            editorSource.text = draft.front + (draft.back ? "\n\n---\n\n" + draft.back : "")
            cardKind.currentIndex = draft.kind === "cloze" ? 1 : 0
            cardInverted = draft.kind === "reverse"
            refinementInstructions.text = ""
            window.refinementPending = false
            window.localCardError = ""
            window.focusEditorSource()
        }
    }
    Connections {
        target: app
        function onCollectionLoadedChanged() {
            Qt.callLater(window.requestStartupReviewWhenReady)
        }
        function onStartupReviewCardChanged() {
            Qt.callLater(window.maybeOfferStartupReview)
        }
        function onBusyChanged() {
            if (!app.busy) {
                Qt.callLater(window.requestStartupReviewWhenReady)
                Qt.callLater(window.maybeOfferStartupReview)
            }
        }
        function onReviewingChanged() {
            if (app.reviewing && !app.startupReviewActive)
                window.page = 0
        }
        function onDecksChanged() {
            if (window.pendingDeckName) {
                const created = app.decks.find(deck => deck.name === window.pendingDeckName && window.knownDeckIds.indexOf(deck.id) < 0)
                if (created) {
                    window.pendingDeckName = ""
                    window.setDeck(created.id)
                    return
                }
            }
            if (!window.deckSelectionRestored) {
                window.deckSelectionRestored = true
                const saved = window.deckById(preferences.selectedDeckId)
                app.selectedDeckId = preferences.libraryAllDecks ? "" : saved.id || (app.decks.length ? app.decks[0].id : "")
            } else if (app.selectedDeckId && !window.deckById(app.selectedDeckId).id) {
                app.selectedDeckId = ""
            }
        }
        function onSelectedDeckIdChanged() {
            window.abandonStartupReviewOffer()
            preferences.selectedDeckId = app.selectedDeckId
            if (window.deckSelectionRestored)
                preferences.libraryAllDecks = !app.selectedDeckId
        }
        function onCardsChanged() {
            if (window.selectedCardId && !window.cardById(window.selectedCardId).id) {
                window.selectedCardId = ""
                window.detailOpen = false
            }
        }
        function onCardSaved(cardId, requestId, success) {
            window.finishEditorSave(cardId, requestId, success)
        }
        function onHistoryNavigationRequested(context) {
            const detailCardId = detailDialog.visible && window.cardById(detailDialog.cardId).id
                ? detailDialog.cardId : ""
            if (context.page !== undefined)
                window.page = context.page
            if (detailCardId) {
                window.selectedCardId = detailCardId
                window.detailOpen = true
            } else if (context.card !== undefined) {
                window.selectedCardId = window.cardById(context.card).id ? context.card : ""
                window.detailOpen = !!context.detail && !!window.selectedCardId
            }
            if (context.search !== undefined)
                window.cardSearchText = context.search
            if (context.libraryY !== undefined) {
                window.libraryScrollY = context.libraryY
                Qt.callLater(function () { library.restoreScroll(window.libraryScrollY) })
            }
        }
        function onLastErrorChanged() {
            if (app.lastError.message) {
                window.pendingDeckName = ""
                window.showError(app.lastError.code || "APP_ERROR", app.lastError.message, app.lastError.detail || app.lastError.details || "")
            }
        }
    }
    Connections {
        target: voice
        function onErrorOccurred(code, message) {
            window.showError(code, message, "")
        }
    }
    Connections {
        target: textFocusDismissal
        function onPlainSpacePressed() {
            if (!app.reviewing || app.paused || app.busy || app.answerRevealed || !app.currentCard.id)
                return
            if (app.startupReviewActive ? startupReviewDialog.canRevealWithSpace : window.page === 0 && !window.modalOpen)
                app.revealAnswer()
        }
    }
    Instantiator {
        model: window.shortcutCommands.filter(c => c.action.indexOf("editor") !== 0 && c.action !== "saveCard").map(c => c.action)
        delegate: Shortcut {
            required property string modelData
            readonly property bool historyShortcut: modelData === "undo" || modelData === "redo" || modelData === "redoAlternate"
            sequence: shortcuts.bindings[modelData] || ""
            context: Qt.WindowShortcut
            autoRepeat: modelData !== "microphone" && modelData !== "pause" && modelData !== "editReviewCard" && !historyShortcut
            enabled: window.shortcutAllowed(modelData) && (!historyShortcut || !detailDialog.visible)
            onActivated: window.runAction(modelData)
        }
    }

    function openDeckHeatmap(id) {
        if (id && deckById(id).id)
            deckHeatmapDialog.openForDeck(id)
    }
    function openPostpone() {
        postponeDialog.open()
    }
    function openGenerateSimilar(cardId) {
        if (!app.busy && cardId)
            generateCardDialog.openFor(cardId)
    }
    function openGenerateNewCard(deckId) {
        if (!app.busy && !cardGenerator.busy && deckById(deckId).id)
            generateCardDialog.openForDeck(deckId)
    }
    function editGeneratedCard(draft) {
        if (detailDialog.visible)
            detailDialog.close()
        generatedCardDraft = draft
        openCardEditor("")
    }
    function openStudyGuidance(cardId, variantId) {
        if (app.busy || !cardId)
            return
        studyGuidanceDialog.resumePending = false
        studyGuidanceDialog.resumeOnClose = page === 0 && app.reviewing && !app.paused
        studyGuidanceDialog.pausedVariantId = app.currentCard.variantId || ""
        if (studyGuidanceDialog.resumeOnClose)
            app.pauseReview()
        studyGuidanceDialog.showCard(cardId, variantId || "")
    }
    function openSummary() {
        aiDialog.open()
    }
    function openAtomicize(cardId) {
        if (detailDialog.visible)
            detailDialog.close()
        atomicDialog.openFor(cardId || selectedCardId)
    }
    function openLanguageModelSettings() {
        page = 3
        settings.section = 3
    }
    function openDeckPicker() {
        deckPicker.open()
    }
    function openAllHistory() {
        page = 2
    }
    function openRebind(action) {
        rebindAction = action
        rebindDialog.open()
    }
    function openVoiceConfig() {
        page = 3
        settings.section = 2
    }
    function openAiConfig() {
        openLanguageModelSettings()
    }
    function openSyncConfig() {
        page = 3
        settings.section = 4
    }
    function openConflictReview(entity, id) {
        settings.openConflictReview(entity || "", id || "")
    }
    function openSyncConnectionDialog() {
        syncConfigDialog.open()
    }
    function exportData(destination) {
        const path = typeof destination === "string" ? destination.trim() : ""
        if (path.length) {
            app.exportCollection(path)
        } else {
            exportDialog.open()
        }
    }
    function importData() {
        importDialog.open()
    }
    function settingsSection() {
        return preferences.settingsSection
    }
    function setSettingsSection(index) {
        preferences.settingsSection = index
    }
    function detailWidth() {
        return preferences.detailWidth
    }
    function setDetailWidth(value) {
        preferences.detailWidth = Math.round(Math.max(260, Math.min(650, value)))
    }
    function openSelectedDetail() {
        if (selectedCardId) {
            detailOpen = true
            detailDialog.openFor(selectedCardId)
        }
    }
}
