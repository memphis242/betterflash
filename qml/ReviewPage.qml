import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQml
import QtCore
import "ReviewPresentation.js" as ReviewPresentation

Item {
    id: page
    readonly property bool choosingParts: reviewCardPanel.choosingParts
    readonly property bool compactGrading: choosingParts && (width < 620 || height < 660)
    function openPartial() { reviewCardPanel.openPartial() }
    function releasePauseFocus() {
        if (reviewPause.activeFocus) page.forceActiveFocus()
    }
    required property var ui
    readonly property bool hasCard: !!app.currentCard.id
    readonly property bool phoneDetailsOpen: deckOverview.visible && deckOverview.phone && deckOverview.paneOpen
    function closePhoneDetails() { deckOverview.setDetailsOpen(false) }
    readonly property bool correctionDialogVisible: gradeCorrectionDialog.visible
    readonly property bool previewHasFocus: reviewQueuePreviewList.activeFocus
    readonly property bool timelineScrollHasFocus: reviewQueueScrollBar.activeFocus
    readonly property bool reviewUtilityHasFocus: returnToActive.activeFocus || deferUtility.activeFocus || postponeUtility.activeFocus || voiceUtility.activeFocus || reviewPause.activeFocus || reviewEnd.activeFocus
    property var voiceCorrectionCacheInfo: ({})
    function refreshVoiceCorrectionCacheInfo() {
        voiceCorrectionCacheInfo = typeof ai.operationCacheInfo === "function"
            ? ai.operationCacheInfo(voice.transcriptCorrector) : ({})
    }
    Component.onCompleted: refreshVoiceCorrectionCacheInfo()
    Connections {
        target: ai
        function onCacheChanged() { page.refreshVoiceCorrectionCacheInfo() }
    }
    readonly property bool compact: width < 600
    readonly property bool queueCollapsed: compact ? preferences.phoneQueueCollapsed : preferences.reviewQueueCollapsed
    function setQueueCollapsed(collapsed) {
        if (compact) preferences.phoneQueueCollapsed = collapsed
        else preferences.reviewQueueCollapsed = collapsed
    }
    property Settings preferences: Settings {
        category: "review"
        property bool reviewQueueCollapsed: false
        property bool phoneQueueCollapsed: true
    }
    readonly property var reviewCards: app.reviewCards
    readonly property int conflictedCardCount: app.cards.filter(card => !!card.syncConflict).length
    readonly property var weakness: app.currentCard.weakness || ({})
    readonly property bool weakCard: !!weakness.assessed && Number(weakness.score) >= 25
    function cardTags(card) { return ReviewPresentation.cardTags(card); }
    function cardGrade(card) { return ReviewPresentation.cardGrade(card); }
    function reviewSnippet(variant) {
        const prefix = "Ask the question that this answers based on deck context: \n\n";
        let question = variant.question || (variant.kind === "cloze" ? "" : variant.front || "");
        if (variant.variantKey === "reverse" && question.indexOf(prefix) === 0)
            question = question.slice(prefix.length);
        return ui.compactText(question) || "Image question";
    }
    function gradeColor(grade) { return ReviewPresentation.gradeColor(grade, Theme); }
    function gradeHoverColor(grade) {
        return Theme.recallHoverFill(grade)
    }
    function gradeMark(grade) {
        switch (grade) {
        case 0:
            return "M";
        case 1:
            return "P";
        case 2:
            return "H";
        case 3:
            return "G";
        case 4:
            return "E";
        default:
            return "";
        }
    }
    function gradeName(grade) {
        switch (grade) {
        case 0:
            return "Missed";
        case 1:
            return "Partial";
        case 2:
            return "Hard";
        case 3:
            return "Good";
        case 4:
            return "Easy";
        default:
            return "";
        }
    }
    function formatElapsed(seconds) { return ReviewPresentation.formatElapsed(seconds); }
    function reviewTimelineItem(index) {
        const cards = page.reviewCards || [];
        const card = cards[index];
        if (!card)
            return {
                kind: "empty",
                index: index
            };
        const grade = page.cardGrade(card);
        const current = card.variantId === app.currentCard.variantId;
        return {
            kind: current ? "current" : grade >= 0 ? "previous" : "upcoming",
            card: card,
            grade: grade,
            pendingIndex: index,
            upcomingIndex: index,
            index: index
        };
    }
    function recallLabel(fraction, points) { return ReviewPresentation.recallLabel(fraction, points); }
    function ratingDescription(grade, fraction) {
        return gradeName(Number(grade)) + (Number(grade) === 1 ? " (" + recallLabel(fraction, app.currentCard.pointCount) + ")" : "");
    }
    property string scrollVariantId: ""
    Connections {
        target: app
        function onPausedChanged() {
            if (app.reviewing && !app.paused && !app.startupReviewActive)
                page.ui.page = 0;
        }
        function onCurrentCardChanged() {
            const id = app.currentCard.variantId || "";
            if (page.scrollVariantId !== id) {
                page.scrollVariantId = id;
                reviewCardPanel.resetScroll();
            }
        }
    }
    DeckOverview {
        id: deckOverview
        objectName: "reviewIdle"
        anchors.fill: parent
        visible: !app.reviewing
        ui: page.ui
    }
    Item {
        id: reviewWorkspace
        objectName: "reviewWorkspace"
        visible: app.reviewing
        onVisibleChanged: {
            if (visible && !page.ui.modalOpen)
                forceActiveFocus(Qt.OtherFocusReason);
        }
        anchors.fill: parent
        anchors.margins: page.ui.gutter
        ColumnLayout {
            anchors.fill: parent
            spacing: page.compact ? 6 : 14
            RowLayout {
                objectName: "reviewHeader"
                Layout.fillWidth: true
                Layout.bottomMargin: page.compact ? 0 : 8
                spacing: page.compact ? 6 : 14
                ColumnLayout {
                    id: reviewHeaderInfo
                    readonly property real titleMaxWidth: page.compact ? Math.max(0, width - headerActions.width - 10) : Math.max(0, Math.min(width, reviewWorkspace.width * 0.42))
                    Layout.minimumWidth: 0
                    Layout.fillWidth: true
                    spacing: page.compact ? 0 : 7
                    Flow {
                        Layout.fillWidth: true
                        spacing: page.compact ? 8 : 14
                        Label {
                            id: titleLabel
                            objectName: "reviewDeckTitle"
                            textFormat: Text.PlainText
                            text: page.hasCard ? (app.currentCard.deckName || ui.selectedDeck.name || "Review") : "Review"
                            color: Theme.ink
                            font.family: Theme.contentFont
                            font.pixelSize: page.compact ? 19 : 27
                            maximumLineCount: page.compact ? 2 : 1
                            wrapMode: page.compact ? Text.Wrap : Text.NoWrap
                            elide: Text.ElideRight
                            width: Math.min(reviewHeaderInfo.titleMaxWidth, implicitWidth)
                            height: page.compact ? Math.max(44, implicitHeight) : 44
                            verticalAlignment: Text.AlignVCenter
                        }
                        Row {
                            id: headerActions
                            spacing: 10
                            ReviewUtilityButton {
                                id: reviewPause
                                objectName: "reviewPause"
                                focusPolicy: Qt.TabFocus
                                hint: Theme.shortcutHint(app.paused ? "Resume review" : "Pause review", shortcuts.displayBindings.pause)
                                glyph: app.paused ? "play" : "pause"
                                enabled: !app.busy
                                onClicked: app.paused ? app.resumeReview() : app.pauseReview()
                            }
                            ReviewUtilityButton {
                                id: reviewEnd
                                objectName: "reviewEnd"
                                glyph: "close"
                                hint: "End review"
                                enabled: !app.busy
                                onClicked: app.stopReview()
                            }
                            AppButton {
                                objectName: "reviewSummary"
                                visible: !page.compact
                                text: reviewHeaderInfo.width >= 460 ? "Summarize remaining cards" : "Summarize"
                                hint: "Summarize remaining cards"
                                height: 44
                                enabled: !app.busy && app.queueCount > 0
                                onClicked: ui.openSummary()
                            }
                        }
                    }
                    Label {
                        textFormat: Text.PlainText
                        text: app.reviewedCount + " of " + app.sessionTotal + " reviewed" + (app.paused ? " - paused" : "")
                        color: app.paused ? Theme.warning : Theme.inkMuted
                        font.family: Theme.monoFont
                        font.pixelSize: 14
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                    }
                    RowLayout {
                        visible: !!app.currentCard.syncConflict
                        Layout.fillWidth: true
                        Label {
                            Layout.fillWidth: true
                            text: "This card has a sync conflict. Resolve it before grading."
                            color: Theme.warning
                            wrapMode: Text.Wrap
                        }
                        AppButton {
                            text: "View conflict"
                            onClicked: ui.openConflictReview("card", app.currentCard.cardId || app.currentCard.id)
                        }
                    }
                }
                GlyphButton {
                    objectName: "reviewMenuButton"
                    Layout.alignment: Qt.AlignTop
                    glyph: "more"
                    hint: "Review actions"
                    onClicked: reviewMenu.toggleFromButton()
                    AppMenu {
                        id: reviewMenu
                        y: parent.height
                        AppMenuItem { glyph: "edit"
                            text: "Edit current card"
                            onTriggered: ui.openCardEditor(app.currentCard.cardId || app.currentCard.id)
                        }
                        AppMenuItem { glyph: "cards"
                            text: "Generate similar card"
                            enabled: !app.busy && page.hasCard
                            onTriggered: ui.openGenerateSimilar(app.currentCard.cardId || app.currentCard.id)
                        }
                        AppMenuItem { glyph: "book"
                            text: "Recall & study help"
                            enabled: !app.busy && page.hasCard
                            onTriggered: ui.openStudyGuidance(app.currentCard.cardId || app.currentCard.id, app.currentCard.variantId)
                        }
                        AppMenuItem { glyph: "review-ledger"
                            text: "Summarize remaining cards"
                            enabled: !app.busy && app.queueCount > 0
                            onTriggered: ui.openSummary()
                        }
                        AppMenuItem { glyph: "empty-box"
                            text: "Reset card"
                            visible: app.developmentToolsEnabled
                            height: visible ? implicitHeight : 0
                            enabled: !app.busy && page.hasCard
                            onTriggered: ui.confirmReset("card", app.currentCard.cardId || app.currentCard.id, page.reviewSnippet(app.currentCard).slice(0, 80))
                        }
                        AppMenuItem { glyph: "empty-box"
                            text: "Reset deck"
                            visible: app.developmentToolsEnabled
                            height: visible ? implicitHeight : 0
                            enabled: !app.busy && !!app.currentCard.deckId
                            onTriggered: ui.confirmReset("deck", app.currentCard.deckId, app.currentCard.deckName)
                        }
                        AppMenuItem { glyph: "close"; danger: true
                            text: "End review"
                            enabled: !app.busy
                            onTriggered: app.stopReview()
                        }
                    }
                }
            }
            ReviewProgress {
                visible: !page.compact && !page.compactGrading
                Layout.fillWidth: true
                cards: page.reviewCards
                reviewedCount: app.reviewedCount
            }
            RowLayout {
                visible: !page.compactGrading
                Layout.fillWidth: true
                Layout.preferredHeight: 44
                Layout.minimumHeight: 44
                Layout.maximumHeight: 44
                Item {
                    visible: !page.compact
                    Layout.fillWidth: true
                }
                ReviewProgress {
                    visible: page.compact
                    Layout.fillWidth: true
                    Layout.preferredHeight: 14
                    cards: page.reviewCards
                    reviewedCount: app.reviewedCount
                }
                ReviewUtilityButton {
                    id: returnToActive
                    objectName: "reviewQueueReturn"
                    visible: !page.queueCollapsed && !reviewQueuePreviewList.activeCardVisible && reviewQueuePreviewList.logicalActiveIndex >= 0
                    glyph: "return-card"
                    hint: "Center the active card in the review timeline"
                    onClicked: reviewQueuePreviewList.centerCurrent(true)
                }
                GlyphButton {
                    objectName: "reviewQueueCollapse"
                    visible: !page.queueCollapsed
                    glyph: "up"
                    hint: "Hide review queue"
                    onClicked: page.setQueueCollapsed(true)
                }
                GlyphButton {
                    objectName: "reviewQueueReopen"
                    visible: page.queueCollapsed
                    glyph: "down"
                    hint: "Show review queue"
                    onClicked: page.setQueueCollapsed(false)
                }
            }
            ColumnLayout {
                objectName: "reviewQueueBar"
                Layout.fillWidth: true
                spacing: 4
                visible: !page.queueCollapsed && !page.compactGrading
                RowLayout {
                    visible: page.conflictedCardCount > 0
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: page.conflictedCardCount + (page.conflictedCardCount === 1
                            ? " card is excluded from review while its conflict is open."
                            : " cards are excluded from review while their conflicts are open.")
                        color: Theme.warning
                        wrapMode: Text.Wrap
                    }
                    AppButton {
                        text: "View conflicts"
                        onClicked: page.ui.openConflictReview()
                    }
                }
                Flickable {
                    id: reviewQueuePreviewList
                    objectName: "reviewQueuePreview"
                    readonly property int count: page.reviewCards.length
                    readonly property int visibleStartIndex: Math.max(0, Math.min(count, Math.floor((contentX - leadingTrack) / stride) - 1))
                    readonly property int visibleEndIndex: Math.max(visibleStartIndex, Math.min(count, Math.ceil((contentX + width - leadingTrack) / stride) + 1))
                    readonly property int renderedCount: visibleEndIndex - visibleStartIndex
                    readonly property real slotWidth: Math.min(286, Math.max(0, width - 20))
                    readonly property real spacing: 10
                    readonly property real stride: slotWidth + spacing
                    readonly property real fadeWidth: Math.min(24, width * 0.08)
                    readonly property real leadingTrack: Math.max(0, (width - slotWidth) / 2)
                    readonly property int firstCardIndex: 0
                    readonly property real minimumScroll: Math.max(0, leadingTrack + firstCardIndex * stride + slotWidth / 2 - width / 2)
                    readonly property real maximumScroll: Math.max(minimumScroll, leadingTrack + (count - 1) * stride + slotWidth / 2 - width / 2)
                    property int currentIndex: Math.max(0, page.reviewCards.findIndex(card => card.variantId === app.currentCard.variantId))
                    readonly property int logicalActiveIndex: activeIndex()
                    readonly property string activeVariantId: app.currentCard.variantId || ""
                    readonly property real activeCardLeft: leadingTrack + logicalActiveIndex * stride
                    readonly property bool activeCardVisible: logicalActiveIndex >= 0 && activeCardLeft + slotWidth > contentX && activeCardLeft < contentX + width
                    readonly property real scrollSpan: maximumScroll - minimumScroll
                    visible: count > 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: 114
                    clip: true
                    interactive: true
                    activeFocusOnTab: true
                    flickableDirection: Flickable.HorizontalFlick
                    boundsBehavior: Flickable.StopAtBounds
                    boundsMovement: Flickable.StopAtBounds
                    contentWidth: width + maximumScroll
                    contentHeight: height
                    Accessible.name: "Upcoming review timeline"
                    function clampScroll() {
                        const bounded = Math.max(minimumScroll, Math.min(maximumScroll, contentX));
                        if (Math.abs(contentX - bounded) > 0.01)
                            contentX = bounded;
                    }
                    function activeIndex() {
                        const currentVariant = app.currentCard.variantId;
                        if (!currentVariant)
                            return -1;
                        return page.reviewCards.findIndex(card => card.variantId === currentVariant);
                    }
                    function centerCurrent(animate) {
                        centering.stop();
                        const index = logicalActiveIndex;
                        if (index < 0)
                            return;
                        cancelFlick();
                        currentIndex = index;
                        const target = Math.max(minimumScroll, Math.min(maximumScroll, leadingTrack + index * stride + slotWidth / 2 - width / 2));
                        if (animate && visible && !Theme.reducedMotion && Math.abs(contentX - target) > 1) {
                            centering.from = contentX;
                            centering.to = target;
                            centering.start();
                        } else {
                            contentX = target;
                        }
                    }
                    function centerAnimated() {
                        centerCurrent(true);
                    }
                    function centerImmediately() {
                        centerCurrent(false);
                    }
                    NumberAnimation {
                        id: centering
                        target: reviewQueuePreviewList
                        property: "contentX"
                        duration: 210
                        easing.type: Easing.OutCubic
                    }
                    WheelHandler {
                        target: null
                        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                        onWheel: event => {
                            centering.stop();
                            event.accepted = false;
                        }
                    }
                    function selectVariant(variantId) {
                        if (!variantId || app.busy || app.paused || ui.modalOpen)
                            return;
                        app.selectReviewCard(variantId);
                        if (app.currentCard.variantId === variantId)
                            currentIndex = logicalActiveIndex;
                    }
                    function selectIndex(index) {
                        const item = page.reviewTimelineItem(index);
                        if (item.card)
                            selectVariant(item.card.variantId);
                    }
                    onLogicalActiveIndexChanged: Qt.callLater(centerAnimated)
                    onActiveVariantIdChanged: Qt.callLater(centerAnimated)
                    onDraggingChanged: {
                        if (dragging)
                            centering.stop();
                    }
                    onVisibleChanged: {
                        if (visible)
                            Qt.callLater(centerImmediately);
                        else
                            centering.stop();
                    }
                    onWidthChanged: Qt.callLater(centerImmediately)
                    onContentXChanged: clampScroll()
                    onMinimumScrollChanged: Qt.callLater(clampScroll)
                    onMaximumScrollChanged: Qt.callLater(clampScroll)
                    onCountChanged: {
                        currentIndex = Math.max(firstCardIndex, Math.min(count - 1, currentIndex));
                        Qt.callLater(clampScroll);
                    }
                    Component.onCompleted: Qt.callLater(centerImmediately)
                    Connections {
                        target: Theme
                        function onReducedMotionChanged() {
                            if (Theme.reducedMotion && centering.running)
                                reviewQueuePreviewList.centerImmediately();
                        }
                    }
                    Keys.onReturnPressed: selectIndex(currentIndex)
                    Keys.onEnterPressed: selectIndex(currentIndex)
                    Keys.onSpacePressed: selectIndex(currentIndex)
                    Row {
                        x: reviewQueuePreviewList.leadingTrack + reviewQueuePreviewList.visibleStartIndex * reviewQueuePreviewList.stride
                        height: reviewQueuePreviewList.height
                        spacing: reviewQueuePreviewList.spacing
                        Repeater {
                            model: reviewQueuePreviewList.renderedCount
                            delegate: Item {
                                id: timelineSlot
                                required property int index
                                readonly property int timelineIndex: reviewQueuePreviewList.visibleStartIndex + index
                                readonly property var modelData: page.reviewTimelineItem(timelineIndex)
                                readonly property var card: modelData.card || {}
                                readonly property string variantId: card.variantId || card.id || ""
                                readonly property bool isPrevious: modelData.kind === "previous"
                                readonly property bool isCurrent: variantId.length > 0 && variantId === app.currentCard.variantId
                                readonly property bool isUpcoming: modelData.kind === "upcoming"
                                readonly property int reviewedGrade: page.cardGrade(card)
                                readonly property bool isReviewed: reviewedGrade >= 0
                                readonly property int cardNumber: timelineIndex - reviewQueuePreviewList.firstCardIndex + 1
                                readonly property string ordinal: (cardNumber < 10 ? "0" : "") + cardNumber
                                readonly property real viewportLeft: reviewQueuePreviewList.leadingTrack + timelineIndex * reviewQueuePreviewList.stride - reviewQueuePreviewList.contentX
                                readonly property real revealAmount: isUpcoming && !isCurrent ? Math.max(0, Math.min(1, (reviewQueuePreviewList.width - reviewQueuePreviewList.fadeWidth - viewportLeft) / width)) : 1
                                objectName: isCurrent ? "reviewQueueCurrent" : isUpcoming ? (modelData.pendingIndex === 0 ? "reviewQueuePendingFirst" : "reviewQueueItem" + modelData.upcomingIndex) : "reviewTimelineItem" + timelineIndex
                                width: reviewQueuePreviewList.slotWidth
                                height: reviewQueuePreviewList.height
                                Rectangle {
                                    id: previewCard
                                    anchors.centerIn: parent
                                    width: parent.width
                                    height: 94
                                    visible: timelineSlot.modelData.kind !== "empty"
                                    opacity: timelineSlot.isPrevious && !timelineSlot.isCurrent ? 0.78 : timelineSlot.isCurrent ? 1 : 0.42 + 0.58 * timelineSlot.revealAmount
                                    color: timelineSlot.isCurrent ? Theme.ledgerSurfaceRaised : Theme.ledgerSurface
                                    border.color: timelineSlot.isCurrent ? Theme.accent : timelineSlot.isPrevious ? page.gradeColor(timelineSlot.reviewedGrade) : Theme.ledgerRule
                                    border.width: timelineSlot.isCurrent ? 3 : 1
                                    radius: 10
                                    ToolTip.visible: queueHover.hovered
                                    ToolTip.text: timelineSlot.isPrevious ? "Reviewed " + page.gradeName(timelineSlot.reviewedGrade) + ": " + page.reviewSnippet(timelineSlot.card) : page.reviewSnippet(timelineSlot.card)
                                    Accessible.role: Accessible.Button
                                    Accessible.name: timelineSlot.isPrevious ? "Reviewed " + page.gradeName(timelineSlot.reviewedGrade) + " card: " + page.reviewSnippet(timelineSlot.card) : timelineSlot.isCurrent ? "Current card: " + page.reviewSnippet(timelineSlot.card) : "Upcoming card: " + page.reviewSnippet(timelineSlot.card)
                                    Accessible.onPressAction: reviewQueuePreviewList.selectIndex(timelineSlot.timelineIndex)
                                    HoverHandler {
                                        id: queueHover
                                    }
                                    TapHandler {
                                        onTapped: {
                                            reviewQueuePreviewList.forceActiveFocus();
                                            reviewQueuePreviewList.selectIndex(timelineSlot.timelineIndex);
                                        }
                                    }
                                    Rectangle {
                                        x: 5
                                        y: 6
                                        width: 6
                                        height: parent.height - 12
                                        radius: 3
                                        color: timelineSlot.isReviewed ? page.gradeColor(timelineSlot.reviewedGrade) : Theme.ledgerRule
                                        opacity: timelineSlot.isCurrent ? 1 : 0.72
                                    }
                                    Label {
                                        x: 18
                                        y: 35
                                        textFormat: Text.PlainText
                                        text: timelineSlot.ordinal
                                        color: timelineSlot.isCurrent ? Theme.accent : Theme.inkMuted
                                        font.family: Theme.monoFont
                                        font.pixelSize: 16
                                        font.bold: true
                                        Accessible.name: "Review card " + timelineSlot.cardNumber + " of " + (reviewQueuePreviewList.count - reviewQueuePreviewList.firstCardIndex)
                                        ToolTip.visible: ordinalHover.hovered
                                        ToolTip.text: "Review card " + timelineSlot.cardNumber + " of " + (reviewQueuePreviewList.count - reviewQueuePreviewList.firstCardIndex)
                                        HoverHandler {
                                            id: ordinalHover
                                        }
                                    }
                                    Label {
                                        x: 58
                                        y: 12
                                        width: Math.max(0, parent.width - 74)
                                        textFormat: Text.PlainText
                                        text: (timelineSlot.card.deckName || page.ui.selectedDeck.name || "Review").toUpperCase()
                                        color: Theme.inkMuted
                                        font.family: Theme.monoFont
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        x: 58
                                        y: 33
                                        width: Math.max(0, parent.width - 100)
                                        height: 34
                                        textFormat: Text.PlainText
                                        text: page.reviewSnippet(timelineSlot.card)
                                        color: Theme.ink
                                        font.family: Theme.monoFont
                                        font.pixelSize: 13
                                        elide: Text.ElideRight
                                        maximumLineCount: 2
                                        wrapMode: Text.Wrap
                                        verticalAlignment: Text.AlignTop
                                    }
                                    Row {
                                        x: 58
                                        y: parent.height - 25
                                        width: Math.max(0, parent.width - 94)
                                        height: 18
                                        spacing: 5
                                        Repeater {
                                            model: page.cardTags(timelineSlot.card).slice(0, 1)
                                            delegate: Rectangle {
                                                required property string modelData
                                                width: Math.min(120, tagLabel.implicitWidth + 12)
                                                height: 18
                                                radius: 9
                                                color: Theme.tagFill(modelData)
                                                border.color: Theme.tagFill(modelData)
                                                Label {
                                                    id: tagLabel
                                                    anchors.centerIn: parent
                                                    text: modelData
                                                    width: parent.width - 10
                                                    color: Theme.tagInk(modelData)
                                                    font.family: Theme.monoFont
                                                    font.pixelSize: 9
                                                    elide: Text.ElideRight
                                                }
                                                ToolTip.visible: tagHover.hovered
                                                ToolTip.text: "Tag: " + modelData
                                                HoverHandler {
                                                    id: tagHover
                                                }
                                            }
                                        }
                                    }
                                    Rectangle {
                                        x: parent.width - 28
                                        y: 33
                                        width: 18
                                        height: 24
                                        radius: 3
                                        color: Theme.transparent
                                        border.width: timelineSlot.isCurrent ? 2 : 1
                                        border.color: timelineSlot.isReviewed ? page.gradeColor(timelineSlot.reviewedGrade) : timelineSlot.isCurrent ? Theme.accent : Theme.ledgerRule
                                        Accessible.name: timelineSlot.isReviewed ? "Review result: " + page.gradeName(timelineSlot.reviewedGrade) : "Not yet reviewed"
                                        ToolTip.visible: verdictHover.hovered
                                        ToolTip.text: timelineSlot.isReviewed ? "Review result: " + page.gradeName(timelineSlot.reviewedGrade) : "Not yet reviewed"
                                        HoverHandler {
                                            id: verdictHover
                                        }
                                        Label {
                                            anchors.centerIn: parent
                                            textFormat: Text.PlainText
                                            text: timelineSlot.isReviewed ? page.gradeMark(timelineSlot.reviewedGrade) : "·"
                                            color: timelineSlot.isReviewed ? page.gradeColor(timelineSlot.reviewedGrade) : Theme.inkMuted
                                            font.family: Theme.monoFont
                                            font.pixelSize: 11
                                        }
                                    }
                                    Rectangle {
                                        anchors.fill: parent
                                        anchors.margins: -3
                                        visible: reviewQueuePreviewList.activeFocus && reviewQueuePreviewList.currentIndex === timelineSlot.timelineIndex
                                        color: "transparent"
                                        border.color: Theme.inkMuted
                                        border.width: 1
                                        radius: previewCard.radius + 3
                                    }
                                }
                            }
                        }
                    }
                    Rectangle {
                        parent: reviewQueuePreviewList
                        z: -1
                        anchors.fill: parent
                        color: Theme.surface
                    }
                    Rectangle {
                        parent: reviewQueuePreviewList
                        z: 1
                        anchors.top: parent.top
                        width: parent.width
                        height: 1
                        color: Theme.ledgerRule
                    }
                    Rectangle {
                        parent: reviewQueuePreviewList
                        z: 1
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: 1
                        color: Theme.ledgerRule
                    }
                    Rectangle {
                        parent: reviewQueuePreviewList
                        z: 1
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: reviewQueuePreviewList.fadeWidth
                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop {
                                position: 0.0
                                color: Theme.canvas
                            }
                            GradientStop {
                                position: 1.0
                                color: "transparent"
                            }
                        }
                    }
                    Rectangle {
                        parent: reviewQueuePreviewList
                        z: 1
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        width: reviewQueuePreviewList.fadeWidth
                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop {
                                position: 0.0
                                color: "transparent"
                            }
                            GradientStop {
                                position: 1.0
                                color: Theme.canvas
                            }
                        }
                    }
                }
                ScrollBar {
                    id: reviewQueueScrollBar
                    objectName: "reviewQueueScrollBar"
                    readonly property real scrollExtent: reviewQueuePreviewList.width + reviewQueuePreviewList.scrollSpan
                    Layout.fillWidth: true
                    Layout.preferredHeight: 18
                    orientation: Qt.Horizontal
                    policy: ScrollBar.AlwaysOn
                    active: true
                    interactive: reviewQueuePreviewList.scrollSpan > 0
                    activeFocusOnTab: interactive
                    hoverEnabled: true
                    topPadding: 6
                    bottomPadding: 6
                    size: scrollExtent > 0 ? reviewQueuePreviewList.width / scrollExtent : 1
                    position: scrollExtent > 0 ? (reviewQueuePreviewList.contentX - reviewQueuePreviewList.minimumScroll) / scrollExtent : 0
                    stepSize: scrollExtent > 0 ? reviewQueuePreviewList.stride / scrollExtent : 0
                    Accessible.role: Accessible.ScrollBar
                    Accessible.name: "Review timeline position"
                    ToolTip.visible: hovered
                    ToolTip.text: Theme.phonePlatform ? "Scroll through the review deck."
                        : "Scroll through the review deck. Arrow keys move one card; Page Up and Page Down move one view; Home and End move to the first and last card."
                    function moveToContent(value) {
                        centering.stop();
                        reviewQueuePreviewList.cancelFlick();
                        reviewQueuePreviewList.contentX = Math.max(reviewQueuePreviewList.minimumScroll, Math.min(reviewQueuePreviewList.maximumScroll, value));
                    }
                    function applyPosition() {
                        if (interactive)
                            moveToContent(reviewQueuePreviewList.minimumScroll + position * scrollExtent);
                    }
                    onPositionChanged: {
                        if (pressed)
                            applyPosition();
                    }
                    onPressedChanged: {
                        if (pressed)
                            applyPosition();
                    }
                    Keys.onLeftPressed: moveToContent(reviewQueuePreviewList.contentX - reviewQueuePreviewList.stride)
                    Keys.onRightPressed: moveToContent(reviewQueuePreviewList.contentX + reviewQueuePreviewList.stride)
                    Keys.onPressed: event => {
                        switch (event.key) {
                        case Qt.Key_PageUp:
                            moveToContent(reviewQueuePreviewList.contentX - reviewQueuePreviewList.width);
                            break;
                        case Qt.Key_PageDown:
                            moveToContent(reviewQueuePreviewList.contentX + reviewQueuePreviewList.width);
                            break;
                        case Qt.Key_Home:
                            moveToContent(reviewQueuePreviewList.minimumScroll);
                            break;
                        case Qt.Key_End:
                            moveToContent(reviewQueuePreviewList.maximumScroll);
                            break;
                        default:
                            return;
                        }
                        event.accepted = true;
                    }
                    background: Rectangle {
                        anchors.centerIn: parent
                        width: parent.width
                        height: 2
                        radius: 1
                        color: Theme.rule
                    }
                    contentItem: Rectangle {
                        implicitHeight: 6
                        radius: 3
                        color: reviewQueueScrollBar.pressed || reviewQueueScrollBar.activeFocus ? Theme.accent : Theme.inkMuted
                    }
                }
            }
            Rectangle {
                id: reviewBody
                objectName: "reviewCardBody"
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: Theme.surface
                radius: 16
                border.color: page.weakCard ? reviewCardPanel.weaknessColor : Theme.rule
                border.width: 1
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: page.ui.width < 600 ? 12 : 20
                    ReviewNavigationBar {
                        visible: !page.compact && !page.compactGrading
                        objectName: "reviewPreviousCardBar"
                        Layout.preferredWidth: page.ui.width < 600 ? 28 : 38
                        Layout.fillHeight: true
                        direction: -1
                        hint: Theme.shortcutHint("Previous card", shortcuts.displayBindings.previousCard)
                        enabled: reviewQueuePreviewList.logicalActiveIndex > 0 && !app.busy && !app.paused
                        onClicked: app.navigateReview(-1)
                    }
                    ColumnLayout {
                        id: reviewBodyCenter
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        spacing: 10
                        ReviewCardPanel {
                            id: reviewCardPanel
                            viewportWidth: page.width
                            showStudyActions: !page.compact
                            ui: page.ui
                            gradingBlocked: !!app.currentCard.syncConflict
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.minimumHeight: 0
                            onGenerateRequested: page.ui.openGenerateSimilar(app.currentCard.cardId || app.currentCard.id)
                            onStudyHelpRequested: page.ui.openStudyGuidance(app.currentCard.cardId || app.currentCard.id, app.currentCard.variantId)
                        }
                        Item {
                            objectName: "reviewUtilityFooter"
                            visible: !page.compactGrading
                            Layout.fillWidth: true
                            Layout.preferredHeight: 48
                            Layout.minimumHeight: 48
                            Layout.maximumHeight: 48
                            Row {
                                anchors.verticalCenter: parent.verticalCenter
                                x: Math.max(0, Math.min((parent.width - width) / 2, parent.width - width - voiceUtility.width - 12))
                                spacing: page.compact ? 6 : 12
                                ReviewUtilityButton {
                                    visible: page.compact
                                    glyph: "arrow-left"
                                    hint: "Previous card"
                                    enabled: reviewQueuePreviewList.logicalActiveIndex > 0 && !app.busy && !app.paused
                                    onClicked: app.navigateReview(-1)
                                }
                                ReviewUtilityButton {
                                    id: deferUtility
                                    objectName: "deferCard"
                                    glyph: "queue-tail"
                                    hint: Theme.shortcutHint("Defer this card to the end of the review queue", shortcuts.displayBindings.defer)
                                    enabled: !app.busy && page.hasCard && page.cardGrade(app.currentCard) < 0
                                    onClicked: app.deferCard()
                                }
                                ReviewUtilityButton {
                                    id: postponeUtility
                                    objectName: "postponeCard"
                                    glyph: "calendar-day"
                                    hint: Theme.shortcutHint("Review this card on a later date", shortcuts.displayBindings.postpone)
                                    enabled: !app.busy && page.hasCard && page.cardGrade(app.currentCard) < 0
                                    onClicked: ui.openPostpone()
                                }
                                ReviewUtilityButton {
                                    visible: page.compact
                                    glyph: "arrow-right"
                                    hint: "Next card"
                                    enabled: reviewQueuePreviewList.logicalActiveIndex < page.reviewCards.length - 1 && !app.busy && !app.paused
                                    onClicked: app.navigateReview(1)
                                }
                            }
                            ReviewUtilityButton {
                                id: voiceUtility
                                objectName: "voiceToggle"
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                glyph: "mic"
                                selected: voice.microphoneArmed || voice.listening
                                enabled: !app.busy && !voice.modelTestBusy && !voice.sttTestBusy && !voice.ttsTestBusy
                                    && (!voice.customSttTests || (!voice.customSttTests.busy && !voice.customSttTests.recording))
                                hint: Theme.shortcutHint(voice.reviewMode === "always-on"
                                    ? (voice.microphoneArmed || voice.listening ? "Stop listening" : "Start listening")
                                    : (voice.microphoneArmed || voice.listening ? "Cancel microphone" : "Speak once"),
                                    shortcuts.displayBindings.microphone)
                                onClicked: voice.triggerMicrophone()
                            }
                        }
                        Label {
                            textFormat: Text.PlainText
                            visible: voice.enabled
                            text: voice.status
                            color: Theme.inkMuted
                            font.family: Theme.monoFont
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                        Label {
                            visible: voice.enabled && voice.transcriptCorrector.enabled
                                && !voice.transcriptCorrector.busy
                                && Number(page.voiceCorrectionCacheInfo.hits || 0) > 0
                            text: "Used cached model response for transcript correction"
                            textFormat: Text.PlainText
                            color: Theme.inkMuted
                            font.family: Theme.monoFont
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                            ToolTip.visible: voiceCorrectionCacheHover.hovered
                            ToolTip.text: "The last transcript-correction operation used a saved model reply. Use Fresh response under transcript correction in Settings > Voice Control to bypass cached model replies."
                            HoverHandler { id: voiceCorrectionCacheHover }
                        }
                    }
                    ReviewNavigationBar {
                        visible: !page.compact && !page.compactGrading
                        objectName: "reviewNextCardBar"
                        Layout.preferredWidth: page.ui.width < 600 ? 28 : 38
                        Layout.fillHeight: true
                        direction: 1
                        hint: Theme.shortcutHint("Next card", shortcuts.displayBindings.nextCard)
                        enabled: reviewQueuePreviewList.logicalActiveIndex < page.reviewCards.length - 1 && !app.busy && !app.paused
                        onClicked: app.navigateReview(1)
                    }
                }
            }
        }
    }
    Dialog {
        id: gradeCorrectionDialog
        objectName: "gradeCorrectionDialog"
        parent: Overlay.overlay
        modal: true
        anchors.centerIn: parent
        width: Math.min(460, page.ui.width - 2 * page.ui.gutter)
        title: "Change rating"
        standardButtons: Dialog.Cancel
        closePolicy: Popup.CloseOnEscape
        visible: !!(app.pendingGradeCorrection && app.pendingGradeCorrection.variantId)
        onRejected: app.cancelGradeCorrection()
        background: Rectangle {
            color: Theme.surface
            radius: 12
            border.color: Theme.rule
            border.width: 1
        }
        contentItem: ColumnLayout {
            spacing: 14
            Label {
                text: {
                    const change = app.pendingGradeCorrection || {};
                    return "Change this card from " + page.ratingDescription(change.currentGrade, change.currentRecall) + " to " + page.ratingDescription(change.requestedGrade, change.requestedRecall) + "?";
                }
                color: Theme.ink
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            Label {
                text: "The original review time and response duration stay the same. The schedule will use the corrected rating."
                color: Theme.inkMuted
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            AppButton {
                text: "Change rating"
                primary: true
                Layout.alignment: Qt.AlignRight
                enabled: !app.busy && !app.paused && !app.currentCard.syncConflict
                onClicked: app.confirmGradeCorrection()
            }
        }
    }
}
