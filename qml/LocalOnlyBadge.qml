import QtQuick
import QtQuick.Controls

// Marks a card or deck whose content stays with models on this device.
Rectangle {
    id: badge
    property var record: ({})
    property bool isDeck: false
    property bool compact: false
    readonly property bool shown: !!(record && record.localOnlyEffective)
    readonly property bool inherited: shown && !record.localOnly
    readonly property string explanation: (inherited
        ? (isDeck ? "Local only, set on a parent deck." : "Local only, set on this card's deck or a parent deck.")
        : isDeck ? "Local only. Applies to this deck, its subdecks, and their cards." : "Local only.")
        + " Remote models, web search, and cloud speech never receive this content."
    visible: shown
    implicitWidth: compact ? 24 : content.implicitWidth + 16
    implicitHeight: 24
    radius: height / 2
    color: Theme.transparent
    border.width: compact ? 0 : 1
    border.color: Theme.rule
    Accessible.role: Accessible.StaticText
    Accessible.name: explanation
    ToolTip.visible: hover.hovered
    ToolTip.text: explanation
    HoverHandler { id: hover }
    Row {
        id: content
        anchors.centerIn: parent
        spacing: 6
        Icon {
            kind: "this-device"
            width: 14
            height: 14
            anchors.verticalCenter: parent.verticalCenter
            stroke: Theme.inkMuted
        }
        Label {
            visible: !badge.compact
            text: "Local only"
            color: Theme.inkMuted
            font.family: Theme.monoFont
            font.pixelSize: 11
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
