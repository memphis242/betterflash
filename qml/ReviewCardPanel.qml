import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "ReviewPresentation.js" as ReviewPresentation

ColumnLayout {
    id: panel
    required property var ui
    property real viewportWidth: ui.width
    readonly property bool compact: viewportWidth < 600
    property bool showTags: true
    property bool showStudyActions: true
    property bool gradingBlocked: false
    readonly property bool hasCard: !!app.currentCard.id
    readonly property var weakness: app.currentCard.weakness || ({})
    readonly property var tags: ReviewPresentation.cardTags(app.currentCard)
    readonly property int resultGrade: ReviewPresentation.cardGrade(app.currentCard)
    readonly property color resultColor: ReviewPresentation.gradeColor(resultGrade, Theme)
    readonly property color weaknessColor: currentWeakness.tierColor
    signal generateRequested()
    signal studyHelpRequested()
    property bool choosingParts: false
    property var recalled: []
    readonly property int recalledCount: recalled.filter(Boolean).length
    readonly property string answer: app.currentCard.answer || app.currentCard.back || ""
    readonly property string variant: app.currentCard.variantId || ""
    readonly property bool canGrade: hasCard && app.answerRevealed && !app.paused && !app.busy
                                     && !gradingBlocked && !app.currentCard.syncConflict
    onVariantChanged: cancelPartial()
    onAnswerChanged: cancelPartial()
    onVisibleChanged: if (!visible) cancelPartial()
    Connections {
        target: app
        function onAnswerRevealedChanged() { if (!app.answerRevealed) panel.cancelPartial() }
    }
    function cancelPartial() {
        choosingParts = false
        recalled = []
    }
    function openPartial() {
        if (!canGrade || choosingParts) return
        const count = app.answerPartCount(answer)
        recalled = Array(count).fill(false)
        fraction.value = app.currentCard.sessionGrade === 1 ? app.currentCard.sessionRecall : 0.5
        choosingParts = true
        if (count) Qt.callLater(panel.showFirstPart)
    }
    function showFirstPart() {
        if (choosingParts && answerPane.partTargets.length)
            revealPart(answerPane.partTargets[0].y, true)
    }
    function revealPart(y, first) {
        const area = reviewContentScroll.contentItem
        const position = answerPane.mapToItem(area.contentItem, 0, y).y
        if (first || position < area.contentY + 16 || position > area.contentY + area.height - 16)
            area.contentY = Math.max(0, Math.min(area.contentHeight - area.height, position - 42))
    }
    function togglePart(index) {
        if (!choosingParts || !canGrade || index < 0 || index >= recalled.length) return
        const next = recalled.slice()
        next[index] = !next[index]
        recalled = next
    }

    function cardTags(card) { return ReviewPresentation.cardTags(card) }
    function cardGrade(card) { return ReviewPresentation.cardGrade(card) }
    function gradeColor(grade) { return ReviewPresentation.gradeColor(grade, Theme) }
    function gradeHoverColor(grade) { return Theme.recallHoverFill(grade) }
    function formatElapsed(seconds) { return ReviewPresentation.formatElapsed(seconds) }
    function recallLabel(fraction, points) { return ReviewPresentation.recallLabel(fraction, points) }
    function resetScroll() { reviewContentScroll.contentItem.contentY = 0 }

    Timer {
        id: positionAnswer
        property string variant: ""
        interval: 60
        onTriggered: {
            if (!panel.visible || !app.answerRevealed || variant !== app.currentCard.variantId) return
            const viewport = reviewContentScroll.contentItem
            const limit = Math.max(0, viewport.contentHeight - viewport.height)
            if (answerHeading.y > viewport.contentY + viewport.height * 0.6)
                viewport.contentY = Math.min(limit, Math.max(0, answerHeading.y - viewport.height * 0.2))
        }
    }
    Connections {
        target: app
        function onAnswerRevealedChanged() {
            if (!panel.compact || !panel.visible || !app.answerRevealed) return
            positionAnswer.variant = app.currentCard.variantId
            positionAnswer.restart()
        }
    }

    spacing: 10
    ScrollView {
        id: reviewContentScroll
        objectName: "reviewScroll"
        Layout.fillWidth: true
        Layout.fillHeight: true
        contentWidth: availableWidth
        contentHeight: readingColumn.implicitHeight
        clip: true
        ColumnLayout {
            id: readingColumn
            width: reviewContentScroll.availableWidth
            spacing: panel.compact ? 10 : 18
            ScrollView {
                id: questionTags
                visible: panel.showTags && panel.cardTags(app.currentCard).length > 0
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(54, questionTagFlow.implicitHeight)
                contentWidth: availableWidth
                clip: true
                Flow {
                    id: questionTagFlow
                    width: questionTags.availableWidth
                    spacing: 6
                    Repeater {
                        model: panel.cardTags(app.currentCard)
                        delegate: ReviewTag {
                            required property string modelData
                            label: modelData
                            maximumWidth: Math.min(240, questionTags.availableWidth)
                        }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Flow {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.alignment: Qt.AlignVCenter
                    spacing: 12
                    Label {
                        textFormat: Text.PlainText
                        text: "Question"
                        color: Theme.inkMuted
                        font.family: Theme.monoFont
                        font.pixelSize: 15
                        height: currentWeakness.visible ? currentWeakness.implicitHeight : implicitHeight
                        verticalAlignment: Text.AlignVCenter
                    }
                    WeaknessBadge {
                        id: currentWeakness
                        assessment: panel.weakness
                        visible: !!panel.weakness.assessed
                    }
                    LocalOnlyBadge { record: app.currentCard }
                }
                AppButton {
                    visible: panel.showStudyActions && !panel.choosingParts
                    text: panel.viewportWidth < 700 ? "Generate" : "Generate similar card"
                    glyph: "cards"
                    hint: "Draft a varied card testing the same concept. Review it before saving."
                    enabled: !app.busy && panel.hasCard
                    onClicked: panel.generateRequested()
                }
                AppButton {
                    visible: panel.showStudyActions && !panel.choosingParts
                    text: panel.viewportWidth < 700 ? "Recall & help" : "Recall & study help"
                    glyph: "book"
                    Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                    hint: "See this card's recall evidence, recall strength and suggested study steps. Ask the language model for help only if you choose."
                    enabled: !app.busy && panel.hasCard
                    onClicked: panel.studyHelpRequested()
                }
            }
            MarkdownPane {
                objectName: "reviewQuestion"
                Layout.minimumWidth: 0
                markdown: app.currentCard.question || app.currentCard.front || ""
                mediaRoot: media.rootPath
                Layout.fillWidth: true
                Layout.preferredHeight: implicitHeight
                baseFontSize: panel.viewportWidth < 600 ? 20 : 24
            }
            AppButton {
                id: revealAnswer
                objectName: panel.compact ? "" : "revealAnswer"
                visible: !panel.compact && !app.answerRevealed
                text: "Reveal answer"
                hint: Theme.shortcutHint("Reveal answer", shortcuts.displayBindings.review)
                primary: false
                Layout.fillWidth: true
                Layout.preferredHeight: panel.compact ? 68 : 188
                font.pixelSize: panel.viewportWidth < 600 ? 19 : 22
                enabled: !app.paused && !app.busy
                property real radius: 14
                Accessible.name: "Reveal answer"
                background: Rectangle {
                    radius: revealAnswer.radius
                    color: revealAnswer.enabled ? (revealAnswer.hovered ? Theme.accentSoft : Theme.surfaceRaised) : Theme.canvas
                    border.width: revealAnswer.activeFocus ? 2 : 1
                    border.color: revealAnswer.activeFocus ? Theme.accent : Theme.rule
                    opacity: revealAnswer.enabled ? 1 : 0.7
                }
                onClicked: app.revealAnswer()
            }
            Rectangle {
                visible: app.answerRevealed
                Layout.fillWidth: true
                height: 1
                color: Theme.rule
            }
            Label {
                visible: app.answerRevealed
                textFormat: Text.PlainText
                id: answerHeading
                text: "Answer"
                color: Theme.inkMuted
                font.family: Theme.monoFont
                font.pixelSize: 15
            }
            MarkdownPane {
                id: answerPane
                objectName: "reviewAnswer"
                Layout.minimumWidth: 0
                recalledParts: panel.recalled
                onPartTargetsChanged: if (panel.choosingParts) Qt.callLater(panel.showFirstPart)
                onPartToggled: index => panel.togglePart(index)
                onPartFocused: y => panel.revealPart(y, false)
                visible: app.answerRevealed
                markdown: panel.answer
                mediaRoot: media.rootPath
                Layout.fillWidth: true
                Layout.preferredHeight: implicitHeight
                baseFontSize: panel.viewportWidth < 600 ? 19 : 22
            }
            Label {
                visible: app.spokenAnswer.length > 0
                textFormat: Text.PlainText
                text: "Your answer: " + app.spokenAnswer
                color: Theme.inkMuted
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
        }
    }
    ColumnLayout {
        objectName: "reviewToolbar"
        AppButton {
            objectName: panel.compact ? "revealAnswer" : ""
            visible: panel.compact && !app.answerRevealed
            Layout.fillWidth: true
            Layout.preferredHeight: 52
            primary: true
            text: app.paused ? "Paused" : "Reveal answer"
            enabled: !app.paused && !app.busy
            onClicked: app.revealAnswer()
        }
        Layout.fillWidth: true
        spacing: 10
        Label {
            objectName: "reviewTimer"
            visible: !panel.compact && !panel.choosingParts
            readonly property bool running: !app.paused && app.reviewing && !app.answerRevealed
            readonly property real elapsedSeconds: app.responseSeconds
            textFormat: Text.PlainText
            text: panel.formatElapsed(app.responseSeconds)
            color: app.paused ? Theme.warning : Theme.inkMuted
            font.family: Theme.monoFont
            font.pixelSize: 18
            horizontalAlignment: Text.AlignHCenter
            Layout.fillWidth: true
        }
        ColumnLayout {
            objectName: "partialControls"
            visible: panel.choosingParts
            Layout.fillWidth: true
            spacing: 6
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: Theme.ink
                text: panel.recalled.length
                      ? "Select the parts you recalled in the answer. " + panel.recalledCount + " of " + panel.recalled.length + " selected."
                      : "How much did you recall? " + Math.round(fraction.value * 100) + "%"
            }
            Slider {
                id: fraction
                objectName: "recallFraction"
                visible: !panel.recalled.length
                Layout.fillWidth: true
                Accessible.name: "Fraction recalled"
                from: 0
                to: 1
                stepSize: 0.05
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton {
                    objectName: "cancelPartial"
                    text: "Cancel"
                    onClicked: panel.cancelPartial()
                }
                AppButton {
                    objectName: "gradePartialConfirm"
                    text: "Record partial"
                    primary: true
                    enabled: panel.canGrade && (!panel.recalled.length || answerPane.partTargets.length === panel.recalled.length)
                    onClicked: {
                        const amount = panel.recalled.length ? panel.recalledCount / panel.recalled.length : fraction.value
                        panel.cancelPartial()
                        app.grade(1, amount)
                    }
                }
            }
        }
        GridLayout {
            visible: app.answerRevealed && !panel.choosingParts
            Layout.fillWidth: true
            columns: panel.compact ? 6 : 5
            columnSpacing: panel.compact ? 6 : 10
            rowSpacing: 6
            Repeater {
                model: [
                    {
                        grade: 0,
                        label: "Missed",
                        action: "gradeMissed"
                    },
                    {
                        grade: 1,
                        label: "Partial",
                        action: "gradePartial"
                    },
                    {
                        grade: 2,
                        label: "Hard",
                        action: "gradeHard"
                    },
                    {
                        grade: 3,
                        label: "Good",
                        action: "gradeGood"
                    },
                    {
                        grade: 4,
                        label: "Easy",
                        action: "gradeEasy"
                    }
                ]
                delegate: AppButton {
                    id: gradeButton
                    required property var modelData
                    readonly property bool selectedGrade: panel.cardGrade(app.currentCard) === modelData.grade
                    Accessible.checkable: true
                    Accessible.checked: selectedGrade
                    Accessible.name: modelData.label + (selectedGrade ? ", selected" : "")
                    objectName: "grade" + modelData.grade
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.columnSpan: panel.compact ? (modelData.grade < 2 ? 3 : 2) : 1
                    Layout.preferredHeight: panel.compact ? 46 : 68
                    padding: 5
                    enabled: !app.paused && !app.busy && !panel.gradingBlocked
                    hint: Theme.shortcutHint(modelData.label + " recall", shortcuts.displayBindings[modelData.action])
                    contentItem: Column {
                        spacing: 2
                        Label {
                            textFormat: Text.PlainText
                            width: parent.width
                            visible: !panel.compact && !Theme.phonePlatform
                            text: shortcuts.displayBindings[modelData.action]
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                            font.family: Theme.monoFont
                            font.pixelSize: 12
                            color: Theme.inkMuted
                        }
                        Label {
                            textFormat: Text.PlainText
                            width: parent.width
                            text: modelData.label
                            height: panel.compact ? gradeButton.availableHeight : 26
                            verticalAlignment: Text.AlignVCenter
                            horizontalAlignment: Text.AlignHCenter
                            font.pixelSize: panel.viewportWidth < 600 ? 15 : 17
                            fontSizeMode: Text.Fit
                            minimumPixelSize: 12
                            color: Theme.ink
                        }
                    }
                    background: Rectangle {
                        radius: 8
                        color: gradeButton.hovered || gradeButton.down ? panel.gradeHoverColor(modelData.grade) : Theme.transparent
                        border.width: gradeButton.selectedGrade ? 3 : gradeButton.activeFocus ? 2 : 1
                        border.color: gradeButton.selectedGrade ? panel.gradeColor(modelData.grade) : gradeButton.activeFocus ? Theme.accent : Theme.rule
                    }
                    onClicked: modelData.grade === 1 ? panel.openPartial() : app.grade(modelData.grade)
                }
            }
        }
        AppButton {
            objectName: "partialRecallAmount"
            visible: app.answerRevealed && !panel.choosingParts && panel.cardGrade(app.currentCard) === 1
            text: panel.recallLabel(app.currentCard.sessionRecall, app.currentCard.pointCount)
            hint: "Adjust the amount recalled. " + (app.currentCard.pointCount || 1) + " partial answer points: the number of points within this answer that can receive credit for partial grading."
            enabled: !app.paused && !app.busy && !panel.gradingBlocked
            Layout.alignment: Qt.AlignHCenter
            onClicked: panel.openPartial()
        }
    }
}
