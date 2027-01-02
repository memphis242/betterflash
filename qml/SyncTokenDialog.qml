import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import BetterFlash.Native 1.0

Dialog {
    id: dialog
    parent: Overlay.overlay
    anchors.centerIn: parent
    modal: true
    padding: 18
    width: Math.min(480, parent.width - 24)
    height: Math.min(parent.height - 32, body.implicitHeight + 36)
    readonly property bool saving: tokenTransfer.phase === SyncTokenTransfer.Sending
    readonly property bool finished: tokenTransfer.phase === SyncTokenTransfer.Done || tokenTransfer.phase === SyncTokenTransfer.Failed
    closePolicy: saving ? Popup.NoAutoClose : Popup.CloseOnEscape
    onOpened: tokenTransfer.receiveUsb()
    onClosed: tokenTransfer.cancel()
    background: Rectangle { color: Theme.surface; radius: 14; border.color: Theme.rule }
    Overlay.modal: Rectangle { color: Theme.scrim }
    component Copy: Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: Theme.ink
        font.family: Theme.uiFont
        font.pixelSize: 15
    }
    contentItem: ColumnLayout {
        id: body
        spacing: 14
        Copy { text: "Receive token"; font.bold: true; font.pixelSize: 19 }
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
                Copy { text: tokenTransfer.target; font.bold: true }
                Copy { text: tokenTransfer.endpoint; color: Theme.inkMuted }
                Copy { text: tokenTransfer.status }
                Copy {
                    visible: !!text
                    text: tokenTransfer.code
                    horizontalAlignment: Text.AlignHCenter
                    font.bold: true
                    font.pixelSize: 21
                }
            }
        }
        AppButton {
            visible: tokenTransfer.phase === SyncTokenTransfer.Approve
            Layout.fillWidth: true
            primary: true
            text: "Codes match, save token"
            onClicked: tokenTransfer.confirm()
        }
        AppButton {
            Layout.fillWidth: true
            enabled: !dialog.saving
            text: dialog.finished ? "Done" : "Cancel"
            onClicked: dialog.close()
        }
    }
}
