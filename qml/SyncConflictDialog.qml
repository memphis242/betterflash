import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: review
    required property var ui
    property string category: "open"
    property int position: 0
    property string pendingChoice: ""
    readonly property var page: sync.conflictReview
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

    function load(index) {
        pendingChoice = ""
        position = index
        versions.currentIndex = 0
        sync.reviewConflicts(category, index)
    }
    function showCategory(status) {
        category = status
        open()
        load(0)
    }
    function describe(value) {
        if (!value) return "This change deleted the record."
        if (!card)
            return value.name + "\n\n" + value.description
                + (value.parentId ? "\n\nParent deck ID  " + value.parentId : "\n\nTop-level deck")
                + (value.tagVocabulary?.length ? "\n\nTags  " + value.tagVocabulary.join(", ") : "")
        const deck = app.decks.find(d => d.id === value.deckId)
        return value.front + "\n\n" + value.back
            + "\n\nDeck  " + (deck ? deck.name : value.deckId)
            + "\nType  " + value.kind + "    Points  " + value.pointCount
            + (value.tags ? "\nTags  " + value.tags : "")
            + (value.narrations ? "\nRecordings  " + Object.keys(value.narrations).length : "")
    }
    onClosed: {
        pendingChoice = ""
        sync.closeConflictReview()
    }
    contentItem: ColumnLayout {
        spacing: 12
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
            onClicked: review.load(review.position)
        }
        RowLayout {
            visible: review.available
            Layout.fillWidth: true
            enabled: !review.pendingChoice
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
            visible: review.available
            enabled: !review.pendingChoice
            Layout.fillWidth: true
            background: Item {}
            AppTabButton { text: "Earlier"; implicitHeight: 38 }
            AppTabButton { text: "Incoming"; implicitHeight: 38 }
        }
        Label {
            Layout.fillWidth: true
            visible: review.available
            textFormat: Text.PlainText
            color: Theme.inkMuted
            wrapMode: Text.Wrap
            text: review.version.createdAt ? (review.version.local ? "This device" : "Other source")
                + "  ·  " + review.ui.dateTime(review.version.createdAt) + "  ·  Change " + review.version.seq : ""
        }
        ScrollView {
            id: scroll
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
        Label {
            visible: review.available
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.inkMuted
            text: {
                if (review.category === "resolved")
                    return (review.page.choice === "keep" ? "Kept the collection unchanged."
                        : "Recovered the " + review.page.choice + " version as a copy.") + "  "
                        + (review.page.decidedAt ? review.ui.dateTime(review.page.decidedAt) : "")
                if (!review.pendingChoice) return "These are the versions at the time of the conflict. Later changes are preserved."
                if (review.pendingChoice === "keep") return "Close this conflict on all devices without changing the collection?"
                return review.card ? "Copy this version with fresh schedules? If its deck was deleted, the copy goes into a new Recovered cards deck."
                                   : "Copy this deck's details to a new top-level deck? Its cards and subdecks stay where they are."
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: review.available && review.category === "open"
            AppButton {
                Layout.fillWidth: true
                text: review.pendingChoice ? "Cancel" : "Keep current"
                onClicked: review.pendingChoice = review.pendingChoice ? "" : "keep"
            }
            AppButton {
                Layout.fillWidth: true
                primary: true
                enabled: !!review.pendingChoice || !!review.record
                text: review.pendingChoice === "keep" ? "Confirm" : review.pendingChoice ? "Create copy" : "Recover copy"
                onClicked: {
                    if (!review.pendingChoice) {
                        review.pendingChoice = review.side
                        return
                    }
                    sync.resolveConflict(review.pendingChoice)
                    review.pendingChoice = ""
                }
            }
        }
    }
}
