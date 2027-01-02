import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtCore

Item {
    id: settingsPage
    readonly property bool compact: width < 650
    required property var ui
    readonly property bool modalDialogOpen: resetSyncDialog.visible || tokenDialog.visible || transferDialog.visible || voiceSettings.dialogOpen || aiKeyEditor.dialogOpen || aiModelPicker.dialogOpen
        || syncKeyStatus.dialogOpen || searchSettings.dialogOpen || webSearchSettings.dialogOpen || syncNoticeDialog.visible || conflictDialog.visible || typographyComparison.visible
    ApiKeyTransferDialog { id: transferDialog }
    SyncTokenDialog { id: tokenDialog }
    SyncResetDialog { id: resetSyncDialog }
    Connections {
        target: sync
        function onConnectionReset() {
            settingsPage.syncTokenDraft = ""
            syncTokenField.text = Qt.binding(() => settingsPage.syncTokenDraft)
            syncEndpointInline.text = Qt.binding(() => sync.endpoint)
            syncEndpointInline.confirmation = ""
            syncEndpointInline.saveError = ""
            Qt.callLater(() => {
                if (settingsPage.section === 4)
                    settingsScroll.revealRange(syncEndpointInline, saveConnection)
            })
        }
    }
    SyncConflictDialog { id: conflictDialog; ui: settingsPage.ui }
    TypographyComparisonDialog { id: typographyComparison; ui: settingsPage.ui }
    component SettingsButton: AppButton { font.pixelSize: 16 }
    component SettingsCombo: AppComboBox { font.pixelSize: 17 }
    component SettingsSwitch: AppSwitch { font.pixelSize: 16 }
    component SettingsError: ErrorBlock { textSize: 16 }

    readonly property var voiceController: voice
    readonly property var languageController: ai
    property int section: ui.settingsSection()
    onSectionChanged: {
        ui.setSettingsSection(section)
        if (section !== 2) {
            voiceKeyDraft = ""
            if (voiceSettings)
                voiceSettings.clearSecretDraft()
        }
        if (section !== 4) syncTokenDraft = ""
    }
    readonly property var sections: ["Appearance", "Keyboard", "Voice Control", "Language model", "Sync", "Data", "Search", "Code rendering", "Review", "Web search", "Logging"]
    readonly property var sectionTitles: ["Appearance", "Key bindings", "Voice Control", "Language model", "Device sync", "Collection data", "Library search", "Code rendering", "Review", "Web search", "Logging"]
    property var sectionScrollPositions: ({})
    property var voiceTabScrollPositions: ({})
    property int aiPresetDraft: ai.remotePreset
    property string aiEndpointDraft: ai.endpoint
    property string aiEndpointError: ""
    readonly property bool aiPending: aiPresetDraft !== ai.remotePreset || aiEndpointDraft.trim() !== ai.endpoint

    function applyChatProvider(index, address) {
        aiKeyEditor.clearSecretDraft()
        if (!ai.selectRemotePreset(index, address)) {
            aiEndpointError = "Enter a valid HTTPS endpoint without credentials, query parameters or fragments. HTTP is allowed on localhost."
            return
        }
        aiEndpointError = ""
        aiPresetDraft = ai.remotePreset
        aiEndpointDraft = ai.endpoint
        aiModelDraft = ai.model
    }
    property string aiModelDraft: ai.model
    property string aiWorkspaceDraft: ai.workspaceId
    property string voiceKeyDraft: ""
    Settings { id: voicePreferences; category: "voiceSettings"; property int selectedTab: 0 }
    property int voiceTabIndex: voicePreferences.selectedTab
    onVoiceTabIndexChanged: voicePreferences.selectedTab = Math.max(0, Math.min(1, voiceTabIndex))
    property string syncTokenDraft: ""
    property string syncNoticeRevision: ""
    property string exportDestinationDraft: ""
    onVisibleChanged: if (!visible) {
        voiceKeyDraft = ""
        if (voiceSettings)
            voiceSettings.clearSecretDraft()
        syncTokenDraft = ""
    }

    Connections {
        target: ai
        function onConfigurationChanged() {
            if (!settingsPage.aiPending && !aiEndpointField.activeFocus)
                settingsPage.aiEndpointDraft = ai.endpoint
            if (!aiModelPicker.editorActiveFocus) settingsPage.aiModelDraft = ai.model;
            if (!aiWorkspaceField.activeFocus) settingsPage.aiWorkspaceDraft = ai.workspaceId;
        }
    }

    function selectSection(index) {
        if (index < 0 || index >= sections.length || index === section)
            return;
        const positions = Object.assign({}, sectionScrollPositions);
        positions[section] = settingsScroll.contentItem.contentY;
        sectionScrollPositions = positions;
        section = index;
        Qt.callLater(function () {
            if (settingsPage.section !== index)
                return;
            const viewport = settingsScroll.contentItem;
            viewport.contentY = Math.max(0, Math.min(settingsPage.sectionScrollPositions[index] || 0, viewport.contentHeight - viewport.height));
        });
    }

    function openConflictReview(entity, id) {
        conflictDialog.showCategory("open", entity || "", id || "")
    }

    function selectVoiceTab(index) {
        const next = Math.max(0, Math.min(1, index));
        const positions = Object.assign({}, voiceTabScrollPositions);
        positions[voiceTabIndex] = settingsScroll.contentItem.contentY;
        voiceTabScrollPositions = positions;
        voiceTabIndex = next;
        Qt.callLater(function () {
            const viewport = settingsScroll.contentItem;
            const saved = Number(settingsPage.voiceTabScrollPositions[next] || 0);
            viewport.contentY = Math.max(0, Math.min(saved, Math.max(0, viewport.contentHeight - viewport.height)));
        });
    }

    component ValueRow: ColumnLayout {
        property string label: ""
        property string value: ""
        spacing: 5
        Label {
            textFormat: Text.PlainText
            text: parent.label
            color: Theme.inkMuted
            font.pixelSize: 15
            Layout.fillWidth: true
        }
        Label {
            textFormat: Text.PlainText
            text: parent.value
            color: Theme.ink
            wrapMode: Text.Wrap
            Layout.fillWidth: true
            font.family: Theme.monoFont
            font.pixelSize: 17
        }
    }
    RowLayout {
        anchors.fill: parent
        anchors.margins: settingsPage.ui.gutter
        spacing: settingsPage.width < 650 ? 12 : 24

        ListView {
            id: sectionList
            visible: !settingsPage.compact
            objectName: "settingsSections"
            Layout.fillHeight: true
            Layout.preferredWidth: Math.max(108, Math.min(196, settingsPage.width * 0.23))
            Layout.minimumWidth: Layout.preferredWidth
            Layout.maximumWidth: Layout.preferredWidth
            model: settingsPage.sections
            currentIndex: settingsPage.section
            spacing: 6
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
            }

            function moveSelection(index) {
                const next = Math.max(0, Math.min(count - 1, index));
                settingsPage.selectSection(next);
                positionViewAtIndex(next, ListView.Contain);
                const item = itemAtIndex(next);
                if (item)
                    item.forceActiveFocus();
            }

            delegate: ItemDelegate {
                id: sectionButton
                required property int index
                required property string modelData
                readonly property bool selected: settingsPage.section === index
                width: sectionList.width
                implicitHeight: Math.max(50, sectionLabel.implicitHeight + 24)
                leftPadding: 14
                rightPadding: 12
                topPadding: 12
                bottomPadding: 12
                text: modelData
                Accessible.name: text
                Accessible.description: "Settings section"
                onClicked: settingsPage.selectSection(index)
                Keys.onUpPressed: sectionList.moveSelection(index - 1)
                Keys.onDownPressed: sectionList.moveSelection(index + 1)
                Keys.onPressed: event => {
                    switch (event.key) {
                    case Qt.Key_Home:
                        sectionList.moveSelection(0);
                        event.accepted = true;
                        break;
                    case Qt.Key_End:
                        sectionList.moveSelection(sectionList.count - 1);
                        event.accepted = true;
                        break;
                    }
                }
                contentItem: Label {
                    id: sectionLabel
                    text: sectionButton.text
                    textFormat: Text.PlainText
                    font.family: Theme.uiFont
                    font.pixelSize: settingsPage.width < 650 ? 13 : 15
                    font.weight: sectionButton.selected ? Font.DemiBold : Font.Normal
                    color: sectionButton.selected ? Theme.accent : Theme.inkMuted
                    wrapMode: Text.Wrap
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: 6
                    color: sectionButton.selected || sectionButton.hovered ? Theme.accentSoft : Theme.transparent
                    border.width: sectionButton.activeFocus ? 2 : 0
                    border.color: Theme.accent
                    Rectangle {
                        visible: sectionButton.selected
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: 3
                        height: parent.height - 18
                        radius: 1.5
                        color: Theme.accent
                    }
                }
            }
        }
        Rectangle {
            visible: sectionList.visible
            Layout.fillHeight: true
            Layout.preferredWidth: 1
            color: Theme.rule
        }
        ColumnLayout {
            id: settingsContent
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumWidth: 0
            spacing: settingsPage.compact ? 10 : 20
            SettingsCombo {
                visible: settingsPage.compact
                Layout.fillWidth: true
                Accessible.name: "Settings section"
                model: settingsPage.sectionTitles
                currentIndex: settingsPage.section
                onActivated: index => settingsPage.selectSection(index)
            }
            RowLayout {
                objectName: "settingsTopBar"
                visible: !settingsPage.compact || settingsPage.section === 1 || settingsPage.section === 2
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 12
                Label {
                    visible: !settingsPage.compact
                    text: settingsPage.sectionTitles[settingsPage.section] || "Settings"
                    textFormat: Text.PlainText
                    color: Theme.ink
                    font.family: Theme.contentFont
                    font.pixelSize: settingsPage.width < 650 ? 22 : 27
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    elide: Text.ElideRight
                    ToolTip.visible: truncated && titleHover.hovered
                    ToolTip.text: text
                    HoverHandler {
                        id: titleHover
                    }
                }
                SettingsSwitch {
                    objectName: "voiceEnabled"
                    visible: settingsPage.section === 2
                    text: "Enable Voice Control"
                    checked: settingsPage.voiceController.enabled
                    Layout.maximumWidth: Math.max(156, settingsContent.width * 0.5)
                    onToggled: settingsPage.voiceController.enabled = checked
                    ToolTip.visible: hovered
                    ToolTip.text: "Enable voice commands and spoken card review"
                }
                HelpButton {
                    visible: settingsPage.section === 2
                    label: "Voice Control"
                    topic: "voice-control"
                    onClicked: if (voiceSettings) voiceSettings.openHelp(topic)
                }
                SettingsButton {
                    objectName: "resetShortcuts"
                    visible: settingsPage.section === 1 && shortcuts.customized
                    text: settingsPage.width < 720 ? "Reset" : "Reset bindings"
                    hint: "Reset key bindings"
                    Layout.maximumWidth: Math.max(76, settingsContent.width * 0.45)
                    onClicked: shortcuts.reset()
                }
            }
            ColumnLayout {
                visible: settingsPage.section === 2
                Layout.fillWidth: true
                spacing: 5
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        text: "Listening mode"
                        color: Theme.ink
                        font.pixelSize: 16
                    }
                    AppComboBox {
                        objectName: "voiceReviewMode"
                        font.pixelSize: 17
                        Layout.preferredWidth: Math.min(260, settingsContent.width * 0.52)
                        model: ["Keyboard trigger", "Always on"]
                        currentIndex: settingsPage.voiceController.reviewMode === "always-on" ? 1 : 0
                        onActivated: settingsPage.voiceController.reviewMode = currentIndex === 1 ? "always-on" : "trigger"
                        enabled: !settingsPage.voiceController.modelTestBusy
                            && !settingsPage.voiceController.sttTestBusy
                            && !settingsPage.voiceController.ttsTestBusy
                            && (!settingsPage.voiceController.customSttTests
                                || (!settingsPage.voiceController.customSttTests.busy
                                    && !settingsPage.voiceController.customSttTests.recording))
                        Accessible.name: "Listening mode"
                        ToolTip.visible: modeHover.hovered
                        ToolTip.text: enabled
                            ? "Choose whether Voice Control listens continuously or waits for a trigger"
                            : "Listening mode cannot change during a model test or recording"
                        HoverHandler { id: modeHover }
                    }
                    Item {
                        Layout.fillWidth: true
                    }
                }
                Label {
                    text: settingsPage.voiceController.reviewMode === "always-on"
                        ? "Voice Control listens between utterances while it is enabled."
                        : shortcuts.displayBindings.microphone
                            ? "Press " + shortcuts.displayBindings.microphone + " to speak once. Press again to cancel."
                            : "Assign a microphone shortcut in Settings > Key bindings."
                    color: Theme.inkMuted
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
            }
            VoiceSettingsTabs {
                id: voiceTabs
                visible: settingsPage.section === 2
                Layout.fillWidth: true
                currentIndex: settingsPage.voiceTabIndex
                onTabSelected: settingsPage.selectVoiceTab(index)
                styleIndex: 0
                // Keep the voice mode selector in the settings chrome while the
                // selected mode's content scrolls independently below it.
                z: 2
            }
            ScrollView {
                id: settingsScroll
                objectName: "settingsScroll"
                function revealSyncField() {
                    if (!visible || settingsPage.section !== 4) return
                    const field = syncEndpointInline.activeFocus ? syncEndpointInline
                        : syncTokenField.activeFocus ? syncTokenField : null
                    if (!field) return
                    const last = field === syncEndpointInline ? saveConnection : field
                    revealRange(field, last)
                }
                function revealRange(first, last) {
                    const viewport = contentItem
                    const top = first.mapToItem(viewport, 0, 0).y - 10
                    const bottom = last.mapToItem(viewport, 0, last.height).y + 10
                    const delta = Math.min(top, Math.max(0, bottom - viewport.height))
                    if (delta !== 0) {
                        viewport.cancelFlick()
                        viewport.contentY = Math.max(viewport.originY, Math.min(viewport.contentY + delta,
                            viewport.originY + viewport.contentHeight - viewport.height))
                    }
                }
                onHeightChanged: Qt.callLater(revealSyncField)
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                contentWidth: availableWidth
                clip: true
                ColumnLayout {
                    width: settingsScroll.availableWidth
                    spacing: 20
                    ColumnLayout {
                        visible: settingsPage.section === 0
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 16
                        ValueRow {
                            label: "Theme"
                            value: Theme.dark ? "Aubergine" : "Paper"
                            Layout.fillWidth: true
                        }
                        SettingsButton {
                            Layout.maximumWidth: settingsContent.width
                            text: Theme.dark ? "Switch to paper" : "Switch to aubergine"
                            onClicked: Theme.toggle()
                        }
                        Label {
                            textFormat: Text.PlainText
                            text: "Your theme choice is remembered on this device."
                            color: Theme.inkMuted
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                            font.pixelSize: 16
                        }
                        SettingsButton {
                            text: "Compare reading typefaces"
                            hint: "Compare proportional and monospace prose while keeping code distinct."
                            onClicked: typographyComparison.open()
                        }
                        SettingsSwitch {
                            objectName: "showUndoRedo"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: "Show Undo and Redo in the top bar"
                            checked: Theme.preferences.showUndoRedo
                            onToggled: Theme.preferences.showUndoRedo = checked
                            ToolTip.visible: hovered
                            ToolTip.text: Theme.phonePlatform ? "Keep the recent-action controls visible." : "Keep the recent-action controls visible. Their keyboard shortcuts remain available when hidden."
                        }
                        SettingsSwitch {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: "Reduce motion"
                            checked: Theme.reducedMotion
                            onToggled: Theme.preferences.reducedMotion = checked
                            ToolTip.visible: hovered
                            ToolTip.text: "Move directly to the active card without animating the review queue."
                        }
                    }
                    ColumnLayout {
                        visible: settingsPage.section === 1
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 12
                        Label {
                            textFormat: Text.PlainText
                            text: "Select a command to change its key combination. Review keys are active when a review has focus; editor keys apply while writing a card."
                            color: Theme.inkMuted
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                        KeyBindingsTable {
                            Layout.alignment: Qt.AlignLeft
                            Layout.maximumWidth: settingsContent.width
                            maxBodyHeight: Math.max(180, settingsScroll.availableHeight - 110)
                            commands: settingsPage.ui.shortcutCommands
                            bindings: shortcuts.displayBindings
                            onCommandActivated: settingsPage.ui.openRebind(action)
                        }
                    }
                    ColumnLayout {
                        visible: settingsPage.section === 2
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 18
                        VoiceSettings {
                            id: voiceSettings
                            Layout.fillWidth: true
                            voice: settingsPage.voiceController
                            ai: settingsPage.languageController
                            tabIndex: settingsPage.voiceTabIndex
                            onTabIndexChanged: settingsPage.voiceTabIndex = tabIndex
                        }
                    }
                    ColumnLayout {
                        visible: settingsPage.section === 3
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 18
                        SettingsButton {
                            objectName: "openUsbKeyTransfer"
                            visible: Qt.platform.os === "linux" || Qt.platform.os === "android"
                            text: keyTransfer.receiver ? "Receive API keys over USB" : "Transfer API keys to Android"
                            Layout.maximumWidth: parent.width
                            onClicked: transferDialog.open()
                        }
                        ModelCacheNotice { service: ai; Layout.fillWidth: true }
                        ModelSettingsSection {
                            id: aiModelSection
                            title: "Language model"
                        ModelLocationPicker {
                            id: aiProvider
                            currentIndex: ai.provider === "remote" ? 1 : 0
                            localHint: "Runs the language model on your machine and works offline after the model is downloaded."
                            remoteHint: "Sends language model requests to the configured cloud provider. A network connection and provider key are required."
                            onActivated: selectedIndex => {
                                if (typeof ai.provider !== "undefined")
                                    ai.provider = selectedIndex === 1 ? "remote" : "local"
                            }
                        }
                        Label { visible: aiProvider.currentIndex === 0; text: "Selected local model"; color: Theme.inkMuted; font.pixelSize: 15 }
                        SettingsCombo {
                            visible: aiProvider.currentIndex === 0
                            Layout.fillWidth: true
                            model: ["Automatic", "Gemma 4 E2B", "LFM 2.5 350M"]
                            currentIndex: ai.localProfile === "lfm" ? 2 : ai.localProfile === "gemma" ? 1 : 0
                            onActivated: if (typeof ai.localProfile !== "undefined") ai.localProfile = ["automatic", "gemma", "lfm"][currentIndex]
                        }
                        Label { visible: aiProvider.currentIndex === 0; text: "Acceleration"; color: Theme.inkMuted; font.pixelSize: 15 }
                        SettingsCombo {
                            visible: aiProvider.currentIndex === 0
                            Layout.fillWidth: true
                            model: ["Automatic", "CPU"]
                            currentIndex: ai.acceleration === "cpu" ? 1 : 0
                            onActivated: if (typeof ai.acceleration !== "undefined") ai.acceleration = ["automatic", "cpu"][currentIndex]
                            ToolTip.visible: hovered
                            ToolTip.text: "Use an available GPU automatically, or force CPU execution"
                        }
                        ValueRow {
                            visible: aiProvider.currentIndex === 0
                            label: "Local model"
                            value: ai.localModelLabel || ai.resolvedProfile || "Automatic hardware profile"
                            Layout.fillWidth: true
                        }
                        ProgressBar {
                            visible: aiProvider.currentIndex === 0 && ai.localDownloading
                            value: ai.localDownloadProgress
                            Layout.fillWidth: true
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: 10
                            ModelActionButton {
                                width: Math.min(implicitWidth, parent.width)
                                visible: aiProvider.currentIndex === 0
                                actionKind: "download"
                                text: ai.localDownloading ? "Cancel download" : ai.localModelReady ? "Verify model files" : "Download local model"
                                hint: "Download, verify, extract, and store the selected model for offline use. It is loaded into memory only when needed."
                                onClicked: ai.localDownloading ? ai.cancelLocalDownload() : ai.prepareLocalModel()
                            }
                            ModelActionButton {
                                width: Math.min(implicitWidth, parent.width)
                                actionKind: "test"
                                text: ai.testBusy ? "Testing..." : "Test model"
                                enabled: !ai.testBusy && !voice.modelTestBusy && (ai.provider === "remote" ? !settingsPage.aiPending : ai.localModelReady)
                                hint: settingsPage.aiPending && ai.provider === "remote" ? "Save the provider address before testing."
                                    : "Run a fresh language model check. Remote providers may charge for this request."
                                onClicked: if (typeof ai.testModel === "function") ai.testModel()
                            }
                        }
                        ModelStatus {
                            visible: aiProvider.currentIndex === 0
                            text: ai.localStatus || "Model files are not available"
                            state: ai.localDownloading ? "busy" : ai.localModelReady && !ai.localError && !ai.testError ? "ready" : ai.localModelReady ? "degraded" : "missing"
                            Layout.fillWidth: true
                        }
                        ValueRow {
                            visible: aiProvider.currentIndex === 0
                            label: "Execution device"
                            value: ai.acceleratorStatus
                            Layout.fillWidth: true
                        }
                        SettingsError {
                            visible: aiProvider.currentIndex === 0
                            message: ai.localError
                            details: ai.localErrorDetail
                            Layout.fillWidth: true
                        }
                        Label { visible: aiProvider.currentIndex === 1; text: "Provider"; color: Theme.inkMuted; font.pixelSize: 15 }
                        SettingsCombo {
                            id: chatProvider
                            visible: aiProvider.currentIndex === 1
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            model: ["Groq", "Google Gemini", "OpenAI", "Anthropic", "Custom (OpenAI)", "Custom (Anthropic)"]
                            currentIndex: settingsPage.aiPresetDraft
                            onActivated: index => {
                                if (index < 4) {
                                    settingsPage.applyChatProvider(index, "")
                                    return
                                }
                                aiKeyEditor.clearSecretDraft()
                                settingsPage.aiEndpointError = ""
                                settingsPage.aiPresetDraft = index
                                settingsPage.aiEndpointDraft = ai.customEndpoint(index === 5)
                            }
                            comboHint: "Google Gemini uses its OpenAI-compatible API. Custom providers must support the selected protocol."
                        }
                        Label {
                            visible: chatProvider.visible
                            text: settingsPage.aiPresetDraft >= 4 ? "Remote endpoint" : ai.endpoint
                            textFormat: Text.PlainText
                            color: Theme.inkMuted
                            font.pixelSize: 15
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            wrapMode: Text.Wrap
                        }
                        TextField {
                            id: aiEndpointField
                            visible: chatProvider.visible && settingsPage.aiPresetDraft >= 4
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: settingsPage.aiEndpointDraft
                            onTextEdited: {
                                settingsPage.aiEndpointDraft = text
                                settingsPage.aiEndpointError = ""
                            }
                            inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                            onAccepted: settingsPage.applyChatProvider(settingsPage.aiPresetDraft, text)
                            font.pixelSize: 17
                            placeholderText: "https://"
                            Accessible.name: "Remote endpoint"
                        }
                        SettingsError {
                            visible: aiEndpointField.visible && !!message
                            message: settingsPage.aiEndpointError
                            Layout.fillWidth: true
                        }
                        Flow {
                            visible: aiEndpointField.visible && settingsPage.aiPending
                            Layout.fillWidth: true
                            spacing: 8
                            SettingsButton {
                                text: "Save endpoint"
                                enabled: !!settingsPage.aiEndpointDraft.trim()
                                onClicked: settingsPage.applyChatProvider(settingsPage.aiPresetDraft, settingsPage.aiEndpointDraft)
                            }
                            SettingsButton {
                                text: "Cancel"
                                onClicked: {
                                    settingsPage.aiPresetDraft = ai.remotePreset
                                    settingsPage.aiEndpointDraft = ai.endpoint
                                    settingsPage.aiEndpointError = ""
                                }
                            }
                        }
                        Label {
                            visible: chatProvider.visible && settingsPage.aiPending
                            text: "Save the endpoint to configure its key and model. Other actions still use the saved provider."
                            color: Theme.inkMuted
                            font.pixelSize: 14
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                        Label {
                            visible: chatProvider.visible && !settingsPage.aiPending && ai.remoteApi === "anthropic"
                            text: "Anthropic workspace ID (optional)"
                            color: Theme.inkMuted
                            font.pixelSize: 15
                        }
                        TextField {
                            id: aiWorkspaceField
                            visible: chatProvider.visible && !settingsPage.aiPending && ai.remoteApi === "anthropic"
                            Layout.fillWidth: true
                            text: settingsPage.aiWorkspaceDraft
                            onTextChanged: if (activeFocus) settingsPage.aiWorkspaceDraft = text
                            onEditingFinished: ai.workspaceId = settingsPage.aiWorkspaceDraft.trim()
                            font.pixelSize: 17
                            placeholderText: "Workspace ID"
                            Layout.minimumWidth: 0
                            inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                        }
                        Label {
                            visible: aiWorkspaceField.visible
                            text: "Leave empty for a workspace-scoped API key."
                            color: Theme.inkMuted
                            font.pixelSize: 14
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                        RemoteModelPicker {
                            id: aiModelPicker
                            visible: chatProvider.visible && !settingsPage.aiPending
                            binding: ai.apiKey
                            endpoint: ai.endpoint
                            category: "chat"
                            remoteApi: ai.remoteApi
                            workspaceId: ai.workspaceId
                            modelName: settingsPage.aiModelDraft
                            onModelEdited: model => {
                                settingsPage.aiModelDraft = model
                                ai.model = model
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 10
                            visible: aiProvider.currentIndex === 1
                            ApiKeyEditor {
                                id: aiKeyEditor
                                visible: !settingsPage.aiPending
                                enabled: visible
                                binding: ai.apiKey
                                credentialLabel: "Language model API key"
                                clearAction: "Clear key"
                                Layout.fillWidth: true
                            }
                        }
                        ModelTestResult {
                            title: "Language model test"
                            report: ai.testReport
                            status: ai.testStatus
                            error: ai.testError
                            busy: ai.testBusy
                            Layout.fillWidth: true
                        }
                        SettingsError {
                            message: ai.error
                            details: ai.errorDetail
                            Layout.fillWidth: true
                        }
                        }
                        Label {
                            textFormat: Text.PlainText
                            text: "A remaining-card summary is generated only when you request it during a review. Before generating, you can see which provider receives the question prompts."
                            color: Theme.inkMuted
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            font.pixelSize: 16
                        }
                    }
                    ColumnLayout {
                        visible: settingsPage.section === 4
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 18
                        ValueRow {
                            label: "Server"
                            value: sync.endpoint || "No server configured"
                            Layout.fillWidth: true
                        }
                        ValueRow {
                            label: "Last sync"
                            value: sync.lastSync ? settingsPage.ui.dateTime(sync.lastSync) : "No completed sync"
                            Layout.fillWidth: true
                        }
                        SyncFeedback {
                            controller: sync
                            endpointReady: !syncEndpointInline.pending
                            Layout.fillWidth: true
                            onViewConflictsRequested: settingsPage.openConflictReview()
                        }
                        SettingsButton {
                            readonly property int count: Number(sync.syncNotices.summary?.resolved || 0)
                            visible: count > 0
                            enabled: sync.hasToken && !sync.busy && !app.busy && !syncEndpointInline.pending
                            text: "Resolution history (" + count + ")"
                            onClicked: conflictDialog.showCategory("resolved")
                        }
                        Label {
                            readonly property int repairs: Number(sync.syncNotices.summary?.scheduleRepairs || 0)
                            visible: repairs > 0
                            color: Theme.inkMuted
                            text: repairs + (repairs === 1 ? " automatic schedule repair" : " automatic schedule repairs")
                        }
                        SettingsSwitch {
                            text: "Always sync manually"
                            checked: sync.alwaysManual
                            onToggled: sync.alwaysManual = checked
                        }
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: Theme.inkMuted
                            text: syncEndpointInline.pending
                                ? "Save the server address before changing synchronization preferences."
                                : sync.alwaysManual
                                    ? "Synchronization runs only when you choose Synchronize now. Conflict status checks still run every five minutes while BetterFlash is active."
                                    : sync.autoSync
                                        ? "Automatic synchronization runs when you return to BetterFlash and every five minutes while active. It pauses while content conflicts need review."
                                        : "After the first successful conflict-free manual sync, automatic synchronization starts unless Always sync manually is selected."
                        }
                        Label { text: "Server address"; color: Theme.inkMuted; font.pixelSize: 15 }
                        TextField {
                            id: syncEndpointInline
                            objectName: "syncEndpointInline"
                            Layout.fillWidth: true
                            text: sync.endpoint
                            readonly property bool pending: text.trim() !== sync.endpoint
                            property string confirmation: ""
                            property string saveError: ""
                            inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoPredictiveText
                            onActiveFocusChanged: if (activeFocus) Qt.callLater(settingsScroll.revealSyncField)
                            onTextChanged: {
                                confirmation = ""
                                saveError = ""
                            }
                            function saveAddress() {
                                const saved = sync.saveEndpoint(text.trim())
                                if (saved) {
                                    text = Qt.binding(() => sync.endpoint)
                                    saveError = ""
                                    confirmation = sync.endpoint ? "Server address saved." : "Server address cleared."
                                    confirmationTimer.restart()
                                } else {
                                    confirmation = ""
                                    saveError = sync.error
                                    addressError.resetNotice()
                                }
                                if (Qt.platform.os === "android") Qt.inputMethod.hide()
                                Qt.callLater(() => settingsScroll.revealRange(saveConnection,
                                    saved ? addressConfirmation : addressError))
                            }
                            onAccepted: saveAddress()
                            placeholderText: "https://your-server.example"
                            font.pixelSize: 17
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 10
                            SettingsButton {
                                id: saveConnection
                                text: "Save connection"
                                primary: true
                                onClicked: syncEndpointInline.saveAddress()
                            }
                            Timer {
                                id: confirmationTimer
                                interval: 5000
                                onTriggered: syncEndpointInline.confirmation = ""
                            }
                            Label {
                                id: addressConfirmation
                                objectName: "syncAddressConfirmation"
                                visible: !!text
                                text: syncEndpointInline.confirmation
                                color: Theme.checkActionOutline
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                            }
                            SettingsError {
                                id: addressError
                                objectName: "syncAddressError"
                                message: syncEndpointInline.saveError
                                details: message === sync.error ? sync.errorDetail : ""
                                Layout.fillWidth: true
                            }
                            Label { text: "Access token"; color: Theme.inkMuted; font.pixelSize: 15 }
                            Label {
                                visible: Qt.platform.os === "android"
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                color: Theme.inkMuted
                                text: sync.hasToken ? "Clear the saved token before receiving a replacement over USB."
                                    : "To receive over USB, save the server address and leave the token field empty."
                            }
                            TextField {
                                id: syncTokenField
                                onActiveFocusChanged: if (activeFocus) Qt.callLater(settingsScroll.revealSyncField)
                                Layout.fillWidth: true
                                echoMode: TextInput.Password
                                text: settingsPage.syncTokenDraft
                                placeholderText: sync.hasToken ? "Leave empty to keep the stored token" : "Sync access token"
                                font.pixelSize: 17
                                onTextChanged: if (activeFocus) settingsPage.syncTokenDraft = text
                            }
                            Flow {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Layout.preferredWidth: 0
                                spacing: 10
                                SettingsButton {
                                    text: "Receive token"
                                    visible: Qt.platform.os === "android"
                                    enabled: !sync.busy && !!sync.endpoint && !syncEndpointInline.pending && !sync.hasToken && !settingsPage.syncTokenDraft.length
                                    onClicked: tokenDialog.open()
                                }
                                SettingsButton {
                                    text: "Save token"
                                    enabled: !sync.busy && !!sync.endpoint && !syncEndpointInline.pending && settingsPage.syncTokenDraft.trim().length > 0
                                    onClicked: {
                                        sync.setToken(settingsPage.syncTokenDraft.trim())
                                        settingsPage.syncTokenDraft = ""
                                    }
                                }
                                SettingsButton {
                                    width: Math.min(implicitWidth, parent.width)
                                    text: "Clear token"
                                    visible: sync.hasToken || sync.keyStorageState === "removal-failed"
                                    enabled: !sync.busy && !syncEndpointInline.pending
                                    onClicked: sync.clearToken()
                                }
                                ApiKeyStatus {
                                    id: syncKeyStatus
                                    width: Math.min(implicitWidth, parent.width)
                                    storageState: sync.keyStorageState
                                    storageStatus: sync.keyStorageStatus
                                    hasKey: sync.hasToken
                                    credentialLabel: "Access token"
                                    saveAction: "Save token"
                                    clearAction: "Clear token"
                                }
                            }
                        }
                        Label {
                            textFormat: Text.PlainText
                            text: sync.status
                            color: Theme.inkMuted
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                        SettingsError {
                            visible: !!sync.error && sync.error !== syncEndpointInline.saveError && sync.syncOutcome !== "error"
                            message: sync.error
                            details: sync.errorDetail
                            Layout.fillWidth: true
                        }
                        SettingsButton {
                            objectName: "resetSyncConnection"
                            text: "Reset sync connection"
                            enabled: !sync.busy && !sync.resetting && !app.busy && !actionHistory.busy
                            onClicked: {
                                Qt.inputMethod.hide()
                                resetSyncDialog.open()
                            }
                        }
                        SettingsButton {
                            text: "Mark sync notices read"
                            visible: Number(sync.syncNotices.contentConflictCount || 0) > 0
                                || Number(sync.syncNotices.hierarchyResolutionCount || 0) > 0
                            enabled: !sync.busy && !app.busy
                            onClicked: {
                                settingsPage.syncNoticeRevision = String(sync.syncNotices.revision || "")
                                syncNoticeDialog.open()
                            }
                        }
                    }
                    ColumnLayout {
                        visible: settingsPage.section === 5
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 18
                        ValueRow {
                            label: "Local collection"
                            value: app.storagePath
                            Layout.fillWidth: true
                        }
                        Label {
                            textFormat: Text.PlainText
                            text: "Export a collection backup, or import cards and review records from another BetterFlash collection."
                            color: Theme.inkMuted
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                            font.pixelSize: 16
                        }
                        Label { text: "Export destination"; color: Theme.inkMuted; font.pixelSize: 15 }
                        TextField {
                            Layout.fillWidth: true
                            text: settingsPage.exportDestinationDraft
                            onTextChanged: if (activeFocus) settingsPage.exportDestinationDraft = text
                            placeholderText: "Choose a .json file"
                            font.pixelSize: 17
                        }
                        SettingsButton {
                            text: "Export collection"
                            primary: true
                            onClicked: settingsPage.ui.exportData(settingsPage.exportDestinationDraft)
                        }
                        SettingsButton {
                            Layout.maximumWidth: settingsContent.width
                            text: "Import collection"
                            onClicked: settingsPage.ui.importData()
                        }
                        SettingsButton {
                            Layout.maximumWidth: settingsContent.width
                            visible: app.decks.length === 0
                            objectName: "loadExamples"
                            text: "Add example deck"
                            onClicked: app.loadExampleDeck()
                        }
                    }
                    SearchSettings {
                        id: searchSettings
                        visible: settingsPage.section === 6
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                    }
                    ColumnLayout {
                        visible: settingsPage.section === 8
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 16
                        SettingsSwitch {
                            objectName: "reviewPitStopEnabled"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            text: "Show Review Pit Stop at startup"
                            checked: settingsPage.ui.reviewPitStopEnabled
                            onToggled: settingsPage.ui.reviewPitStopEnabled = checked
                        }
                        Label {
                            text: "Review Pit Stop offers one short due card when BetterFlash opens. You can dismiss it without grading. Turn this off to skip future pit stops."
                            textFormat: Text.PlainText
                            color: Theme.inkMuted
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                            font.pixelSize: 16
                        }
                    }
                    CodeRenderingSettings {
                        visible: settingsPage.section === 7
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                    }
                    WebSearchSettings {
                        id: webSearchSettings
                        service: webSearch
                        visible: settingsPage.section === 9
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                    }
                    LoggingSettings {
                        service: diagnostics
                        visible: settingsPage.section === 10
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                    }
                }
            }
        }
    }
    Dialog {
        id: syncNoticeDialog
        parent: Overlay.overlay
        modal: true
        anchors.centerIn: parent
        width: Math.min(460, settingsPage.width - 32)
        title: "Mark sync notices read"
        standardButtons: Dialog.Cancel
        closePolicy: Popup.CloseOnEscape
        background: Rectangle {
            color: Theme.surface
            radius: 12
            border.color: Theme.rule
        }
        contentItem: ColumnLayout {
            spacing: 14
            Label {
                text: "Clear these notices on this device after reviewing them. This does not resolve content conflicts. Earlier versions remain in the master ledger."
                color: Theme.ink
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            SettingsButton {
                text: "Mark read"
                primary: true
                Layout.alignment: Qt.AlignRight
                enabled: !sync.busy && !app.busy
                onClicked: {
                    app.acknowledgeSyncNotices(settingsPage.syncNoticeRevision)
                    syncNoticeDialog.close()
                }
            }
        }
    }
}
