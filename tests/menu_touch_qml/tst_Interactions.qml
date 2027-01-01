import QtQuick
import QtQuick.Controls
import QtTest
import "."

Item {
    width: 460
    height: 600
    property int activations: 0
    ToolButton {
        id: trigger
        width: 44
        height: 44
        onClicked: actions.toggleFromButton()
        AppMenu {
            id: actions
            y: trigger.height
            AppMenuItem { text: "Action"; onTriggered: activations++ }
        }
    }
    Component {
        id: menuComponent
        AppMenu {
            width: 330
            height: 160
            AppMenuItem { objectName: "first"; text: "First action"; onTriggered: activations++ }
            AppMenuItem { objectName: "second"; text: "Second action"; onTriggered: activations++ }
            AppMenuItem { text: "Third action"; onTriggered: activations++ }
            AppMenuItem { text: "Fourth action"; onTriggered: activations++ }
            AppMenuItem { text: "Fifth action"; onTriggered: activations++ }
            AppMenuItem { text: "Sixth action"; onTriggered: activations++ }
        }
    }
    TestCase {
        name: "MenuTouchInteractions"
        when: windowShown
        property var menu: null
        property var first: null
        function init() {
            activations = 0
            menu = createTemporaryObject(menuComponent, parent)
            verify(menu !== null)
            first = findChild(menu, "first")
            verify(first !== null)
            for (let index = 0; index < menu.count; ++index) {
                const entry = menu.itemAt(index)
                if (entry.tapOnly !== undefined) entry.tapOnly = true
            }
            menu.popup(40, 80)
            tryCompare(menu, "opened", true)
        }
        function cleanup() { menu.close() }
        function test_outsideClickDismissesButtonMenu() {
            menu.close()
            tryCompare(menu, "visible", false)
            mouseClick(trigger)
            tryCompare(actions, "opened", true)
            mouseClick(parent, 440, 580)
            tryCompare(actions, "visible", false)
            compare(activations, 0)
        }
        function test_triggerToggles() {
            menu.close()
            tryCompare(menu, "visible", false)
            for (const expected of [true, false, true, false]) {
                const tap = touchEvent(trigger)
                tap.press(0, trigger, 20, 20).commit()
                tap.release(0, trigger, 20, 20).commit()
                tryCompare(actions, "visible", expected, 500)
            }
            compare(activations, 0)
        }
        function test_dragDoesNotActivate() {
            mousePress(first, 45, first.height / 2)
            mouseMove(first, 180, first.height / 2, 30)
            mouseRelease(first, 180, first.height / 2)
            compare(activations, 0)
            compare(menu.visible, true)
        }
        function test_holdDoesNotActivate() {
            mousePress(first, 45, first.height / 2)
            wait(900)
            mouseRelease(first, 45, first.height / 2)
            compare(activations, 0)
            compare(menu.visible, true)
        }
        function test_touchSwipeScrollsWithoutActivation() {
            const list = menu.contentItem
            const touch = touchEvent(list)
            touch.press(0, list, 70, 115).commit()
            wait(30)
            touch.move(0, list, 70, 75).commit()
            wait(30)
            touch.move(0, list, 70, 20).commit()
            touch.release(0, list, 70, 20).commit()
            tryVerify(() => list.contentY > 0)
            compare(activations, 0)
            compare(menu.visible, true)
        }
        function test_tapActivatesOnce() {
            mouseClick(first, 45, first.height / 2)
            compare(activations, 1)
            tryCompare(menu, "visible", false)
        }
    }
}
