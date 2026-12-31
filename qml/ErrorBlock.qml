import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: block
    default property alias additionalContent: content.data
    property int textSize: 13
    property string message: ""
    property string action: ""
    property string code: ""
    property string details: ""
    property bool showCopyAction: true
    property bool dismissible: true
    property bool dismissed: false
    readonly property var parsedMessage: /^([A-Z][A-Z0-9_]{1,80}):\s*([\s\S]*)$/.exec(message)
    readonly property string displayCode: code || (parsedMessage ? parsedMessage[1] : "")
    readonly property string plainMessage: parsedMessage ? parsedMessage[2] : message
    readonly property int remedyStart: action ? -1 : plainMessage.search(/(?:^|[.!?]\s+)(?=(?:Check|Replace|Try|Choose|Save|Open|Wait|Review|Configure|Enable|Select|Download|Finish|Reconnect|Retry|Run|Request|Update|Contact|Enter|Use)\b)/)
    readonly property string displayMessage: remedyStart > 0
        ? plainMessage.slice(0, remedyStart + 1).trim() : plainMessage
    readonly property string displayAction: action || (remedyStart > 0 ? plainMessage.slice(remedyStart + 1).trim() : "")
    property bool expanded: false
    readonly property string copyReport: [displayCode, displayMessage, displayAction,
        expanded && details.length > 0 ? "Details:\n" + details : ""]
        .filter(part => part.length > 0).join("\n\n")
    function resetNotice() {
        expanded = false
        dismissed = false
    }
    onMessageChanged: resetNotice()
    onDetailsChanged: resetNotice()
    onCodeChanged: resetNotice()
    onActionChanged: resetNotice()
    visible: message.length > 0
    states: State {
        name: "dismissed"
        when: block.dismissed
        PropertyChanges { target: block; visible: false }
    }
    implicitHeight: content.implicitHeight + 24
    color: Theme.errorSurface
    border.color: Theme.error
    radius: 6
    data: ColumnLayout {
        id: content
        x: 12; y: 12; width: Math.max(0, parent.width - 24)
        spacing: 8
        ReportTextEdit {
            id: codeText

            textFormat: TextEdit.PlainText
            text: block.displayCode
            visible: text.length > 0
            color: Theme.error
            font.family: Theme.monoFont
            font.pixelSize: block.textSize
            Layout.fillWidth: true
            wrapMode: TextEdit.Wrap
            selectByMouse: true
            readOnly: true
            cursorVisible: false
            activeFocusOnPress: true
            selectionColor: Theme.accentSoft
            selectedTextColor: Theme.ink
            Layout.preferredHeight: Math.max(contentHeight, font.pixelSize * 1.35)
        }
        ReportTextEdit {
            id: messageText

            textFormat: TextEdit.PlainText
            font.pixelSize: block.textSize
            font.family: Theme.uiFont
            text: block.displayMessage
            color: Theme.error
            font.bold: true
            Accessible.role: Accessible.AlertMessage
            Layout.fillWidth: true
            wrapMode: TextEdit.Wrap
            selectByMouse: true
            readOnly: true
            cursorVisible: false
            activeFocusOnPress: true
            selectionColor: Theme.accentSoft
            selectedTextColor: Theme.ink
            Layout.preferredHeight: Math.max(contentHeight, font.pixelSize * 1.35)
        }
        ReportTextEdit {
            id: actionText

            textFormat: TextEdit.PlainText
            text: block.displayAction
            visible: text.length > 0
            color: Theme.ink
            font.family: Theme.uiFont
            font.pixelSize: block.textSize
            Layout.fillWidth: true
            wrapMode: TextEdit.Wrap
            selectByMouse: true
            readOnly: true
            cursorVisible: false
            Layout.preferredHeight: contentHeight
        }
        Flow {
            Layout.fillWidth: true
            spacing: 8
            AppButton {
                font.pixelSize: block.textSize
                text: block.expanded ? "Hide details" : "Show details"
                visible: block.details.length > 0
                onClicked: block.expanded = !block.expanded
            }
            ErrorCopyButton {
                visible: block.showCopyAction
                report: block.copyReport
                width: Math.min(implicitWidth, parent.width)
            }
            AppButton {
                objectName: "dismissError"
                visible: block.dismissible
                text: "Dismiss"
                hint: "Hide this error message."
                onClicked: block.dismissed = true
            }
        }
        ReportTextEdit {
            id: detailsText

            textFormat: TextEdit.PlainText
            text: block.details
            visible: block.expanded
            color: Theme.inkMuted
            font.family: Theme.monoFont
            font.pixelSize: block.textSize
            Layout.fillWidth: true
            wrapMode: TextEdit.Wrap
            selectByMouse: true
            readOnly: true
            cursorVisible: false
            activeFocusOnPress: true
            selectionColor: Theme.accentSoft
            selectedTextColor: Theme.ink
            Layout.preferredHeight: Math.max(contentHeight, font.pixelSize * 1.35)
        }
    }
}
