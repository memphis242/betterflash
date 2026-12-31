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
    readonly property bool resizable: availableHeight >= 190
    readonly property real foldedHeight: handle.implicitHeight + header.implicitHeight + 20
    readonly property real maximumHeight: Math.min(availableHeight - 82, availableHeight * 0.75)
    readonly property real defaultFraction: 0.5
    property real dragHeight: -1
    readonly property bool expanded: resizable && (dragHeight >= 0 ? dragHeight > foldedHeight : !preferences.collapsed)
    implicitHeight: !expanded ? foldedHeight : dragHeight >= 0 ? dragHeight
                    : Math.min(maximumHeight, Math.max(foldedHeight + 1, availableHeight * preferences.fraction))
    clip: true

    Settings {
        id: preferences
        category: "libraryCardPreview"
        property bool collapsed: false
        property real fraction: preview.defaultFraction
    }
    function boundedHeight(value) {
        return Math.max(foldedHeight, Math.min(maximumHeight, value))
    }
    function resizeTo(value) {
        const target = boundedHeight(value)
        preferences.collapsed = target <= foldedHeight
        if (!preferences.collapsed) preferences.fraction = target / availableHeight
    }
    onCardChanged: if (card && scroll?.contentItem) scroll.contentItem.contentY = 0

    Repeater {
        model: 2
        delegate: Rectangle {
            required property int index
            width: 2
            x: index === 0 ? 0 : preview.width - width
            y: handle.y + handle.height
            height: Math.max(0, preview.height - y)
            color: Theme.previewDivider
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        Rectangle {
            id: handle
            objectName: "libraryPreviewDivider"
            color: Theme.previewDivider
            topLeftRadius: 8
            topRightRadius: 8
            Layout.fillWidth: true
            implicitHeight: 18
            activeFocusOnTab: preview.resizable
            Accessible.name: "Resize card preview. Use Up or Down, or Home to reset."
            Keys.onUpPressed: preview.resizeTo(preview.height + preview.availableHeight * 0.05)
            Keys.onDownPressed: preview.resizeTo(preview.height - preview.availableHeight * 0.05)
            Keys.onPressed: event => {
                if (event.key === Qt.Key_Home) {
                    preview.resizeTo(preview.availableHeight * preview.defaultFraction)
                    event.accepted = true
                }
            }
            Rectangle {
                visible: preview.resizable
                anchors.centerIn: parent
                width: 44; height: 3; radius: 1.5
                color: handle.activeFocus || grip.containsMouse ? Theme.ink : Theme.inkMuted
            }
            MouseArea {
                id: grip
                anchors.fill: parent
                enabled: preview.resizable
                hoverEnabled: true
                cursorShape: Qt.SplitVCursor
                property real startY: 0
                property real startHeight: 0
                onPressed: mouse => {
                    handle.forceActiveFocus()
                    startY = mapToItem(preview.parent, mouse.x, mouse.y).y
                    startHeight = preview.height
                }
                onPositionChanged: mouse => {
                    if (!pressed) return
                    const pointerY = mapToItem(preview.parent, mouse.x, mouse.y).y
                    preview.dragHeight = preview.boundedHeight(startHeight + startY - pointerY)
                }
                onReleased: {
                    if (preview.dragHeight >= 0) preview.resizeTo(preview.dragHeight)
                    preview.dragHeight = -1
                }
                onCanceled: preview.dragHeight = -1
                onDoubleClicked: preview.resizeTo(preview.availableHeight * preview.defaultFraction)
            }
        }
        RowLayout {
            id: header
            Layout.fillWidth: true
            Layout.margins: 10
            spacing: 8
            AppButton {
                objectName: "libraryPreviewDetails"
                text: "View details"
                onClicked: preview.detailsRequested()
            }
            Item { Layout.fillWidth: true }
            GlyphButton {
                objectName: "libraryPreviewToggle"
                visible: preview.resizable
                glyph: preview.expanded ? "down" : "up"
                hint: preview.expanded ? "Collapse card preview" : "Expand card preview"
                onClicked: preferences.collapsed = !preferences.collapsed
            }
        }
        ScrollView {
            id: scroll
            objectName: "libraryPreviewContent"
            visible: preview.expanded
            Layout.fillWidth: true
            Layout.leftMargin: 10
            Layout.rightMargin: 10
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
