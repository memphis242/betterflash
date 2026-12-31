import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: dialog

    property string credentialLabel: "API key"
    property bool reusesLanguageModelKey: false
    property bool reusingKey: false
    property string keyName: ""
    property string sourcePage: ""
    property bool showProviderScope: false
    property string saveAction: "Save key"
    property string clearAction: "Clear stored key"
    readonly property string credentialNoun: credentialLabel === "API key" ? credentialLabel : credentialLabel.toLowerCase()

    readonly property bool android: Qt.platform.os === "android"
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(640, parent ? parent.width - 32 : 640)
    height: Math.min(560, parent ? parent.height - 32 : 560)
    padding: 20
    modal: true
    closePolicy: Popup.CloseOnEscape

    background: Rectangle {
        color: Theme.surface
        radius: 14
        border.color: Theme.rule
        border.width: 1
    }
    Overlay.modal: Rectangle { color: Theme.scrim }

    function openFor() {
        open()
        closeButton.forceActiveFocus()
    }

    header: Item {
        implicitHeight: Math.max(54, helpTitle.implicitHeight + 16)
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 4
            anchors.rightMargin: 4
            spacing: 12
            Label {
                Layout.fillWidth: true
                id: helpTitle
                Layout.minimumWidth: 0
                text: "About " + dialog.credentialLabel + " storage"
                color: Theme.ink
                font.family: Theme.uiFont
                font.pixelSize: 20
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
            }
            GlyphButton {
                id: closeButton
                glyph: "close"
                hint: "Close credential storage help"
                onClicked: dialog.close()
            }
        }
    }

    contentItem: ScrollView {
        id: viewport
        clip: true
        contentWidth: availableWidth
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            width: viewport.availableWidth
            spacing: 16

            Label {
                Layout.fillWidth: true
                visible: !dialog.reusingKey && !dialog.reusesLanguageModelKey
                text: dialog.android
                    ? "Enter the " + dialog.credentialNoun + " and choose " + dialog.saveAction + ". BetterFlash encrypts the credential with an Android Keystore key and stores it privately on this device. Saving does not test the connection."
                    : "Paste the " + dialog.credentialNoun + " into the field, then choose " + dialog.saveAction + ". BetterFlash stores it in the operating system's secure keyring and retrieves it when the application starts again."
                color: Theme.ink
                font.family: Theme.contentFont
                font.pixelSize: 16
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                visible: dialog.reusingKey || dialog.reusesLanguageModelKey
                text: "This service reuses " + (dialog.keyName.length > 0 ? dialog.keyName : "the credential") + (dialog.sourcePage.length > 0 ? " configured in " + dialog.sourcePage : " configured elsewhere") + ". To use a different key for this feature, type it in the masked field and choose " + dialog.saveAction + ". The shared key remains unchanged."
                color: Theme.ink
                font.family: Theme.contentFont
                font.pixelSize: 16
                wrapMode: Text.Wrap
            }
            Rectangle {
                visible: !dialog.android && !dialog.reusingKey && !dialog.reusesLanguageModelKey
                Layout.fillWidth: true
                implicitHeight: storageSteps.implicitHeight + 24
                color: Theme.editorField
                border.color: Theme.rule
                radius: 8
                ColumnLayout {
                    id: storageSteps
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 7
                    Label { Layout.fillWidth: true; text: "1. Enter the credential in the masked field."; color: Theme.ink; font.pixelSize: 15; wrapMode: Text.Wrap }
                    Label { Layout.fillWidth: true; text: "2. " + dialog.saveAction + " writes it to the secure keyring."; color: Theme.ink; font.pixelSize: 15; wrapMode: Text.Wrap }
                    Label { Layout.fillWidth: true; text: "3. " + dialog.clearAction + " removes the saved copy from the keyring."; color: Theme.ink; font.pixelSize: 15; wrapMode: Text.Wrap }
                }
            }
            Label {
                Layout.fillWidth: true
                visible: !dialog.reusingKey && !dialog.reusesLanguageModelKey
                text: dialog.android
                    ? "Stored credentials are hidden. Choose Reuse key to use a compatible key from another feature. Changes made at its source apply to each feature sharing it."
                    : "Leaving the field blank is normal when a credential is already saved. The field stays blank so the secret is not exposed in the interface. Other compatible model settings can explicitly reuse a saved credential, and changes made at its source apply to every service using it."
                color: Theme.ink
                font.pixelSize: 16
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                visible: dialog.showProviderScope
                text: "To change or clear the shared credential, use the source settings page shown above. If that page later uses another provider or key, switch it back to the matching provider address shown in this picker and choose its 'This page' key. The original entry remains available for services that still use it."
                color: Theme.info
                font.pixelSize: 16
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                visible: dialog.showProviderScope
                text: "Only keys saved for this provider address are offered in the source list. This keeps credentials scoped to the service that can use them."
                color: Theme.inkMuted
                font.family: Theme.contentFont
                font.pixelSize: 15
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                text: dialog.android
                    ? "If secure storage fails, a new credential may remain available only until the app closes. Check the storage status after saving."
                    : (dialog.reusingKey || dialog.reusesLanguageModelKey)
                    ? "If the secure keyring or its integration is unavailable, the shared credential may remain available only until BetterFlash closes. Manage it from " + (dialog.sourcePage || "its source settings") + "."
                    : "If the secure keyring or its integration is unavailable, the credential may remain available only until BetterFlash closes. An environment-supplied credential is read from the configured environment variable instead of being saved by this page."
                color: Theme.inkMuted
                font.pixelSize: 15
                wrapMode: Text.Wrap
            }
        }
    }
}
