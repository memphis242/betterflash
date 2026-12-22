import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: root
    required property var voice
    property var ai: null
    property int tabIndex: 0
    readonly property bool sttStatusError: !!voice.sttModelErrorDetail
        || /^[A-Z][A-Z0-9_]{1,80}:/.test(voice.sttModelStatus)
    readonly property bool ttsStatusError: voice.ttsProvider === "local"
        && (!!voice.ttsModelErrorDetail || /^[A-Z][A-Z0-9_]{1,80}:/.test(voice.ttsStatus))
    onTabIndexChanged: clearSecretDraft()
    readonly property bool dialogOpen: helpDialog.visible || customSttTestsControl.dialogOpen || sttModelPath.dialogOpen
        || sttKeyEditor.dialogOpen || ttsKeyEditor.dialogOpen || sttModelPicker.dialogOpen || ttsModelPicker.dialogOpen
    spacing: 18

    component SettingsButton: AppButton { font.pixelSize: 16 }
    component SettingsCombo: AppComboBox { font.pixelSize: 17 }
    component SettingsSwitch: AppSwitch { font.pixelSize: 16 }
    component SettingsError: ErrorBlock { textSize: 16 }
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

    function clearSecretDraft() { if (sttKeyEditor) sttKeyEditor.clearSecretDraft(); if (ttsKeyEditor) ttsKeyEditor.clearSecretDraft() }
    function openHelp(topic) { helpDialog.openTopic(topic) }
    readonly property bool localStt: voice.sttProvider !== "groq"
    readonly property bool localTts: voice.ttsProvider !== "remote"
    readonly property string sttState: voice.sttModelDownloading ? "busy" : !localStt ? "disabled" : voice.sttModelReady && !voice.sttTestError ? "ready" : voice.sttModelReady ? "degraded" : "missing"
    readonly property string ttsState: voice.ttsProvider === "local" && voice.ttsModelDownloading ? "busy"
        : voice.ttsProvider === "remote" ? (voice.remoteTts.ready ? voice.ttsTestError ? "degraded" : "ready" : "missing")
        : voice.ttsProvider === "system" ? (voice.ttsReady ? voice.ttsTestError ? "degraded" : "ready" : "missing")
        : !voice.ttsReady ? "missing" : voice.ttsTestError ? "degraded" : "ready"

    SettingsError {
        message: voice.lastError
        details: voice.lastErrorDetail
        Layout.fillWidth: true
    }

    ColumnLayout {
        Layout.fillWidth: true

        ColumnLayout {
            visible: root.tabIndex === 0
            spacing: 14
            Layout.fillWidth: true

            ModelSettingsSection {
                id: sttModelSection
                title: "Speech recognition"
            ModelLocationPicker {
                id: sttProvider
                currentIndex: voice.sttProvider === "groq" ? 1 : 0
                localHint: "Runs speech recognition on this machine after the local model is installed."
                remoteHint: "Sends microphone audio to the configured cloud speech provider. A network connection and provider key are required."
                onActivated: selectedIndex => {
                    voice.sttProvider = selectedIndex === 1 ? "groq" : "local"
                    if (selectedIndex !== 1)
                        root.clearSecretDraft()
                }
            }
            RemoteModelPicker {
                id: sttModelPicker
                visible: sttProvider.currentIndex === 1
                binding: voice.apiKey
                endpoint: "https://api.groq.com/openai/v1/audio/transcriptions"
                category: "speech-recognition"
                modelName: voice.sttModel
                onModelEdited: model => voice.sttModel = model
            }
            ModelPathField {
                id: sttModelPath
                Layout.fillWidth: true
                visible: sttProvider.currentIndex === 0
                text: voice.modelPath
                selectDirectory: voice.sttProfile !== "whisper-turbo"
                label: selectDirectory ? "Local model folder" : "Local model file"
                onPathEdited: path => voice.modelPath = path.trim()
            }
            RowLayout {
                visible: sttProvider.currentIndex === 0
                Layout.fillWidth: true
                spacing: 6
                Label { text: "Selected local model"; color: Theme.inkMuted; font.pixelSize: 15 }
                HelpButton { label: "Selected local model"; topic: "stt-model"; onClicked: helpDialog.openTopic(topic) }
                Item { Layout.fillWidth: true }
            }
            SettingsCombo {
                Layout.fillWidth: true
                visible: sttProvider.currentIndex === 0
                model: Qt.platform.os === "android"
                    ? ["Vosk English 0.22 / balanced (131 MB download)", "Vosk small English 0.15 / compact (41 MB download)"]
                    : ["Whisper large v3 turbo / desktop (874 MB download)", "Vosk English 0.22 / balanced (131 MB download)", "Vosk small English 0.15 / compact (41 MB download)"]
                currentIndex: Qt.platform.os === "android" ? (voice.sttProfile === "small-en" ? 1 : 0)
                    : (voice.sttProfile === "whisper-turbo" ? 0 : voice.sttProfile === "small-en" ? 2 : 1)
                onActivated: voice.sttProfile = Qt.platform.os === "android"
                    ? ["balanced-en", "small-en"][currentIndex] : ["whisper-turbo", "balanced-en", "small-en"][currentIndex]
                ToolTip.visible: hovered
                ToolTip.text: "Choose the desktop Whisper profile, balanced Vosk recognition, or the compact profile intended for Android"
            }
            RowLayout {
                visible: sttProvider.currentIndex === 0 && Qt.platform.os !== "android"
                Layout.fillWidth: true
                spacing: 6
                Label { text: "Speech recognition acceleration"; color: Theme.inkMuted; font.pixelSize: 15 }
                HelpButton { label: "Speech recognition acceleration"; topic: "stt-acceleration"; onClicked: helpDialog.openTopic(topic) }
                Item { Layout.fillWidth: true }
            }
            SettingsCombo {
                Layout.fillWidth: true
                visible: sttProvider.currentIndex === 0 && Qt.platform.os !== "android"
                model: ["Automatic (GPU when available, CPU fallback)", "CPU"]
                currentIndex: voice.sttAcceleration === "cpu" ? 1 : 0
                onActivated: voice.sttAcceleration = currentIndex === 1 ? "cpu" : "automatic"
                ToolTip.visible: hovered
                ToolTip.text: "Automatic uses a Vulkan GPU when the desktop helper supports it and retries on CPU if GPU inference cannot run"
            }
            ModelStatus {
                visible: sttProvider.currentIndex === 0 && !root.sttStatusError
                Layout.fillWidth: true
                text: voice.sttModelStatus
                state: root.sttState
            }
            ErrorBlock {
                visible: sttProvider.currentIndex === 0 && root.sttStatusError
                message: voice.sttModelStatus
                details: voice.sttModelErrorDetail
                textSize: 15
                Layout.fillWidth: true
            }
            ProgressBar {
                visible: sttProvider.currentIndex === 0 && voice.sttModelDownloading
                value: voice.sttModelProgress
                Layout.fillWidth: true
            }
            Flow {
                Layout.fillWidth: true
                spacing: 10
                ModelActionButton {
                    visible: sttProvider.currentIndex === 0
                    width: Math.min(implicitWidth, parent.width)
                    actionKind: "download"
                    text: voice.sttModelDownloading ? "Cancel download" : voice.sttModelReady ? "Download again" : "Download local model"
                    enabled: true
                    onClicked: voice.sttModelDownloading ? voice.cancelSttDownload() : voice.downloadSttModel()
                }
                ModelActionButton {
                    width: Math.min(implicitWidth, parent.width)
                    actionKind: "test"
                    text: voice.sttTestBusy ? "Testing..." : "Test model"
                    enabled: !voice.modelTestBusy && (!root.ai || !root.ai.testBusy)
                        && (!voice.customSttTests || (!voice.customSttTests.busy && !voice.customSttTests.recording))
                        && (voice.sttProvider === "groq" || voice.sttModelReady)
                    hint: enabled ? "Run a short speech recognition check" : "Download the local model before testing"
                    onClicked: voice.testSttModel()
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 10
                visible: sttProvider.currentIndex === 1
                ApiKeyEditor {
                    id: sttKeyEditor
                    binding: voice.apiKey
                    credentialLabel: "Speech recognition API key"
                    clearAction: "Clear stored key"
                    Layout.fillWidth: true
                }
            }
            ModelTestResult {
                Layout.fillWidth: true
                title: "Speech recognition test"
                report: voice.sttTestReport
                status: voice.sttTestStatus
                error: voice.sttTestError
                busy: voice.sttTestBusy
            }
            }
            RowLayout {
                Layout.topMargin: 12
                Layout.fillWidth: true
                spacing: 6
                Label { text: "Recognition vocabulary"; color: Theme.inkMuted; font.pixelSize: 15 }
                HelpButton { label: "Recognition vocabulary"; topic: "vocabulary"; onClicked: helpDialog.openTopic(topic) }
                Item { Layout.fillWidth: true }
            }
            TextArea {
                id: recognitionVocabularyField
                property Item editorViewport: recognitionVocabularyField
                Layout.fillWidth: true
                Layout.preferredHeight: 84
                text: voice.recognitionVocabulary
                placeholderText: "Optional terms, one per line or separated by commas"
                wrapMode: TextEdit.Wrap
                font.pixelSize: 16
                leftPadding: 12
                rightPadding: 12
                topPadding: 10
                bottomPadding: 10
                color: Theme.ink
                placeholderTextColor: Theme.inkMuted
                background: Rectangle {
                    radius: 6
                    color: Theme.surfaceRaised
                    border.color: parent.activeFocus ? Theme.accent : Theme.rule
                    border.width: parent.activeFocus ? 2 : 1
                }
                cursorVisible: activeFocus
                HoverHandler { cursorShape: Qt.IBeamCursor }
                onTextChanged: if (activeFocus) voice.recognitionVocabulary = text
                ToolTip.visible: hovered
                ToolTip.text: "Terms are supplied as context to local Whisper so project and technical abbreviations are more likely to be recognized"
                Layout.bottomMargin: 12
            }
            GridLayout {
                Layout.fillWidth: true
                Layout.topMargin: 12
                Layout.bottomMargin: 12
                columns: root.width >= 900 ? 2 : 1
                columnSpacing: 14
                rowSpacing: 8
                RowLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.alignment: Qt.AlignVCenter
                    spacing: 10
                    Icon { kind: "paper-pencil"; Layout.preferredWidth: 20; Layout.preferredHeight: 20; stroke: Theme.inkMuted }
                    Label {
                        text: "Correct transcripts with language model"
                        color: Theme.ink
                        font.pixelSize: 16
                        wrapMode: Text.Wrap
                        Layout.preferredWidth: implicitWidth
                        Layout.minimumWidth: 0
                    }
                    SettingsSwitch {
                        checked: voice.transcriptCorrector.enabled
                        onToggled: voice.transcriptCorrector.enabled = checked
                        Layout.leftMargin: 8
                        Layout.rightMargin: 12
                        Layout.topMargin: 8
                        Layout.bottomMargin: 8
                        ToolTip.visible: hovered
                        ToolTip.text: "After speech recognition, use the selected language model to repair grammar and likely technical abbreviations"
                    }
                }
                TranscriptCorrectionFlow {
                    correctionEnabled: voice.transcriptCorrector.enabled
                    Layout.preferredWidth: implicitWidth
                    Layout.maximumWidth: implicitWidth
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter | Qt.AlignRight
                }
            }
            ModelCacheControl {
                operation: voice.transcriptCorrector
                visible: voice.transcriptCorrector.enabled
                Layout.fillWidth: true
            }
            ModelStatus {
                Layout.fillWidth: true
                visible: voice.transcriptCorrector.enabled && !voice.transcriptCorrector.error
                state: voice.transcriptCorrector.error ? "degraded" : voice.transcriptCorrector.ready ? "ready" : "missing"
                text: voice.transcriptCorrector.error
                    ? voice.transcriptCorrector.error
                    : voice.transcriptCorrector.ready
                    ? "Transcript correction is ready"
                    : root.ai && root.ai.provider === "remote"
                    ? "Configure the provider key, endpoint, and model in Language model settings"
                    : "Download the selected language model in Language model settings"
            }
            ErrorBlock {
                visible: voice.transcriptCorrector.enabled && !!voice.transcriptCorrector.error
                message: voice.transcriptCorrector.error
                details: voice.transcriptCorrector.errorDetail
                textSize: 15
                Layout.fillWidth: true
            }
            CustomSttTests {
                id: customSttTestsControl
                Layout.fillWidth: true
                voice: root.voice
            }
        }

        ColumnLayout {
            visible: root.tabIndex === 1
            spacing: 14
            Layout.fillWidth: true

            ModelSettingsSection {
                id: ttsModelSection
                title: "Speech output"
            ModelLocationPicker {
                id: ttsProvider
                currentIndex: voice.ttsProvider === "remote" ? 1 : 0
                localHint: "Uses a speech engine on this machine. Choose the local engine below."
                remoteHint: "Uses a configured remote speech provider. A network connection and provider key are required."
                onActivated: selectedIndex => {
                    if (selectedIndex === 1)
                        voice.ttsProvider = "remote"
                    else if (voice.ttsProvider === "remote")
                        voice.ttsProvider = Qt.platform.os === "android" ? "system" : "local"
                }
            }
            RowLayout {
                visible: ttsProvider.currentIndex === 0
                Layout.fillWidth: true
                spacing: 6
                Label { text: "Local speech engine"; color: Theme.inkMuted; font.pixelSize: 15 }
                HelpButton { label: "Local speech engine"; topic: "tts-engine"; onClicked: helpDialog.openTopic(topic) }
                Item { Layout.fillWidth: true }
            }
            SettingsCombo {
                id: localTtsEngine
                Layout.fillWidth: true
                visible: ttsProvider.currentIndex === 0
                enabled: Qt.platform.os !== "android"
                model: ["Piper voice", "System speech engine"]
                currentIndex: voice.ttsProvider === "system" ? 1 : 0
                onActivated: voice.ttsProvider = currentIndex === 1 ? "system" : "local"
                ToolTip.visible: hovered
                ToolTip.text: currentIndex === 0 ? "Use the bundled Piper runtime and its downloaded local voice" : "Use a voice supplied by an installed operating-system Qt Text-to-Speech engine"
            }
            RowLayout {
                visible: ttsProvider.currentIndex === 0 && localTtsEngine.currentIndex === 0
                Layout.fillWidth: true
                spacing: 6
                Label { text: "Text-to-speech profile"; color: Theme.inkMuted; font.pixelSize: 15 }
                HelpButton { label: "Text-to-speech profile"; topic: "tts-profile"; onClicked: helpDialog.openTopic(topic) }
                Item { Layout.fillWidth: true }
            }
            SettingsCombo {
                Layout.fillWidth: true
                visible: ttsProvider.currentIndex === 0 && localTtsEngine.currentIndex === 0
                model: ["Amy low / compact (67 MB download)", "LJSpeech medium (67 MB download)"]
                currentIndex: voice.ttsProfile === "ljspeech-medium" ? 1 : 0
                onActivated: voice.ttsProfile = ["amy-low", "ljspeech-medium"][currentIndex]
                ToolTip.visible: hovered
                ToolTip.text: "Choose the Piper voice weights and speech characteristics; this applies only to Piper"
            }
            ColumnLayout {
                visible: ttsProvider.currentIndex === 1
                Layout.fillWidth: true
                spacing: 10
                Label { text: "Remote endpoint"; color: Theme.inkMuted; font.pixelSize: 15 }
                TextField { Layout.fillWidth: true; text: voice.remoteTts.endpoint; onEditingFinished: voice.remoteTts.endpoint = text.trim(); placeholderText: "https://api.groq.com/openai/v1/audio/speech"; font.pixelSize: 17 }
                RemoteModelPicker {
                    id: ttsModelPicker
                    binding: voice.remoteTts.apiKey
                    endpoint: voice.remoteTts.endpoint
                    category: "speech-output"
                    modelName: voice.remoteTts.model
                    onModelEdited: model => voice.remoteTts.model = model
                }
                Label { text: "Voice"; color: Theme.inkMuted; font.pixelSize: 15 }
                SettingsCombo {
                    visible: voice.remoteTts.availableVoices.length > 0
                    Layout.fillWidth: true
                    model: voice.remoteTts.availableVoices
                    currentIndex: Math.max(0, voice.remoteTts.availableVoices.indexOf(voice.remoteTts.voice))
                    onActivated: voice.remoteTts.voice = currentText
                }
                TextField {
                    visible: voice.remoteTts.availableVoices.length === 0
                    Layout.fillWidth: true
                    text: voice.remoteTts.voice
                    onEditingFinished: voice.remoteTts.voice = text.trim()
                    placeholderText: "Voice identifier"
                    font.pixelSize: 17
                }
                ApiKeyEditor {
                    id: ttsKeyEditor
                    binding: voice.remoteTts.apiKey
                    credentialLabel: "Speech output API key"
                    clearAction: "Clear key"
                    Layout.fillWidth: true
                }
            }
            ModelStatus {
                visible: !root.ttsStatusError
                Layout.fillWidth: true
                text: voice.ttsStatus
                state: root.ttsState
            }
            ErrorBlock {
                visible: root.ttsStatusError
                message: voice.ttsStatus
                details: voice.ttsModelErrorDetail
                textSize: 15
                Layout.fillWidth: true
            }
            ProgressBar {
                visible: voice.ttsProvider === "local" && voice.ttsModelDownloading
                value: voice.ttsModelProgress
                Layout.fillWidth: true
            }
            Flow {
                Layout.fillWidth: true
                spacing: 10
                ModelActionButton {
                    visible: ttsProvider.currentIndex === 0 && localTtsEngine.currentIndex === 0
                    width: Math.min(implicitWidth, parent.width)
                    actionKind: "download"
                    text: voice.ttsModelDownloading ? "Cancel download" : voice.ttsReady ? "Download again" : "Download local model"
                    onClicked: voice.ttsModelDownloading ? voice.cancelTtsDownload() : voice.downloadTtsModel()
                }
                ModelActionButton {
                    width: Math.min(implicitWidth, parent.width)
                    actionKind: "test"
                    text: voice.ttsTestBusy ? "Testing..." : "Test model"
                    enabled: !voice.modelTestBusy && (!root.ai || !root.ai.testBusy) && (voice.ttsProvider === "remote" ? voice.remoteTts.ready : voice.ttsProvider === "system" || voice.ttsReady)
                    hint: enabled ? "Run a short speech synthesis check" : voice.ttsProvider === "remote" ? "Configure the remote endpoint, model, voice, and API key before testing" : "Download the local model before testing"
                    onClicked: voice.testTtsModel()
                }
            }
            ModelTestResult {
                Layout.fillWidth: true
                title: "Speech output test"
                report: voice.ttsTestReport
                status: voice.ttsTestStatus
                error: voice.ttsTestError
                busy: voice.ttsTestBusy
            }
            }
        }
    }

    ModelStatus {
        state: !voice.enabled ? "disabled" : voice.lastError ? "degraded" : voice.ready ? "ready" : "busy"
        text: voice.status
        Layout.fillWidth: true
    }
    Label {
        textFormat: Text.PlainText
        text: "Say 'start review', 'show answer', 'good', 'next card', 'previous card', 'defer', 'pause', or 'resume'. Partial recall accepts 'two of three points'."
        color: Theme.inkMuted
        wrapMode: Text.Wrap
        Layout.fillWidth: true
        font.pixelSize: 16
    }

    VoiceSettingHelpDialog { id: helpDialog }
}
