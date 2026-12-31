pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtCore

Item {
    id: preview
    required property var card
    required property real availableHeight
    signal detailsRequested()
    readonly property bool expanded: !preferences.collapsed && availableHeight >= 190
    readonly property real defaultFraction: 0.5
    implicitHeight: expanded ? Math.min(availableHeight - 82, Math.max(168, availableHeight * preferences.fraction))
                             : header.implicitHeight + 3
    clip: true

    Settings {
        id: preferences
        category: "libraryCardPreview"
        property bool collapsed: false
        property real fraction: preview.defaultFraction
    }
    function resizeTo(fraction) {
        preferences.fraction = Math.max(0.2, Math.min(0.75, fraction))
    }
    onCardChanged: if (card && scroll?.contentItem) scroll.contentItem.contentY = 0

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        Rectangle {
            color: Theme.previewHeader
            id: handle
            Layout.fillWidth: true
            Layout.preferredHeight: preview.expanded ? 12 : 3
            activeFocusOnTab: preview.expanded
            Accessible.name: "Resize card preview. Use Up or Down, or Home to reset."
            Keys.onUpPressed: preview.resizeTo(preferences.fraction + 0.05)
            Keys.onDownPressed: preview.resizeTo(preferences.fraction - 0.05)
            Keys.onPressed: event => {
                if (event.key === Qt.Key_Home) {
                    preview.resizeTo(preview.defaultFraction)
                    event.accepted = true
                }
            }
            Rectangle {
                visible: preview.expanded
                anchors.centerIn: parent
                width: 54; height: 3
                color: handle.activeFocus || grip.containsMouse ? Theme.accent : Theme.inkMuted
            }
            MouseArea {
                id: grip
                anchors.fill: parent
                enabled: preview.expanded
                hoverEnabled: true
                cursorShape: Qt.SplitVCursor
                property real offset: 0
                onPressed: mouse => {
                    handle.forceActiveFocus()
                    offset = mouse.y
                }
                onPositionChanged: mouse => {
                    if (pressed) preview.resizeTo((preview.height + offset - mouse.y) / preview.availableHeight)
                }
                onDoubleClicked: preview.resizeTo(preview.defaultFraction)
            }
        }
        Rectangle {
            id: header
            Layout.fillWidth: true
            color: Theme.previewHeader
            implicitHeight: controls.implicitHeight + (preview.expanded ? 12 : 14)
            ColumnLayout {
                id: controls
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                y: preview.expanded ? 3 : 5
                spacing: 5
                RowLayout {
                    Layout.alignment: Qt.AlignLeft
                    Layout.fillWidth: false
                    spacing: 8
                    AppButton {
                        objectName: "libraryPreviewDetails"
                        text: "View details"
                        fill: Theme.surface
                        onClicked: preview.detailsRequested()
                    }
                    GlyphButton {
                        objectName: "libraryPreviewToggle"
                        visible: preview.availableHeight >= 190
                        glyph: preview.expanded ? "down" : "up"
                        hint: preview.expanded ? "Collapse card preview" : "Expand card preview"
                        onClicked: preferences.collapsed = !preferences.collapsed
                    }
                }
                Label {
                    visible: preview.expanded
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: "Double-click a card to view details."
                    color: Theme.inkMuted
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                }
            }
        }
        ScrollView {
            id: scroll
            objectName: "libraryPreviewContent"
            visible: preview.expanded
            Layout.fillWidth: true
            Layout.topMargin: 10
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            clip: true
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
                width: scroll.availableWidth
                spacing: 8
                Repeater {
                    model: ["front", "back"]
                    delegate: ColumnLayout {
                        id: side
                        required property string modelData
                        readonly property string source: preview.card ? preview.card[modelData] || "" : ""
                        visible: source.length > 0
                        Layout.fillWidth: true
                        spacing: side.modelData === "back" ? 12 : 4
                        Label {
                            text: side.modelData === "front" ? "Front" : "Back"
                            color: Theme.inkMuted
                            font.pixelSize: 12
                            font.bold: true
                        }
                        MarkdownPane {
                            Layout.fillWidth: true
                            Layout.preferredHeight: implicitHeight
                            markdown: preview.expanded ? side.source : ""
                            clozePreview: side.modelData === "front" && preview.card?.kind === "cloze"
                            selectable: true
                            mediaRoot: media.rootPath
                            baseFontSize: 18
                        }
                    }
                }
            }
        }
    }
}
