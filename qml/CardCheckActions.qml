import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

GridLayout {
    id: actions
    signal checkRequested(string mode)
    required property bool keyboardContext
    function bindingHint(action) {
        const binding = shortcuts.displayBindings[action]
        return binding ? " (" + binding + ")" : ""
    }
    Instantiator {
        model: ["correctness", "completeness"]
        delegate: Shortcut {
            required property string modelData
            sequence: shortcuts.bindings[modelData === "correctness" ? "editorCorrectness" : "editorCompleteness"] || ""
            enabled: actions.visible && actions.enabled && actions.keyboardContext && !cardChecker.busy
            autoRepeat: false
            onActivated: actions.checkRequested(modelData)
        }
    }
    columns: width < 360 ? 1 : 2
    columnSpacing: 10
    rowSpacing: 8
    ModelCacheControl {
        operation: cardChecker
        Layout.fillWidth: true
        Layout.columnSpan: actions.columns
    }
    AppButton {
        fill: Theme.checkActionFill
        hoverFill: Theme.checkActionHover
        outline: Theme.checkActionOutline
        focusOutline: Theme.checkActionOutline
        foreground: Theme.checkActionInk
        objectName: "checkCardCorrectness"
        text: "Check correctness"
        hint: "Ask the configured model to check facts, logic, and whether the answer is correct. Uses this unsaved draft." + actions.bindingHint("editorCorrectness")
        Layout.fillWidth: true
        onClicked: actions.checkRequested("correctness")
    }
    AppButton {
        fill: Theme.completenessActionFill
        hoverFill: Theme.completenessActionHover
        outline: Theme.completenessActionOutline
        focusOutline: Theme.completenessActionOutline
        foreground: Theme.completenessActionInk
        objectName: "checkCardCompleteness"
        text: "Check completeness"
        hint: "Ask the configured model to identify missing parts, qualifications, or partial truths within this card's scope. Uses this unsaved draft." + actions.bindingHint("editorCompleteness")
        Layout.fillWidth: true
        onClicked: actions.checkRequested("completeness")
    }
}
