pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtCore
import "DeckStudyData.js" as Study

Item {
    id: overview
    required property var ui
    readonly property bool descriptionEditing: details.descriptionEditing
    readonly property var decks: Study.fromCollection(app.decks, app.cards, app.history)
    readonly property var selectedDeck: decks.find(d => d.id === app.selectedDeckId) || ({})
    readonly property bool phone: Theme.phonePlatform || ui.compactLayout
    readonly property bool narrow: phone || width < 720
    property bool phoneDetailsOpen: false
    function setDetailsOpen(open) {
        if (phone) phoneDetailsOpen = open
        else preferences.detailsOpen = open
    }
    readonly property bool paneOpen: !!selectedDeck.id && (phone ? phoneDetailsOpen : preferences.detailsOpen)
    readonly property var scopeIds: {
        const ids = [app.selectedDeckId];
        for (let i = 0; i < ids.length; ++i)
            app.decks.filter(d => d.parentId === ids[i] && ids.indexOf(d.id) < 0).forEach(d => ids.push(d.id));
        return ids;
    }
    readonly property string summaryKey: Qt.md5(JSON.stringify([
        app.selectedDeckId, ai.provider, ai.resolvedProfile, ai.endpoint, ai.model,
        app.decks.filter(d => scopeIds.indexOf(d.id) >= 0).map(d => [d.id, d.name]),
        app.cards.filter(c => scopeIds.indexOf(c.deckId) >= 0)
    ]))
    readonly property bool canSummarize: visible && paneOpen && !app.reviewing && !app.busy
        && !ui.modalOpen && !descriptionEditing && (selectedDeck.due || 0) > 0
    property var summaryCache: ({})
    property string pendingSummaryKey: ""
    property string pendingSummaryDeck: ""
    readonly property var summaryResult: summaryCache[summaryKey] || ({})
    property string savingDescriptionId: ""
    property string savingDescription: ""
    property Settings preferences: Settings {
        category: "deckOverview"
        property bool detailsOpen: true
        property real paneWidth: 360
    }
    onSummaryKeyChanged: cancelOwnedSummary()
    onCanSummarizeChanged: if (!canSummarize) cancelOwnedSummary()
    onVisibleChanged: if (!visible && graphDeckMenu) graphDeckMenu.close()

    function cancelOwnedSummary() {
        if (!pendingSummaryKey) return;
        const ownedDeck = pendingSummaryDeck;
        pendingSummaryKey = "";
        pendingSummaryDeck = "";
        if (ai.busy && ai.summaryDeckId === ownedDeck) ai.cancel();
    }
    function generateSummary() {
        if (!canSummarize || ai.busy || !app.selectedDeckId)
            return;
        const cache = Object.assign({}, summaryCache);
        delete cache[summaryKey];
        summaryCache = cache;
        pendingSummaryKey = summaryKey;
        pendingSummaryDeck = app.selectedDeckId;
        ai.summarizeDeck(app.selectedDeckId);
    }
    function saveDescription(id, text) {
        if (app.busy) return;
        const deck = app.decks.find(d => d.id === id);
        if (!deck) {
            ui.showError("DECK_NOT_FOUND", "This deck no longer exists. Choose another deck.", "");
            return;
        }
        savingDescriptionId = id;
        savingDescription = text;
        app.updateDeck(id, deck.name, text, deck.parentId || "");
    }
    function finishDescriptionSave() {
        if (app.busy || !savingDescriptionId) return;
        const deck = app.decks.find(d => d.id === savingDescriptionId);
        if (!app.lastError.code && deck && deck.description === savingDescription)
            details.descriptionSaveSucceeded(savingDescriptionId, savingDescription);
        savingDescriptionId = "";
        savingDescription = "";
    }
    function openGraphDeckMenu(deckId, menuPoint) {
        if (!deckId || !Overlay.overlay)
            return;
        graphDeckMenu.deckId = deckId;
        const overlayPoint = graph.mapToItem(Overlay.overlay, menuPoint.x, menuPoint.y);
        graphDeckMenu.x = overlayPoint.x;
        graphDeckMenu.y = overlayPoint.y;
        graphDeckMenu.open();
    }
    StudyActivityModel {
        id: deckActivity
        deckId: app.selectedDeckId
        active: overview.visible && overview.paneOpen
    }
    Connections {
        target: ai
        function onChanged() {
            if (!ai.busy && overview.pendingSummaryKey) {
                if (ai.summaryDeckId === overview.pendingSummaryDeck && (ai.summary || ai.error)) {
                    const cache = Object.assign({}, overview.summaryCache);
                    cache[overview.pendingSummaryKey] = {text: ai.summary, error: ai.error, errorDetail: ai.errorDetail, status: ai.status};
                    const keys = Object.keys(cache);
                    keys.slice(0, Math.max(0, keys.length - 12)).forEach(key => delete cache[key]);
                    overview.summaryCache = cache;
                }
                overview.pendingSummaryKey = "";
                overview.pendingSummaryDeck = "";
            }
        }
        function onKeyChanged() {
            overview.cancelOwnedSummary();
            overview.summaryCache = ({});
        }
    }
    Connections {
        target: app
        function onSelectedDeckIdChanged() {
            if (overview.phone) {
                overview.phoneDetailsOpen = false
            } else {
                overview.preferences.detailsOpen = true
                graph.revealSelection()
            }
        }
        function onBusyChanged() { Qt.callLater(overview.finishDescriptionSave); }
    }
    GridLayout {
        anchors.fill: parent
        columns: overview.narrow ? 1 : 3
        columnSpacing: 0
        rowSpacing: 0
        RowLayout {
            visible: !overview.phone
            Layout.row: 0
            Layout.column: 0
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 18
            Layout.preferredHeight: 54
            AppButton {
                text: "New root deck"
                primary: app.decks.length === 0
                enabled: !app.busy
                hint: "Create a top-level deck"
                onClicked: overview.ui.openDeckEditor("", "")
            }
            GlyphButton {
                id: desktopActions
                visible: !overview.phone
                glyph: "more"
                hint: "Selected deck actions"
                enabled: !!overview.selectedDeck.id && !app.busy
                onClicked: deckMenu.open()
                AppMenu {
                    id: deckMenu
                    objectName: "reviewDetailMenu"
                    parent: overview.phone ? details.actionsButton : desktopActions
                    y: parent.height
                    AppMenuItem { glyph: "folder"
                        text: "New child deck"
                        onTriggered: overview.ui.openDeckEditor("", app.selectedDeckId)
                    }
                    AppMenuItem { glyph: "edit"
                        text: "Edit deck"
                        onTriggered: overview.ui.openDeckEditor(app.selectedDeckId)
                    }
                    AppMenuItem { glyph: "plus"
                        text: "Add card"
                        onTriggered: overview.ui.openCardEditor("")
                    }
                    AppMenuItem { glyph: "calendar-page"
                        text: "Heatmap"
                        onTriggered: overview.ui.openDeckHeatmap(app.selectedDeckId)
                    }
                    AppMenuItem { glyph: "empty-box"
                        text: "Reset deck"
                        visible: app.developmentToolsEnabled
                        height: visible ? implicitHeight : 0
                        onTriggered: overview.ui.confirmReset("deck", app.selectedDeckId, overview.selectedDeck.name)
                    }
                }
            }
            Item { Layout.fillWidth: true }
        }
        DeckHierarchyStudy {
            id: graph
            objectName: "reviewDeckTree"
            compact: overview.phone
            visible: app.decks.length > 0 && (!overview.narrow || !overview.paneOpen)
            Layout.row: 1
            Layout.column: 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumWidth: 0
            variant: 1
            decks: overview.decks
            selectedId: app.selectedDeckId
            detailsVisible: overview.paneOpen
            interactionBusy: app.busy || app.reviewing
            onDeckSelected: id => {
                overview.ui.setDeck(id, true);
                overview.setDetailsOpen(true)
            }
            onReviewRequested: id => {
                overview.cancelOwnedSummary();
                if (!graph.interactionBusy && id) {
                    overview.ui.setDeck(id, true);
                    app.startReview(id);
                }
            }
            onContextMenuRequested: (id, menuPoint) => overview.openGraphDeckMenu(id, menuPoint)
            onShowDetailsRequested: overview.setDetailsOpen(true)
        }
        DeckActionsMenu {
            id: graphDeckMenu
            objectName: "reviewDeckMenu"
            parent: Overlay.overlay
            ui: overview.ui
            deckId: ""
            onBeforeAction: { overview.cancelOwnedSummary(); graphDeckMenu.close() }
        }
        Item {
            id: resizeHandle
            visible: overview.paneOpen && !overview.narrow
            Layout.row: 0
            Layout.column: 1
            Layout.rowSpan: 2
            Layout.preferredWidth: 10
            Layout.fillHeight: true
            activeFocusOnTab: true
            Accessible.name: "Resize deck details. Use Left or Right; Home restores the default width."
            Keys.onLeftPressed: overview.preferences.paneWidth = Math.min(overview.width * 0.48, details.width + 24)
            Keys.onRightPressed: overview.preferences.paneWidth = Math.max(300, details.width - 24)
            Keys.onPressed: event => {
                if (event.key === Qt.Key_Home) { overview.preferences.paneWidth = 360; event.accepted = true; }
            }
            Rectangle {
                anchors.centerIn: parent
                width: 2
                height: 44
                color: resizeHandle.activeFocus ? Theme.accent : Theme.rule
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.SizeHorCursor
                property real pressX: 0
                property real pressWidth: 0
                onPressed: mouse => {
                    resizeHandle.forceActiveFocus();
                    pressX = mapToItem(overview, mouse.x, mouse.y).x;
                    pressWidth = details.width;
                }
                onPositionChanged: mouse => {
                    if (pressed)
                        overview.preferences.paneWidth = Math.max(300, Math.min(overview.width * 0.48,
                            pressWidth - (mapToItem(overview, mouse.x, mouse.y).x - pressX)));
                }
            }
        }
        DeckStudyDetails {
            id: details
            objectName: "reviewDeckDetails"
            showActions: overview.phone
            onActionsRequested: deckMenu.open()
            visible: overview.paneOpen
            Layout.row: overview.narrow ? 1 : 0
            Layout.column: overview.narrow ? 0 : 2
            Layout.rowSpan: overview.narrow ? 1 : 2
            Layout.fillWidth: overview.narrow
            Layout.preferredWidth: overview.narrow ? overview.width : Math.max(300, Math.min(overview.preferences.paneWidth, overview.width * 0.48))
            Layout.fillHeight: true
            deck: overview.selectedDeck
            mediaRoot: media.rootPath
            heatmapAvailable: true
            activityAnalytics: deckActivity.analytics
            activityLoading: deckActivity.loading
            activityError: deckActivity.error
            onHeatmapRequested: id => overview.ui.openDeckHeatmap(id)
            onActivityRetryRequested: deckActivity.reload()
            busy: app.busy
            actionText: (overview.selectedDeck.total || 0) === 0 ? "Add card" : "Start review"
            reviewOrderAvailable: (overview.selectedDeck.total || 0) > 0
            reviewOrderValue: app.reviewOrder
            onReviewOrderChosen: value => app.reviewOrder = value
            actionEnabled: !!overview.selectedDeck.id && ((overview.selectedDeck.total || 0) === 0 || (overview.selectedDeck.due || 0) > 0)
            saveExternally: true
            summaryText: overview.summaryResult.text || ""
            summaryCaption: "Deck summary"
            summaryOperation: ai
            summaryBusy: overview.pendingSummaryKey === overview.summaryKey
                && (ai.busy || ai.provider === "local" && ai.localDownloading)
            summaryError: overview.summaryResult.error || (ai.provider === "local" ? ai.localError : "")
            summaryErrorDetail: overview.summaryResult.errorDetail || (ai.provider === "local" ? ai.localErrorDetail : "")
            summaryRetryVisible: overview.canSummarize
            summaryRetryText: overview.summaryResult.text ? "Regenerate summary" : "Generate summary"
            onSummaryRetryRequested: overview.generateSummary()
            onDescriptionSaved: (id, text) => overview.saveDescription(id, text)
            onCollapseRequested: overview.setDetailsOpen(false)
            onReviewRequested: id => {
                overview.cancelOwnedSummary();
                if ((overview.selectedDeck.total || 0) === 0)
                    overview.ui.openCardEditor("");
                else
                    app.startReview(id);
            }
        }
        Label {
            visible: app.decks.length === 0
            Layout.row: 1
            Layout.column: 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: 24
            text: app.busy ? "Loading decks..." : overview.phone ? "Create a deck in Library to begin."
                : "Your deck trees will appear here. Create a deck to begin."
            color: Theme.inkMuted
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            wrapMode: Text.Wrap
        }
    }
}
