import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: root
    required property var controller
    property bool endpointReady: true
    property bool showDetails: false
    signal viewConflictsRequested()

    spacing: 8

    Flow {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        spacing: 12

        Item {
            width: action.implicitWidth + 8
            height: action.implicitHeight + 8

            Rectangle {
                anchors.fill: action
                anchors.margins: -4
                radius: 7
                color: Theme.transparent
                border.width: root.controller.syncOutcome === "success" || root.controller.syncOutcome === "error"
                    || root.controller.syncOutcome === "conflicts" ? 2 : 0
                border.color: root.controller.syncOutcome === "success" ? Theme.success
                    : root.controller.syncOutcome === "conflicts" ? Theme.warning
                    : root.controller.syncOutcome === "error" ? Theme.error : Theme.transparent
                z: -1
            }
            AppButton {
                id: action
                anchors.centerIn: parent
                objectName: "synchronize"
                text: root.controller.busy ? "Synchronizing" : "Synchronize now"
                enabled: !root.controller.busy && root.endpointReady && !!root.controller.endpoint && root.controller.hasToken
                onClicked: root.controller.synchronize()
            }
        }

        BusyIndicator {
            visible: root.controller.syncOutcome === "working"
            running: visible && !Theme.reducedMotion
            width: 22
            height: 22
            Accessible.name: "Synchronization in progress"
        }
        Label {
            visible: root.controller.syncOutcome === "success"
            text: "✓ Synchronized"
            color: Theme.success
            font.pixelSize: 14
            Accessible.name: "Synchronization succeeded"
        }
        Label {
            visible: root.controller.syncOutcome === "error"
            textFormat: Text.PlainText
            text: root.controller.error.length > 120
                ? root.controller.error.slice(0, 120) + "…" : root.controller.error
            color: Theme.error
            font.pixelSize: 14
            width: Math.min(310, implicitWidth)
            wrapMode: Text.Wrap
            Accessible.name: "Synchronization failed"
        }
        Label {
            visible: root.controller.syncOutcome === "conflicts"
            text: root.controller.openConflictCount > 0
                ? root.controller.openConflictCount + (root.controller.openConflictCount === 1 ? " conflict needs review" : " conflicts need review")
                : "Sync to finish resolving conflicts"
            color: Theme.warning
            font.pixelSize: 14
            width: Math.min(310, implicitWidth)
            wrapMode: Text.Wrap
        }
        AppButton {
            visible: root.controller.syncOutcome === "conflicts" && root.controller.openConflictCount > 0
            text: "View conflicts"
            onClicked: root.viewConflictsRequested()
        }
        AppButton {
            visible: root.controller.syncOutcome === "error"
            text: root.showDetails ? "Hide details" : "Details"
            onClicked: root.showDetails = !root.showDetails
        }
    }

    Connections {
        target: root.controller
        function onChanged() {
            if (root.controller.syncOutcome !== "error")
                root.showDetails = false
        }
    }

    ColumnLayout {
        visible: root.controller.syncOutcome === "error" && root.showDetails
        Layout.fillWidth: true
        spacing: 5
        Label {
            textFormat: Text.PlainText
            text: root.controller.error
            color: Theme.error
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        Label {
            visible: !!root.controller.errorDetail
            textFormat: Text.PlainText
            text: root.controller.errorDetail
            color: Theme.inkMuted
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
    }
}
