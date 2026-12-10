import QtQuick
import QtQuick.Controls

TextEdit {
    id: reportText

    TextEditingMenu {
        id: selectionMenu
        editor: reportText
    }

    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: eventPoint => {
            const overlay = reportText.Overlay.overlay
            const position = reportText.mapToItem(overlay, eventPoint.position.x, eventPoint.position.y)
            selectionMenu.popup(overlay, position.x, position.y)
        }
    }
}
