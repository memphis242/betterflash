import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import BetterFlash.Native 1.0 as Native

ColumnLayout {
    id: picker

    required property var binding
    required property string endpoint
    required property string category
    required property string modelName
    property string categoryLabel: "remote model"
    property string remoteApi: "openai"
    property string workspaceId: ""
    property string draftModelName: modelName
    property bool restoringEditor: false
    property string lastCommittedModel: modelName
    // The provider catalog is populated only after an explicit fetch. Keep the
    // configured model as a stable choice until that catalog is available.
    // Use lastCommittedModel rather than the live draft so typing never
    // rebuilds the ComboBox model or moves the caret.
    readonly property var modelOptions: {
        if (catalog.models.length > 0)
            return catalog.models

        const configured = String(lastCommittedModel || modelName || "").trim()
        return configured.length > 0 ? [configured] : []
    }
    readonly property bool dialogOpen: modelEditor.popup.visible
    readonly property bool editorActiveFocus: modelEditor.activeFocus
        || modelEditor.popup.visible
        || modelEditor.contentItem && modelEditor.contentItem.activeFocus

    signal modelEdited(string model)

    Layout.minimumWidth: 0
    spacing: 7
    Layout.fillWidth: true

    function restoreEditorDraft() {
        if (!modelEditor || modelEditor.editText === draftModelName)
            return
        restoringEditor = true
        modelEditor.editText = draftModelName
        restoringEditor = false
    }

    function commitEditorText() {
        if (restoringEditor)
            return
        const entered = String(draftModelName || "").trim()
        if (entered.length === 0 || entered === lastCommittedModel)
            return
        draftModelName = entered
        lastCommittedModel = entered
        modelEdited(entered)
    }

    Native.RemoteModelCatalog {
        id: catalog
        apiKey: picker.binding
        endpoint: picker.endpoint
        category: picker.category
        remoteApi: picker.remoteApi
        workspaceId: picker.workspaceId
        active: picker.visible && picker.enabled
    }

    Label {
        text: "Remote model"
        color: Theme.inkMuted
        font.pixelSize: 15
        Layout.fillWidth: true
    }

    GridLayout {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        columns: picker.width < 500 ? 1 : 2
        rowSpacing: 8
        columnSpacing: 10

        AppComboBox {
            id: modelEditor
            Layout.minimumWidth: 0
            inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
            Accessible.name: "Remote model"
            Layout.fillWidth: true
            editable: true
            model: picker.modelOptions
            // Keep the popup's selected row tied to the committed provider
            // model. A catalog refresh must not select its first row, and a
            // manually entered model remains unselected when absent from the
            // fetched catalog.
            currentIndex: picker.modelOptions.indexOf(String(picker.lastCommittedModel || "").trim())
            font.pixelSize: 17
            comboHint: "Choose a fetched model or type a provider model identifier"

            Binding {
                target: modelEditor
                property: "editText"
                value: picker.draftModelName
                when: !modelEditor.activeFocus
            }

            onModelChanged: Qt.callLater(picker.restoreEditorDraft)

            onActivated: index => {
                if (index < 0 || index >= model.length)
                    return
                const selected = String(model[index]).trim()
                if (selected.length > 0) {
                    picker.draftModelName = selected
                    picker.lastCommittedModel = selected
                    picker.modelEdited(selected)
                }
            }
            onAccepted: {
                picker.commitEditorText()
            }
        }

        Connections {
            target: modelEditor.contentItem
            function onTextEdited() {
                if (!picker.restoringEditor)
                    picker.draftModelName = String(modelEditor.contentItem.text || "")
            }
            function onEditingFinished() {
                picker.commitEditorText()
            }
        }

        Connections {
            target: modelEditor.popup
            function onVisibleChanged() {
                if (modelEditor.popup.visible && catalog.models.length === 0 && !catalog.busy)
                    catalog.fetch()
            }
        }

        ModelActionButton {
            Layout.alignment: Qt.AlignRight
            Layout.maximumWidth: picker.width
            actionKind: "download"
            text: catalog.busy ? "Cancel fetch" : "Fetch models"
            enabled: picker.enabled && picker.binding !== null && picker.binding !== undefined
            hint: catalog.busy ? "Cancel the model list request"
                : catalog.categoryHint.length > 0 ? catalog.categoryHint
                : "Fetch available models for this remote endpoint"
            onClicked: catalog.busy ? catalog.cancel() : catalog.fetch()
        }
    }

    ErrorBlock {
        message: catalog.error
        details: catalog.errorDetail
        textSize: 14
        Layout.fillWidth: true
    }
    Label {
        visible: !catalog.error && catalog.status.length > 0
        text: catalog.status
        textFormat: Text.PlainText
        color: Theme.inkMuted
        font.pixelSize: 14
        wrapMode: Text.Wrap
        Layout.fillWidth: true
    }

    onVisibleChanged: if (!visible && modelEditor.popup.visible) modelEditor.popup.close()

    onModelNameChanged: if (!editorActiveFocus) {
        draftModelName = modelName
        lastCommittedModel = modelName
        restoreEditorDraft()
    }
}
