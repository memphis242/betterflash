import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import BetterFlash.Native 1.0

Dialog {
    id: dialog
    objectName: "usbKeyDialog"
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(580, parent.width - 24)
    height: Math.min(parent.height - 32, Math.max(260, body.implicitHeight + 36))
    padding: 18
    modal: true
    readonly property bool committed: keyTransfer.phase === KeyTransfer.Sending || keyTransfer.phase === KeyTransfer.Saving
    closePolicy: committed ? Popup.NoAutoClose : Popup.CloseOnEscape
    readonly property bool phone: keyTransfer.receiver
    readonly property bool idle: keyTransfer.phase === KeyTransfer.Idle
    readonly property bool finished: keyTransfer.phase === KeyTransfer.Done || keyTransfer.phase === KeyTransfer.Failed
    property var selectedIds: []
    function resetTransfer() {
        keyTransfer.cancel()
        selectedIds = []
    }
    onClosed: resetTransfer()
    Connections {
        target: keyTransfer
        function onChanged() { scroll.contentItem.contentY = 0 }
    }
    onOpened: if (phone) keyTransfer.receiveUsb()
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
        RowLayout {
            Layout.fillWidth: true
            Copy {
                font.pixelSize: 19
                font.bold: true
                text: dialog.phone ? "Receive API keys" : "Transfer API keys to Android"
            }
            GlyphButton {
                glyph: "close"
                enabled: !dialog.committed
                hint: dialog.finished ? "Close" : "Cancel transfer"
                onClicked: dialog.close()
            }
        }
        ScrollView {
            id: scroll
            clip: true
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.preferredHeight: content.implicitHeight
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                id: content
                width: scroll.availableWidth
                spacing: 12
                Copy {
                    visible: dialog.idle
                    text: "Connect one Android device with USB debugging enabled. On the phone, open Settings > Language model > Receive API keys over USB. Keep both screens open."
                }
                Copy {
                    visible: dialog.idle
                    color: Theme.inkMuted
                    text: keyTransfer.choices.length
                        ? "Choose up to 24 saved keys. Existing phone keys stay in place. Provider and model settings stay separate."
                        : "No saved keys available. Unlock the desktop keyring and check the storage status in Settings. Session and environment keys are excluded."
                }
                Repeater {
                    model: dialog.idle ? keyTransfer.choices : []
                    AppSwitch {
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        text: modelData.label
                        checked: dialog.selectedIds.includes(modelData.id)
                        enabled: checked || dialog.selectedIds.length < 24
                        onToggled: dialog.selectedIds = checked
                            ? dialog.selectedIds.concat([modelData.id])
                            : dialog.selectedIds.filter(id => id !== modelData.id)
                    }
                }
                Copy {
                    visible: !!keyTransfer.status
                    text: keyTransfer.status
                    color: keyTransfer.phase === KeyTransfer.Failed ? Theme.error : Theme.ink
                }
                Copy {
                    visible: !!keyTransfer.code
                    text: keyTransfer.code
                    font.family: Theme.monoFont
                    font.pixelSize: 20
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                }
                Repeater {
                    model: dialog.finished ? [] : keyTransfer.requested
                    Copy {
                        required property var modelData
                        text: modelData.source + "  ·  " + modelData.origin
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            AppButton {
                text: "Test USB"
                visible: dialog.idle && !dialog.phone
                onClicked: keyTransfer.connectUsb([], true)
            }
            AppButton {
                text: "Start again"
                visible: dialog.finished
                onClicked: {
                    dialog.resetTransfer()
                    if (dialog.phone) keyTransfer.receiveUsb()
                }
            }
            Item { Layout.fillWidth: true }
            AppButton {
                text: "Connect"
                primary: true
                visible: dialog.idle && !dialog.phone
                enabled: dialog.selectedIds.length > 0
                onClicked: keyTransfer.connectUsb(dialog.selectedIds, false)
            }
            AppButton {
                primary: true
                visible: dialog.phone ? keyTransfer.phase === KeyTransfer.Approve : keyTransfer.phase === KeyTransfer.Compare
                text: !dialog.phone ? "Codes match" : keyTransfer.testing ? "Confirm USB test" : "Codes match, save keys"
                onClicked: keyTransfer.confirm()
            }
            AppButton {
                visible: dialog.finished
                text: "Done"
                primary: true
                onClicked: dialog.close()
            }
        }
    }
}
