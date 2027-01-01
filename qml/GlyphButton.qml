import QtQuick
import QtQuick.Controls

ToolButton {
    id: control
    property string glyph: "more"
    property string hint: ""
    property bool selected: false
    property color idleFill: Theme.transparent
    property bool primary: false
    property real glyphSize: 18
    property bool accentOnHover: false
    property bool toolTipOnFocus: false
    property bool touchToolTips: Theme.phonePlatform
    property bool touchHintRequested: false
    implicitWidth: 38
    implicitHeight: 38
    ToolTip.visible: enabled && hint.length > 0 && (touchToolTips
        ? touchHintRequested && pressed : hovered || toolTipOnFocus && activeFocus)
    ToolTip.text: hint
    Accessible.name: hint
    onPressedChanged: if (!pressed) touchHintRequested = false
    Connections {
        target: control.touchToolTips ? control : null
        function onPressAndHold() { control.touchHintRequested = true }
    }
    contentItem: Item {
        Icon {
            anchors.centerIn: parent
            width: control.glyphSize
            height: control.glyphSize
            kind: control.glyph
            stroke: control.primary && control.enabled ? Theme.actionInk : control.selected || control.enabled && control.accentOnHover && (control.hovered || control.down || control.activeFocus) ? Theme.accent : Theme.ink
        }
    }
    background: Rectangle {
        radius: width / 2
        color: control.primary && control.enabled ? Theme.actionFill : control.enabled && (control.hovered || control.down) ? Theme.accentSoft : control.idleFill
        border.width: control.enabled && control.activeFocus || control.selected ? 2 : 1
        border.color: control.selected || control.enabled && (control.activeFocus || control.accentOnHover && (control.hovered || control.down)) ? Theme.accent : Theme.rule
    }
}
