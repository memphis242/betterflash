import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: dialog
    objectName: "syncResetDialog"
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(480, parent.width - 24)
    height: Math.min(parent.height - 32, body.implicitHeight + 36)
    padding: 18
    modal: true
    closePolicy: sync.resetting ? Popup.NoAutoClose : Popup.CloseOnEscape
    property bool submitted: false
    property bool completed: false
    onAboutToShow: {
        submitted = false
        completed = false
    }
    Connections {
        target: sync
        function onConnectionReset() { dialog.completed = true }
    }
    background: Rectangle { color: Theme.surface; radius: 14; border.color: Theme.rule }
    Overlay.modal: Rectangle { color: Theme.scrim }

    component Copy: Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
        color: Theme.ink
        font.family: Theme.uiFont
        font.pixelSize: 15
    }
    contentItem: ColumnLayout {
        id: body
        spacing: 14
        Copy {
            font.bold: true
            font.pixelSize: 19
            text: sync.resetting ? "Resetting sync connection…" : dialog.completed
                ? "Sync disconnected" : dialog.submitted ? "Could not reset sync" : "Reset sync connection?"
        }
        ScrollView {
            id: scroll
            clip: true
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.preferredHeight: details.implicitHeight
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                id: details
                width: scroll.availableWidth
                spacing: 12
                Copy {
                    visible: !dialog.submitted && !!sync.endpoint
                    text: sync.endpoint
                    color: Theme.inkMuted
                }
                Copy {
                    visible: !dialog.submitted
                    text: "Clear the server address and saved sync token on this device. Your data stays here and the old server stays unchanged."
                }
                Copy {
                    visible: !dialog.submitted
                    text: "Use an empty account to move decks, cards, media, schedules and reviews. The first sync is manual. Checkpoints stay local. Resetting clears undo history."
                }
                Copy {
                    visible: sync.resetting
                    text: "Preparing your local collection. Keep BetterFlash open."
                }
                Copy {
                    visible: dialog.completed
                    text: "Your collection is ready. Save the new server address and device token, then choose Synchronize now."
                }
                ErrorBlock {
                    Layout.fillWidth: true
                    message: dialog.submitted && !sync.resetting ? sync.error : ""
                    details: sync.errorDetail
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            AppButton {
                objectName: "cancelSyncReset"
                text: dialog.submitted ? "Done" : "Cancel"
                enabled: !sync.resetting
                onClicked: dialog.close()
            }
            Item { Layout.fillWidth: true }
            AppButton {
                objectName: "confirmSyncReset"
                visible: !dialog.submitted
                enabled: !sync.busy && !app.busy && !actionHistory.busy
                text: "Reset connection"
                onClicked: {
                    dialog.submitted = true
                    sync.resetConnection()
                }
            }
        }
    }
}
