import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: root
    required property var controller
    signal viewConflictsRequested()
    signal connectionRequested()
    signal signInRequested()
    signal synchronizeRequested()

    readonly property bool showConflictBanner: controller.conflictResolvedRemotely
        || controller.resolutionPendingSync || controller.conflictPaused || controller.openConflictCount > 0
    readonly property bool showFailureBanner: controller.automaticFailure
    readonly property bool showOutageBanner: controller.outageReminder && !showConflictBanner && !showFailureBanner

    visible: showConflictBanner || showFailureBanner || showOutageBanner
    implicitHeight: visible ? bannerContent.implicitHeight + 24 : 0
    color: showFailureBanner ? Theme.errorSurface
        : showConflictBanner || showOutageBanner
        ? Qt.rgba(Theme.warning.r, Theme.warning.g, Theme.warning.b, Theme.dark ? 0.14 : 0.10)
        : Theme.errorSurface
    border.color: showFailureBanner ? Theme.error
        : showConflictBanner || showOutageBanner ? Theme.warning : Theme.error
    border.width: 1

    ColumnLayout {
        id: bannerContent
        anchors.fill: parent
        anchors.margins: 12
        spacing: 7

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 12
            Label {
                Layout.fillWidth: true
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Theme.ink
                font.pixelSize: 14
                text: root.showFailureBanner
                    ? "Automatic synchronization needs attention. Check the connection or update the access token."
                    : root.controller.conflictResolvedRemotely
                    ? "Conflicts were resolved on another device. Synchronize to receive the resolutions."
                    : root.controller.resolutionPendingSync
                        ? "All conflicts resolved. Sync now to finish."
                    : root.showConflictBanner
                        ? (root.controller.openConflictCount > 0
                            ? root.controller.openConflictCount + (root.controller.openConflictCount === 1 ? " content conflict needs review." : " content conflicts need review.")
                            : "No open conflicts remain. Sync now to finish.")
                        : "Synchronization has been unavailable for 30 minutes. Check the connection when service returns."
            }
            Flow {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 8
                AppButton {
                    visible: root.showConflictBanner && root.controller.openConflictCount > 0
                    text: "View conflicts"
                    onClicked: root.viewConflictsRequested()
                }
                AppButton {
                    visible: root.controller.conflictResolvedRemotely
                        || root.controller.resolutionPendingSync
                        || root.showConflictBanner && root.controller.openConflictCount === 0
                    primary: true
                    text: "Sync now"
                    onClicked: root.synchronizeRequested()
                }
                AppButton {
                    visible: root.showFailureBanner
                    text: "Update access token"
                    onClicked: root.signInRequested()
                }
                AppButton {
                    visible: root.showFailureBanner
                    text: "Server settings"
                    onClicked: root.connectionRequested()
                }
            }
        }
        Label {
            visible: root.showFailureBanner && !!root.controller.error
            text: root.controller.error
            textFormat: Text.PlainText
            color: Theme.error
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
    }
}
