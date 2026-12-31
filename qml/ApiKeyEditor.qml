import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: editor

    required property var binding
    property string credentialLabel: "API key"
    property string saveAction: "Save key"
    property string clearAction: "Clear stored key"
    property string transientError: ""
    readonly property bool phone: Qt.platform.os === "android"
    readonly property bool dialogOpen: status.dialogOpen || keyPicker.visible || keyEntry.visible
    readonly property bool usingOwnKey: !binding || !binding.reusingKey
    readonly property string selectionIdentity: binding
        ? String(binding.ownKeyId) + "|" + String(binding.selectedKeyId)
        : ""

    Layout.minimumWidth: 0
    implicitWidth: 420
    spacing: 10

    function clearSecretDraft() {
        if (secretField)
            secretField.clear()
        if (phoneField)
            phoneField.clear()
    }

    function saveDraft(field) {
        if (!editor.enabled || !editor.binding || !field.text.trim().length)
            return
        if (!editor.binding.saveKey(field.text.trim())) {
            editor.transientError = editor.binding.error || "KEY_SAVE_FAILED: The credential could not be saved."
            return
        }
        editor.clearSecretDraft()
        editor.transientError = ""
        if (keyEntry.visible)
            keyEntry.close()
    }

    function selectedChoice() {
        const choices = editor.binding ? (editor.binding.keyChoices || []) : []
        for (let i = 0; i < choices.length; ++i) {
            if (choices[i].id === editor.binding.selectedKeyId)
                return choices[i]
        }
        return null
    }

    function choiceName(choice) {
        if (!choice)
            return "New " + editor.credentialLabel.toLowerCase()
        if (choice.source && choice.source.length > 0)
            return choice.source + "-api-key"
        return choice.name || "Saved API key"
    }

    function choiceTitle(choice) {
        if (choice && editor.binding && choice.id === editor.binding.ownKeyId)
            return "This feature's key / enter a new " + editor.credentialLabel.toLowerCase()
        return editor.choiceName(choice)
    }

    function repositionKeyPicker() {
        if (!Overlay.overlay)
            return
        const anchor = editor.phone ? sourceButton : secretField
        const fieldTopLeft = anchor.mapToItem(Overlay.overlay, 0, 0)
        const editorTopLeft = editor.mapToItem(Overlay.overlay, 0, 0)
        const margin = 12
        keyPicker.width = Math.min(editor.width, Overlay.overlay.width - 2 * margin)
        const popupX = Math.max(margin, Math.min(editor.phone ? editorTopLeft.x : fieldTopLeft.x, Overlay.overlay.width - keyPicker.width - margin))
        const below = fieldTopLeft.y + anchor.height + 4
        const above = fieldTopLeft.y - keyPicker.height - 4
        const popupY = below + keyPicker.height <= Overlay.overlay.height - margin
            ? below
            : Math.max(margin, above)
        keyPicker.x = popupX - editorTopLeft.x
        keyPicker.y = popupY - editorTopLeft.y
    }

    function openKeyPicker(fromKeyboard) {
        if (!editor.binding)
            return
        if (editor.phone)
            Qt.inputMethod.hide()
        keyPicker.open()
        Qt.callLater(editor.repositionKeyPicker)
        keyPickerList.currentIndex = Math.max(0, editor.selectedIndex())
        if (fromKeyboard)
            keyPickerList.forceActiveFocus()
    }

    function selectedIndex() {
        if (!editor.binding)
            return -1
        const choices = editor.binding.keyChoices || []
        for (let i = 0; i < choices.length; ++i) {
            if (choices[i].id === editor.binding.selectedKeyId)
                return i
        }
        return -1
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 10
        Label {
            text: editor.credentialLabel
            Layout.minimumWidth: 0
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            color: Theme.inkMuted
            font.family: Theme.uiFont
            font.pixelSize: 15
            Layout.fillWidth: true
        }
        AppButton {
            id: sourceButton
            text: editor.width < 380 ? "Reuse key" : "Reuse saved key"
            glyph: "chevron"
            hint: "Choose a saved key or enter a new key for this service"
            foreground: Theme.ink
            fill: Theme.transparent
            hoverFill: Theme.accentSoft
            outline: Theme.rule
            font.pixelSize: 15
            onClicked: {
                if (keyPicker.visible)
                    keyPicker.close()
                else
                    editor.openKeyPicker(true)
            }
        }
    }

    TextField {
        id: secretField
        visible: !editor.phone
        Layout.minimumWidth: 0
        inputMethodHints: Qt.ImhHiddenText | Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
        Layout.fillWidth: true
        echoMode: TextInput.Password
        placeholderText: editor.binding && editor.binding.hasKey
            ? "Using " + editor.binding.keyName + " - type a new key for this feature"
            : "Paste a new " + editor.credentialLabel.toLowerCase()
        font.pixelSize: 17
        selectByMouse: true
        onVisibleChanged: if (!visible) text = ""
        onTextChanged: if (activeFocus && keyPicker.visible)
            keyPicker.close()
        onAccepted: editor.saveDraft(secretField)
        Keys.onPressed: event => {
            if (event.key === Qt.Key_Down) {
                if (!keyPicker.visible)
                    editor.openKeyPicker(true)
                else
                    keyPickerList.forceActiveFocus()
                event.accepted = true
            } else if (event.key === Qt.Key_Escape && keyPicker.visible) {
                keyPicker.close()
                event.accepted = true
            }
        }
    }

    function returnFocus() {
        if (editor.phone)
            sourceButton.forceActiveFocus()
        else
            secretField.forceActiveFocus()
    }

    Dialog {
        id: keyEntry
        parent: Overlay.overlay
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape
        width: Math.min(500, parent ? parent.width - 24 : 500)
        x: parent ? (parent.width - width) / 2 : 0
        y: parent ? parent.SafeArea.margins.top + 12 : 12
        padding: 14
        background: Rectangle { color: Theme.surface; border.color: Theme.rule; radius: 10 }
        Overlay.modal: Rectangle { color: Theme.scrim }
        onOpened: {
            phoneField.forceActiveFocus()
            Qt.inputMethod.show()
        }
        onClosed: {
            phoneField.clear()
            Qt.inputMethod.hide()
        }
        contentItem: ColumnLayout {
            spacing: 12
            Label {
                text: editor.credentialLabel
                color: Theme.ink
                font.pixelSize: 17
                font.bold: true
                Layout.fillWidth: true
                wrapMode: Text.Wrap
            }
            TextField {
                id: phoneField
                Layout.minimumWidth: 0
                Layout.fillWidth: true
                implicitHeight: 48
                padding: 10
                color: Theme.ink
                font.family: Theme.monoFont
                font.pixelSize: 16
                Accessible.name: editor.credentialLabel
                placeholderText: "Paste a new key"
                echoMode: TextInput.Password
                passwordMaskDelay: 0
                inputMethodHints: Qt.ImhHiddenText | Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                background: Rectangle {
                    radius: 5
                    color: Theme.editorField
                    border.color: phoneField.activeFocus ? Theme.accent : Theme.rule
                    border.width: phoneField.activeFocus ? 2 : 1
                }
                onAccepted: editor.saveDraft(phoneField)
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton { text: "Cancel"; onClicked: keyEntry.close() }
                AppButton {
                    text: editor.saveAction
                    primary: true
                    enabled: editor.enabled && !!editor.binding && phoneField.text.trim().length > 0
                    onClicked: editor.saveDraft(phoneField)
                }
            }
            Label {
                visible: text.length > 0
                text: editor.transientError
                textFormat: Text.PlainText
                color: Theme.error
                Layout.fillWidth: true
                wrapMode: Text.Wrap
            }
        }
    }

    Popup {
        id: keyPicker
        parent: editor
        modal: false
        focus: false
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        padding: 6
        onClosed: keyPickerList.currentIndex = -1
        onHeightChanged: if (visible) Qt.callLater(editor.repositionKeyPicker)

        background: Rectangle {
            color: Theme.comboPopupFill
            border.color: Theme.rule
            border.width: 1
            radius: 6
        }

        contentItem: ListView {
            id: keyPickerList
            implicitHeight: Math.min(contentHeight, 290, Overlay.overlay ? Overlay.overlay.height * 0.55 : 290)
            clip: true
            spacing: 3
            boundsBehavior: Flickable.StopAtBounds
            model: editor.binding ? (editor.binding.keyChoices || []) : []
            keyNavigationEnabled: true
            highlightFollowsCurrentItem: true
            footer: Label {
                visible: keyPickerList.count === 0
                width: keyPickerList.width
                height: visible ? implicitHeight : 0
                padding: 12
                text: editor.binding && String(editor.binding.error).startsWith("KEY_LOADING:")
                    ? "Loading saved keys..."
                    : "No compatible saved keys. Continue typing a new key in the field."
                textFormat: Text.PlainText
                color: Theme.inkMuted
                font.pixelSize: 14
                wrapMode: Text.Wrap
            }
            delegate: Item {
                id: keyRow
                required property var modelData
                required property int index
                readonly property var choice: modelData
                width: keyPickerList.width
                implicitHeight: Math.max(58, choiceDetails.implicitHeight + 14)

                Rectangle {
                    anchors.fill: parent
                    radius: 4
                    color: keyRow.choice.selected || keyMouse.containsMouse || keyPickerList.currentIndex === keyRow.index
                        ? Theme.comboOptionHover : Theme.comboPopupFill
                    border.width: keyRow.choice.selected || keyPickerList.currentIndex === keyRow.index ? 1 : 0
                    border.color: Theme.accent
                }

                Column {
                    id: choiceDetails
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 12
                    anchors.topMargin: 7
                    anchors.bottomMargin: 6
                    spacing: 2

                    Label {
                        width: parent.width
                        text: editor.choiceTitle(keyRow.choice)
                        textFormat: Text.PlainText
                        color: Theme.ink
                        font.family: Theme.uiFont
                        font.pixelSize: 15
                        font.weight: keyRow.choice.selected ? Font.DemiBold : Font.Normal
                        wrapMode: Text.Wrap
                    }
                    Label {
                        width: parent.width
                        text: (keyRow.choice.sourcePage || keyRow.choice.name || "Saved key")
                            + (keyRow.choice.origin ? " • " + keyRow.choice.origin : "")
                            + (keyRow.choice.available === false
                                && !(editor.binding && keyRow.choice.id === editor.binding.ownKeyId)
                                ? " • Unavailable" : "")
                        textFormat: Text.PlainText
                        color: keyRow.choice.available === false
                            && !(editor.binding && keyRow.choice.id === editor.binding.ownKeyId)
                            ? Theme.warning : Theme.inkMuted
                        font.family: Theme.contentFont
                        font.pixelSize: 13
                        wrapMode: Text.Wrap
                    }
                }

                MouseArea {
                    id: keyMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: {
                        if (editor.binding && editor.binding.selectKey(keyRow.choice.id)) {
                            editor.clearSecretDraft()
                            editor.transientError = ""
                            keyPicker.close()
                            editor.returnFocus()
                        } else if (editor.binding) {
                            editor.transientError = editor.binding.error || "KEY_SOURCE_REJECTED: Choose a compatible saved key."
                        }
                    }
                }
            }
            Keys.onPressed: event => {
                if (event.key === Qt.Key_Escape) {
                    keyPicker.close()
                    editor.returnFocus()
                    event.accepted = true
                } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) {
                    const choices = editor.binding ? (editor.binding.keyChoices || []) : []
                    if (currentIndex >= 0 && currentIndex < choices.length) {
                        if (editor.binding.selectKey(choices[currentIndex].id)) {
                            editor.clearSecretDraft()
                            editor.transientError = ""
                            keyPicker.close()
                            editor.returnFocus()
                        }
                    }
                    event.accepted = true
                }
            }
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: 8

        Flow {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            spacing: 10
            AppButton {
                text: editor.phone ? (editor.usingOwnKey && editor.binding && editor.binding.hasKey ? "Replace key" : "Enter key") : editor.saveAction
                hint: "Save a new key for this feature without changing the selected shared key"
                enabled: !!editor.binding && (editor.phone || secretField.text.trim().length > 0)
                onClicked: {
                    if (editor.phone) {
                        keyPicker.close()
                        editor.transientError = ""
                        keyEntry.open()
                    } else {
                        editor.saveDraft(secretField)
                    }
                }
            }
            AppButton {
                text: editor.phone ? "Clear key" : editor.clearAction
                visible: !!editor.binding && !editor.binding.reusingKey
                    && (editor.binding.hasKey || editor.binding.storageState === "removal-failed" || editor.binding.storageState === "load-failed")
                onClicked: {
                    if (!editor.binding.clearKey())
                        editor.transientError = editor.binding.error || "KEY_CLEAR_FAILED: The saved credential could not be removed."
                    else
                        editor.clearSecretDraft()
                }
            }
        }
    }

    ApiKeyStatus {
        id: status
        Layout.fillWidth: true
        storageState: editor.binding ? editor.binding.storageState : "loading"
        storageStatus: editor.binding ? editor.binding.storageStatus : ""
        hasKey: editor.binding ? editor.binding.hasKey : false
        reusingKey: editor.binding ? editor.binding.reusingKey : false
        keyName: editor.binding ? editor.binding.keyName : ""
        sourcePage: editor.binding ? editor.binding.sourcePage : ""
        showProviderScope: true
        credentialLabel: editor.credentialLabel
        saveAction: editor.saveAction
        clearAction: editor.phone ? "Clear key" : editor.clearAction
    }

    ErrorBlock {
        id: errorLabel
        message: editor.binding && editor.binding.error ? editor.binding.error : editor.transientError
        textSize: 14
        Layout.fillWidth: true
    }

    Connections {
        target: editor.binding
        function onChanged() {
            if (!editor.binding || !editor.binding.error)
                editor.transientError = ""
        }
    }

    onSelectionIdentityChanged: {
        clearSecretDraft()
        if (keyEntry && keyEntry.visible)
            keyEntry.close()
    }
    onEnabledChanged: if (!enabled && keyEntry && keyEntry.visible) keyEntry.close()
    onBindingChanged: {
        clearSecretDraft()
        if (keyPicker.visible)
            keyPicker.close()
    }
    onVisibleChanged: if (!visible) {
        if (keyEntry && keyEntry.visible) keyEntry.close()
        clearSecretDraft()
        if (keyPicker.visible)
            keyPicker.close()
    }
}
