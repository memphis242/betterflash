pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: menu
    required property var editor
    required property Flickable viewport
    readonly property rect first: editor.selectionActions ? editor.positionToRectangle(editor.selectionStart) : Qt.rect(0, 0, 0, 0)
    readonly property rect last: editor.selectionActions ? editor.positionToRectangle(editor.selectionEnd) : Qt.rect(0, 0, 0, 0)
    readonly property real topEdge: viewport.contentY + 4
    readonly property real bottomEdge: viewport.contentY + viewport.height - 4
    readonly property bool above: first.y - height - 6 >= topEdge
    visible: editor.selectionActions && editor.activeFocus && !editor.readOnly
             && !viewport.moving && last.y + last.height >= topEdge && first.y <= bottomEdge
    z: 2
    width: Math.max(0, Math.min(editor.width - 8, 318))
    height: 46
    x: Math.round((editor.width - width) / 2)
    y: Math.round(above ? first.y - height - 6
        : Math.min(bottomEdge - height, last.y + last.height + 30))
    color: Theme.surfaceRaised
    border.color: Theme.rule
    radius: 8

    component ActionButton: AppButton {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.preferredWidth: implicitWidth
        Layout.fillHeight: true
        focusPolicy: Qt.NoFocus
        padding: 4
        font.pixelSize: 13
        outline: Theme.transparent
    }
    RowLayout {
        anchors.fill: parent
        anchors.margins: 2
        spacing: 0
        ActionButton { text: "Cut"; onClicked: menu.editor.cut() }
        ActionButton { text: "Copy"; onClicked: menu.editor.copy() }
        ActionButton { text: "Paste"; enabled: menu.editor.canPaste; onClicked: menu.editor.paste() }
        ActionButton { text: "Select all"; onClicked: menu.editor.selectAll() }
        GlyphButton {
            objectName: "editorKeyboardButton"
            glyph: "keyboard"
            hint: "Show keyboard for the current selection"
            focusPolicy: Qt.NoFocus
            onClicked: menu.editor.requestKeyboard()
        }
    }
}
