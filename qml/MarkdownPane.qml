import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import BetterFlash.Native 1.0 as Native

ColumnLayout {
    id: pane
    property alias markdown: view.markdown
    property alias baseFontSize: view.baseFontSize
    property alias mediaRoot: view.mediaRoot
    property alias renderError: view.renderError
    property alias clozePreview: view.clozePreview
    property alias selectable: view.selectable
    property alias recalledParts: view.recalledParts
    property alias partTargets: view.partTargets
    signal partToggled(int index)
    signal partFocused(real y)
    spacing: 8
    implicitHeight: view.implicitHeight + (failure.visible ? failure.implicitHeight + spacing : 0)
    Native.MarkdownView {
        id: view
        Layout.fillWidth: true
        Layout.preferredHeight: view.implicitHeight
        darkMode: Theme.dark
        foreground: Theme.ink
        codeBackground: Theme.canvas
        accent: Theme.accent
        selectionBackground: Theme.accent
        selectionForeground: Theme.onAccent
        baseFontSize: 20
        TapHandler {
            enabled: view.recalledParts.length > 0
            gesturePolicy: TapHandler.DragThreshold
            onTapped: point => {
                const index = view.partAt(point.position)
                if (index < 0) return
                const target = view.partTargets[index]
                if (target && point.position.x >= target.x && point.position.x < target.x + view.baseFontSize
                        && Math.abs(point.position.y - target.y) <= view.baseFontSize / 2) return
                pane.partToggled(index)
            }
        }
        Repeater {
            model: view.recalledParts.length ? view.partTargets : []
            delegate: CheckBox {
                id: part
                required property int index
                required property var modelData
                objectName: "answerPart" + index
                x: modelData.x
                y: modelData.y - height / 2
                width: view.baseFontSize
                height: width
                padding: 0
                Accessible.name: modelData.label
                checked: !!view.recalledParts[index]
                nextCheckState: () => checkState
                onClicked: pane.partToggled(index)
                onActiveFocusChanged: if (activeFocus) pane.partFocused(modelData.y)
                indicator: Rectangle {
                    anchors.fill: parent
                    anchors.margins: 1
                    radius: 3
                    border.color: part.activeFocus || part.hovered ? Theme.ink : Theme.accent
                    border.width: part.activeFocus ? 3 : 1
                    color: part.checked ? Theme.accent : Theme.canvas
                    Icon {
                        anchors.centerIn: parent
                        width: parent.width - 4
                        height: width
                        kind: "check"
                        visible: part.checked
                        stroke: Theme.onAccent
                    }
                }
            }
        }
        onContextMenuRequested: (x, y) => selectionMenu.popup(x, y)
        AppMenu {
            id: selectionMenu
            AppMenuItem { text: "Copy"; glyph: "copy"; enabled: view.hasSelection; onTriggered: view.copySelection() }
            AppMenuItem { text: "Select all"; glyph: "select-all"; onTriggered: view.selectAll() }
        }
    }
    ErrorBlock {
        id: failure
        message: view.renderError
        textSize: 12
        Layout.fillWidth: true
    }
}
