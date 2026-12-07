import QtQuick
import QtQuick.Controls

ProgressBar {
    id: control
    implicitHeight: 10
    padding: 0

    background: Rectangle {
        radius: height / 2
        color: Theme.canvas
        border.color: Theme.rule
    }

    contentItem: Item {
        clip: true
        Rectangle {
            id: fill
            height: parent.height
            radius: height / 2
            color: Theme.success
            width: parent.width * (control.indeterminate ? 0.30 : control.visualPosition)
            x: control.indeterminate && Theme.reducedMotion ? (parent.width - width) / 2 : 0

            NumberAnimation on x {
                running: control.visible && control.indeterminate && !Theme.reducedMotion
                from: -fill.width
                to: control.availableWidth
                duration: 1800
                loops: Animation.Infinite
            }
        }
    }
}
