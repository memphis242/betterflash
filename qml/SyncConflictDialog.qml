import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: review
    required property var ui
    property string mergeBase: ""
    property string draftKey: ""
    readonly property string conflictKey: page.seq ? [page.seq, page.entity, page.id].join("/") : ""
    onConflictKeyChanged: {
        if (draftKey && conflictKey !== draftKey) {
            drafting = false
            mergeBase = ""
            draftKey = ""
        }
    }
    property bool drafting: false
    readonly property bool merging: mergeBase.length > 0
    readonly property bool validDraft: firstField.text.trim().length > 0
        && (!card || page[mergeBase]?.record?.kind === "cloze" || secondField.text.trim().length > 0)
    readonly property bool copying: pendingChoice === "earlier" || pendingChoice === "incoming"
    property string category: "open"
    property int position: 0
    property string pendingChoice: ""
    readonly property var page: sync.conflictReview || ({})
    readonly property var totals: sync.syncNotices.summary || ({})
    readonly property int count: Number(totals[category] || 0)
    readonly property bool available: !sync.busy && !app.busy && !sync.reviewError
        && page.status === category && !!page.seq
    readonly property string side: versions.currentIndex === 0 ? "earlier" : "incoming"
    readonly property var version: page[side] || ({})
    readonly property var record: version.record || null
    readonly property bool card: page.entity === "card"

    parent: Overlay.overlay
    modal: true
    anchors.centerIn: parent
    width: Math.min(660, parent.width - 24)
    height: Math.min(620, parent.height - 24)
    padding: 16
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: Theme.surface; radius: 12; border.color: Theme.rule }

    function device(version) {
        if (!version) return ""
        return version.local ? "This device" : "Device " + String(version.deviceId || "").slice(0, 6)
    }
    function startDraft() {
        draftKey = conflictKey
        mergeBase = side
        firstField.text = card ? record.front : record.name
        secondField.text = card ? record.back : record.description
        tagsField.text = card ? record.tags : ""
        drafting = true
    }
    function submit() {
        if (pendingChoice.startsWith("merge-")) {
            const edits = card ? { front: firstField.text, back: secondField.text, tags: tagsField.text }
                               : { name: firstField.text, description: secondField.text }
            sync.resolveConflict(pendingChoice, edits)
        } else {
            sync.resolveConflict(pendingChoice, {})
        }
        pendingChoice = ""
    }
    function load(index) {
        mergeBase = ""
        drafting = false
        pendingChoice = ""
        draftKey = ""
        position = index
        versions.currentIndex = 0
        sync.reviewConflicts(category, index)
    }
    function showCategory(status, entity, id) {
        category = status
        open()
        if (entity && id) {
            mergeBase = ""
            drafting = false
            pendingChoice = ""
            draftKey = ""
            versions.currentIndex = 0
            sync.reviewRecordConflict(entity, id)
        } else load(0)
    }
    function describe(value) {
        if (!value) return "This change deleted the record."
        if (!card)
            return value.name + "\n\n" + value.description
                + (value.parentId ? "\n\nParent deck ID  " + value.parentId : "\n\nTop-level deck")
                + (value.tagVocabulary?.length ? "\n\nTags  " + value.tagVocabulary.join(", ") : "")
                + (value.localOnly ? "\n\nLocal only  Yes" : "")
        const deck = app.decks.find(d => d.id === value.deckId)
        return value.front + "\n\n" + value.back
            + "\n\nDeck  " + (deck ? deck.name : value.deckId)
            + "\nType  " + value.kind + "    Points  " + value.pointCount
            + (value.tags ? "\nTags  " + value.tags : "")
            + (value.localOnly ? "\nLocal only  Yes" : "")
            + (value.narrations ? "\nRecordings  " + Object.keys(value.narrations).length : "")
    }
    onClosed: {
        draftKey = ""
        mergeBase = ""
        drafting = false
        pendingChoice = ""
        sync.closeConflictReview()
    }
    contentItem: ColumnLayout {
        id: panel
        spacing: 12
        TapHandler {
            onTapped: eventPoint => {
                for (const editor of [firstField, secondField, tagsField]) {
                    if (!editor.activeFocus) continue
                    const local = editor.mapFromItem(panel, eventPoint.position)
                    if (!editor.contains(local)) editor.focus = false
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                text: review.category === "open" ? "Needs review" : "Resolution history"
                color: Theme.ink
                font.bold: true
                font.pixelSize: 18
                elide: Text.ElideRight
            }
            AppButton { text: "Close"; onClicked: review.close() }
        }
        Label {
            Layout.fillWidth: true
            visible: sync.busy || !!sync.reviewError || !review.page.seq
            text: sync.busy ? sync.status : sync.reviewError || (review.category === "open"
                ? "No conflicts need review." : "No saved decisions.")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.ink
        }
        AppButton {
            visible: !!sync.reviewError && !sync.busy
            text: "Refresh"
            onClicked: {
                if (review.merging) sync.reviewConflicts(review.category, review.position)
                else review.load(review.position)
            }
        }
        RowLayout {
            visible: review.available
            Layout.fillWidth: true
            enabled: !review.pendingChoice && !review.merging
            AppButton {
                text: "Previous"
                enabled: Number(review.page.offset) > 0
                onClicked: review.load(review.page.offset - 1)
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                color: Theme.ink
                text: (review.card ? "Card " : "Deck ") + (Number(review.page.offset || 0) + 1) + " of " + review.count
                wrapMode: Text.Wrap
            }
            AppButton {
                text: "Next"
                enabled: Number(review.page.offset) + 1 < review.count
                onClicked: review.load(review.page.offset + 1)
            }
        }
        TabBar {
            id: versions
            visible: review.available && !review.drafting
            enabled: !review.pendingChoice
            Layout.fillWidth: true
            background: Item {}
            AppTabButton { text: review.device(review.page.earlier); implicitHeight: 38 }
            AppTabButton { text: review.device(review.page.incoming); implicitHeight: 38 }
        }
        Label {
            Layout.fillWidth: true
            visible: review.available
            textFormat: Text.PlainText
            color: Theme.inkMuted
            wrapMode: Text.Wrap
            text: review.drafting ? "Editing a draft based on " + review.device(review.page[review.mergeBase])
                : review.version.createdAt ? review.device(review.version)
                + "  ·  " + review.ui.dateTime(review.version.createdAt) + "  ·  Change " + review.version.seq : ""
        }
        ScrollView {
            id: scroll
            visible: !review.drafting || !review.available
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            clip: true
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            TextArea {
                visible: review.available
                readOnly: true
                selectByMouse: true
                textFormat: TextEdit.PlainText
                wrapMode: TextEdit.Wrap
                text: review.available ? review.describe(review.record) : ""
                onTextChanged: cursorPosition = 0
                color: Theme.ink
                font.pixelSize: 16
                padding: 12
                background: Rectangle { color: Theme.surfaceRaised; radius: 7 }
            }
        }
        component DraftField: TextArea {
            Layout.fillWidth: true
            Layout.preferredHeight: 110
            wrapMode: TextEdit.Wrap
            textFormat: TextEdit.PlainText
            selectByMouse: true
            readOnly: !!review.pendingChoice
            padding: 10
            color: Theme.ink
            background: Rectangle {
                color: Theme.surfaceRaised
                border.color: parent.activeFocus ? Theme.accent : Theme.rule
                border.width: parent.activeFocus ? 2 : 1
                radius: 5
            }
            Keys.onEscapePressed: focus = false
            Keys.onPressed: event => {
                if (review.validDraft && event.key === Qt.Key_Return && (event.modifiers & Qt.ControlModifier)) {
                    review.pendingChoice = "merge-" + review.mergeBase
                    event.accepted = true
                }
            }
        }
        ScrollView {
            id: draftScroll
            visible: review.drafting && review.available
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            clip: true
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                width: draftScroll.availableWidth
                spacing: 6
                Label { text: review.card ? "Front" : "Deck name"; color: Theme.ink }
                DraftField { id: firstField; Layout.preferredHeight: Math.max(70, implicitHeight) }
                Label { text: review.card ? "Back" : "Description"; color: Theme.ink }
                DraftField { id: secondField; Layout.preferredHeight: Math.max(70, implicitHeight) }
                Label { visible: review.card; text: "Tags"; color: Theme.ink }
                DraftField { id: tagsField; visible: review.card; Layout.preferredHeight: Math.max(42, implicitHeight) }
            }
        }
        Label {
            visible: review.available
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            color: Theme.inkMuted
            text: {
                if (review.category === "resolved") {
                    const action = review.page.choice || ""
                    const source = review.device(review.page[action.split("-").pop()])
                    const label = action === "keep" ? "Kept the current record."
                        : action.startsWith("merge-") ? "Applied a manual merge based on " + source + "."
                        : action.startsWith("use-") ? "Applied the version from " + source + "."
                        : "Saved a separate copy from " + source + "."
                    return label + "  " + (review.page.decidedAt ? review.ui.dateTime(review.page.decidedAt) : "")
                }
                if (review.copying) return review.card
                    ? "Keep the current record and add a separate card with fresh schedules on all devices?"
                    : "Keep the current record and copy the deck details only, without its contents?"
                if (review.pendingChoice === "keep") return "Keep the latest record and close this conflict on all devices?"
                if (review.pendingChoice) {
                    const warning = review.page.newer ? "This will replace newer changes. " : ""
                    if (!review.record && !review.drafting) return warning + "Apply this deletion on all devices?"
                    return warning + "Apply this " + (review.drafting ? "draft" : "version") + " to the original record on all devices?"
                }
                if (review.drafting && !review.validDraft)
                    return review.card ? "Enter a question and an answer, or use a cloze prompt." : "Enter a deck name."
                if (review.merging) return "The draft keeps other settings from the selected starting version."
                return review.page.newer ? "This record has newer changes. Keep them or recover a separate copy of a displayed version."
                    : "Choose a device version or start a manual merge from the selected version."
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            visible: review.available && review.category === "open" && !review.pendingChoice && !review.merging
            AppButton {
                Layout.fillWidth: true
                primary: true
                text: (review.record ? "Use version from " : "Use deletion from ")
                      + (review.version.local ? "this device" : review.device(review.version))
                enabled: !review.page.newer
                onClicked: review.pendingChoice = "use-" + review.side
            }
            RowLayout {
                Layout.fillWidth: true
                AppButton {
                    Layout.fillWidth: true
                    text: "Merge manually"
                    enabled: !!review.record && !review.page.newer
                    onClicked: review.startDraft()
                }
                AppButton {
                    Layout.fillWidth: true
                    readonly property bool both: !!review.page.earlier?.record && !!review.page.incoming?.record && !review.page.newer
                    text: both ? "Keep both" : "Recover copy"
                    enabled: !!review.record || both
                    onClicked: review.pendingChoice = both ? "earlier" : review.side
                }
            }
            AppButton {
                visible: !!review.page.newer
                Layout.fillWidth: true
                text: "Keep latest changes"
                onClicked: review.pendingChoice = "keep"
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: review.available && review.merging && !review.pendingChoice
            AppButton {
                Layout.fillWidth: true
                text: review.drafting ? "Compare" : "Draft"
                onClicked: review.drafting = !review.drafting
            }
            AppButton {
                Layout.fillWidth: true
                text: "Cancel"
                onClicked: { review.mergeBase = ""; review.drafting = false; review.draftKey = "" }
            }
            AppButton {
                Layout.fillWidth: true
                primary: true
                enabled: review.drafting && review.validDraft
                text: "Apply"
                onClicked: review.pendingChoice = "merge-" + review.mergeBase
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: review.available && !!review.pendingChoice
            AppButton {
                Layout.fillWidth: true
                text: "Cancel"
                onClicked: review.pendingChoice = ""
            }
            AppButton {
                Layout.fillWidth: true
                primary: true
                text: review.copying ? "Create copy" : "Confirm"
                onClicked: review.submit()
            }
        }
    }
}
