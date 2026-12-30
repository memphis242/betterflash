import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: pane
    required property var ui
    required property var rows
    required property var detail
    signal inspectRequested(var row)
    signal finished()

    property var drafts: ({})
    property var past: []
    property var future: []
    property string lastEdit: ""
    property int resultIndex: 0
    property bool allowDeletions: false
    property bool showPreview: true
    property var commonDevices: []
    property var previewData: ({})
    property string previewKey: ""
    property string confirmation: ""
    property var confirmedItems: []
    property double confirmedCursor: -1
    property string feedback: ""
    readonly property bool bulk: rows.length > 1
    readonly property bool narrow: width < 580
    readonly property var current: rows.find(row => row.id === detail.id && row.entity === detail.entity) || null
    readonly property string currentKey: current ? key(current) : ""
    readonly property var draft: drafts[currentKey] || ({})
    readonly property bool stale: !!current && !!draft.mode && draft.revision !== current.revision
    readonly property var versions: detail.versions || []
    readonly property var results: draft.results || []
    readonly property var chosen: results[resultIndex] || null
    readonly property var source: chosen ? versions.find(v => v.seq === chosen.sourceSeq) : null
    readonly property var record: Object.assign({}, source?.record || {}, chosen?.edits || {})
    readonly property bool card: detail.entity === "card"
    readonly property var fields: card ? ["front","back","tags"] : ["name","description"]
    readonly property var devices: Array.from(new Set(rows.flatMap(row => row.deviceIds || [])))
    readonly property var historyDevices: Array.isArray(detail.history) ? detail.history : (detail.history?.devices || [])
    readonly property var plan: rows.map(row => outcome(row))
    readonly property var ready: plan.filter(p => !p.reason)
    readonly property int deletionCount: ready.filter(p => !p.item.results.length).length
    readonly property int copyCount: ready.reduce((n,p) => n + Math.max(0,p.item.results.length-1),0)
    readonly property int inheritCount: ready.reduce((n,p) => n + p.item.results.filter(r => r.devices?.length).length,0)
    readonly property string selection: rows.map(row => key(row)).join("|")
    readonly property string resultKey: JSON.stringify([currentKey,chosen])
    onSelectionChanged: restore()
    onCurrentKeyChanged: { resultIndex = 0; lastEdit = "" }
    onResultKeyChanged: previewData = ({})
    Component.onCompleted: restore()

    function key(row) { return row.entity + "/" + row.id }
    function device(id) { return id === sync.workspace.deviceId ? "This device" : "Device " + String(id).slice(0,8) }
    function clone(value) { return JSON.parse(JSON.stringify(value)) }
    function restore() {
        if (!rows || !sync.workspace.collectionId) return
        const saved = {}
        for (const row of rows) {
            const value = sync.readDraft(key(row))
            if (value?.mode) saved[key(row)] = value
        }
        drafts = saved
        past = []; future = []; lastEdit = ""; resultIndex = 0
        allowDeletions = false; commonDevices = []; feedback = ""
    }
    function applyDrafts(next) {
        for (const row of rows) {
            const id = key(row)
            if (JSON.stringify(next[id]) !== JSON.stringify(drafts[id]) && !sync.saveDraft(id,next[id] || {}))
                feedback = sync.draftError
        }
        drafts = next
        resultIndex = Math.min(resultIndex,Math.max(0,results.length-1))
        previewData = ({})
    }
    function change(next, editKey) {
        if (!editKey || lastEdit !== editKey) past = past.slice(-29).concat([drafts])
        lastEdit = editKey || ""
        future = []
        feedback = ""
        applyDrafts(next)
    }
    function undo(redo) {
        const stack = redo ? future : past
        if (!stack.length) return
        if (redo) { past = past.concat([drafts]); future = future.slice(0,-1) }
        else { future = future.concat([drafts]); past = past.slice(0,-1) }
        lastEdit = ""
        applyDrafts(stack[stack.length-1])
    }
    function setDraft(value,editKey) {
        if (!current) return
        const next = Object.assign({},drafts)
        if (value) next[currentKey] = value
        else delete next[currentKey]
        change(next,editKey)
    }
    function result(v,devices) {
        return {sourceSeq:v.seq,edits:{},devices:card ? (devices || []) : []}
    }
    function start(mode,version) {
        const output = mode === "delete" ? [] : mode === "multiple" ? [] : [result(version)]
        if (mode === "manual") output[0].edits = card ? {front:"",back:"",tags:""} : {name:"",description:""}
        setDraft({mode:mode,revision:current.revision,results:output})
        resultIndex = 0
    }
    function updateResult(field,value,editing) {
        if (!chosen || stale) return
        const next = clone(draft)
        if (field === "devices") next.results[resultIndex].devices = value
        else next.results[resultIndex].edits[field] = value
        setDraft(next,editing ? currentKey + "/" + resultIndex + "/" + field : "")
    }
    function toggleVersion(v) {
        const next = clone(draft)
        const index = next.results.findIndex(r => r.sourceSeq === v.seq)
        if (index < 0) next.results.push(result(v))
        else next.results.splice(index,1)
        if (next.original === v.seq) delete next.original
        setDraft(next)
    }
    function chooseOriginal(seq) {
        const next = clone(draft)
        next.original = seq
        next.results.sort((a,b) => Number(b.sourceSeq === seq) - Number(a.sourceSeq === seq))
        setDraft(next)
        resultIndex = 0
    }
    function bulkApply(all,id) {
        const next = Object.assign({},drafts)
        for (const row of rows) {
            const candidates = (row.versions || []).filter(v => all ? !v.deleted : v.deviceId === id)
            const base = {revision:row.revision,mode:all?"multiple":"use",results:[]}
            if (!candidates.length) base.skip = all ? "No surviving version" : "Device has no proposal"
            else if (candidates[0].deleted) {
                base.mode = "delete"
                if (!allowDeletions) base.skip = "Deletion requires consent"
            } else {
                base.results = candidates.map(v => ({sourceSeq:v.seq,edits:{},devices:row.entity === "card" ? commonDevices : []}))
                if (all) {
                    const original = candidates.find(v => v.deviceId === id)
                    if (original) {
                        base.original = original.seq
                        base.results.sort((a,b) => Number(b.sourceSeq === original.seq) - Number(a.sourceSeq === original.seq))
                    } else base.skip = "Choose which version retains the original ID"
                }
            }
            next[key(row)] = base
        }
        change(next)
    }
    function outcome(row) {
        const d = drafts[key(row)]
        let reason = ""
        if (!d) reason = "No resolution selected"
        else if (d.revision !== row.revision) reason = "Proposals changed"
        else if (d.skip) reason = d.skip
        else if (d.mode === "delete" && bulk && !allowDeletions) reason = "Deletion requires consent"
        else if (d.mode === "multiple" && (!d.original || d.results.length < 2)) reason = "Select versions and original ID"
        else if (d.mode !== "delete" && !d.results.length) reason = "Select a version"
        else for (const r of d.results) {
            if (!(row.versions || []).some(v => v.seq === r.sourceSeq && !v.deleted)) reason = "Source version changed"
            for (const name of row.entity === "card" ? ["front","back"] : ["name"]) {
                if (r.edits[name] !== undefined && !r.edits[name].trim() && !(name === "back" && r.edits.front?.includes("[cloze")))
                    reason = "Complete the required fields"
            }
        }
        const item = {entity:row.entity,id:row.id,seq:row.seq,revision:row.revision,results:d?.results || []}
        return {row:row,reason:reason,item:item}
    }
    function ask(action) {
        confirmation = action
        if (action === "commit") {
            confirmedCursor = sync.workspace.cursor
            confirmedItems = clone(ready.map(p => p.item))
            for (const item of confirmedItems)
                for (let i=1; i<item.results.length; ++i) item.results[i].copyId = sync.newRecordId()
        }
        confirmDialog.open()
    }
    function confirm() {
        if (confirmation === "commit") sync.submitWorkspace("resolve",confirmedCursor,confirmedItems)
        else if (confirmation === "reset") setDraft(null)
        else if (sync.restartDrafts()) { drafts = ({}); past = []; future = []; feedback = "" }
        confirmDialog.close()
    }
    Connections {
        target: sync
        function onWorkspaceCommitted(kind) {
            if (kind !== "resolve") return
            for (const item of pane.confirmedItems) sync.saveDraft(pane.key(item),{})
            pane.confirmedItems = []
            pane.past = []; pane.future = []
            pane.finished()
        }
        function onChanged() {
            if (!sync.busy && sync.workspace.preview && pane.previewKey === pane.resultKey)
                pane.previewData = sync.workspace.preview
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 8
        Flow {
            Layout.fillWidth: true
            spacing: 6
            AppButton { text: "Undo"; enabled: pane.past.length > 0; onClicked: pane.undo(false) }
            AppButton { text: "Redo"; enabled: pane.future.length > 0; onClicked: pane.undo(true) }
            AppButton { text: "Reset draft"; enabled: !!pane.draft.mode; onClicked: pane.ask("reset") }
            AppButton { text: "Restart session"; onClicked: pane.ask("restart") }
        }
        Label {
            Layout.fillWidth: true
            visible: text.length > 0
            color: Theme.error
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            text: sync.draftError || pane.feedback
        }
        ScrollView {
            id: scroller
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            clip: true
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ScrollBar.vertical.policy: ScrollBar.AlwaysOn
            ColumnLayout {
                width: Math.max(1,scroller.availableWidth-16)
                spacing: 10
                enabled: !sync.busy
                ColumnLayout {
                    visible: pane.bulk
                    Layout.fillWidth: true
                    Label { text: "Resolve " + pane.rows.length + " conflicts"; font.bold: true; color: Theme.ink }
                    Label { text: "Preferred device or original ID for copies"; color: Theme.inkMuted; wrapMode: Text.Wrap; Layout.fillWidth: true }
                    AppComboBox {
                        id: bulkDevice
                        Layout.fillWidth: true
                        model: ["Choose a device"].concat(pane.devices.map(id => pane.device(id)))
                    }
                    AppSwitch { text: "Allow deletions"; checked: pane.allowDeletions; onToggled: pane.allowDeletions = checked }
                    Label { text: "Review history for all results"; color: Theme.inkMuted }
                    Repeater {
                        model: pane.devices
                        delegate: AppSwitch {
                            required property string modelData
                            text: pane.device(modelData)
                            checked: pane.commonDevices.includes(modelData)
                            onToggled: pane.commonDevices = checked ? pane.commonDevices.concat([modelData]) : pane.commonDevices.filter(id => id !== modelData)
                        }
                    }
                    Flow {
                        Layout.fillWidth: true
                        spacing: 6
                        AppButton { text: "Prefer device"; enabled: bulkDevice.currentIndex > 0; onClicked: pane.bulkApply(false,pane.devices[bulkDevice.currentIndex-1]) }
                        AppButton { text: "Keep all versions"; enabled: bulkDevice.currentIndex > 0; onClicked: pane.bulkApply(true,pane.devices[bulkDevice.currentIndex-1]) }
                    }
                    Label { Layout.fillWidth: true; text: "Review outcomes and select a record to override"; color: Theme.inkMuted; wrapMode: Text.Wrap }
                    ListView {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(210,contentHeight)
                        clip: true
                        model: pane.plan
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AlwaysOn }
                        delegate: ItemDelegate {
                            required property var modelData
                            width: ListView.view.width-14
                            highlighted: pane.currentKey === pane.key(modelData.row)
                            contentItem: Label {
                                textFormat: Text.PlainText
                                text: (modelData.row.title || modelData.row.id) + "  ·  " + (modelData.reason || (modelData.item.results.length ? modelData.item.results.length + " retained" : "Delete"))
                                elide: Text.ElideRight
                                color: modelData.reason ? Theme.warning : Theme.ink
                            }
                            onClicked: pane.inspectRequested(modelData.row)
                        }
                    }
                }
                ColumnLayout {
                    visible: !!pane.current
                    Layout.fillWidth: true
                    Label {
                        text: pane.current?.title || "Result"
                        textFormat: Text.PlainText
                        font.bold: true; font.pixelSize: 17; color: Theme.ink
                        Layout.fillWidth: true; elide: Text.ElideRight
                    }
                    Label {
                        visible: pane.stale
                        Layout.fillWidth: true
                        text: "The proposals changed. Your draft is preserved. Review the new versions and choose a new starting point."
                        wrapMode: Text.Wrap; color: Theme.warning
                    }
                    Flow {
                        Layout.fillWidth: true
                        spacing: 6
                        Repeater {
                            model: pane.versions
                            delegate: AppButton {
                                required property var modelData
                                visible: !!modelData.record
                                text: "Use " + pane.device(modelData.deviceId)
                                onClicked: pane.start("use",modelData)
                            }
                        }
                        AppButton {
                            text: "Merge manually"
                            enabled: pane.versions.some(v => !!v.record)
                            onClicked: pane.start("manual",pane.versions.find(v => !!v.record))
                        }
                        AppButton {
                            text: "Keep versions"
                            enabled: pane.versions.filter(v => !!v.record).length > 1
                            onClicked: pane.start("multiple",null)
                        }
                        AppButton {
                            text: "Accept deletion"
                            visible: pane.versions.some(v => !v.record)
                            enabled: !pane.bulk || pane.allowDeletions
                            onClicked: pane.start("delete",null)
                        }
                    }
                    Label {
                        visible: !pane.draft.mode
                        text: "Choose a version or a manual merge to begin. The result is empty."
                        Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.inkMuted
                    }
                    Label { visible: pane.draft.mode === "delete"; text: "Result will be deleted"; color: Theme.warning }
                    Repeater {
                        model: pane.draft.mode === "multiple" ? pane.versions : []
                        delegate: RowLayout {
                            required property var modelData
                            visible: !!modelData.record
                            Layout.fillWidth: true
                            AppSwitch {
                                Layout.fillWidth: true
                                text: pane.device(parent.modelData.deviceId)
                                checked: pane.results.some(r => r.sourceSeq === parent.modelData.seq)
                                onToggled: pane.toggleVersion(parent.modelData)
                            }
                            AppButton {
                                visible: pane.results.some(r => r.sourceSeq === parent.modelData.seq)
                                text: pane.draft.original === parent.modelData.seq ? "Original ID" : "Retain ID"
                                primary: pane.draft.original === parent.modelData.seq
                                onClicked: pane.chooseOriginal(parent.modelData.seq)
                            }
                        }
                    }
                    AppComboBox {
                        visible: pane.results.length > 1
                        Layout.fillWidth: true
                        model: pane.results.map(r => pane.device(pane.versions.find(v => v.seq === r.sourceSeq)?.deviceId) + (r.sourceSeq === pane.draft.original ? " (original)" : " (copy)"))
                        currentIndex: pane.resultIndex
                        onActivated: index => pane.resultIndex = index
                    }
                    ColumnLayout {
                        visible: !!pane.chosen
                        enabled: !pane.stale
                        Layout.fillWidth: true
                        Repeater {
                            model: pane.fields
                            delegate: ColumnLayout {
                                id: field
                                required property string modelData
                                Layout.fillWidth: true
                                Label { text: field.modelData.charAt(0).toUpperCase()+field.modelData.slice(1); color: Theme.inkMuted }
                                TextArea {
                                    id: editor
                                    objectName: "resolutionField_" + field.modelData
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: Math.max(48,implicitHeight)
                                    textFormat: TextEdit.PlainText
                                    wrapMode: TextEdit.Wrap
                                    padding: 9
                                    color: Theme.ink
                                    selectByMouse: true
                                    text: pane.record[field.modelData] || ""
                                    onTextChanged: if (activeFocus && text !== (pane.record[field.modelData] || "")) pane.updateResult(field.modelData,text,true)
                                    onActiveFocusChanged: if (!activeFocus) pane.lastEdit = ""
                                    background: Rectangle {
                                        radius: 5; color: Theme.editorField
                                        border.width: editor.activeFocus ? 2 : 1
                                        border.color: editor.activeFocus ? Theme.accent : Theme.rule
                                    }
                                }
                                Flow {
                                    Layout.fillWidth: true; spacing: 5
                                    Repeater {
                                        model: pane.versions
                                        delegate: AppButton {
                                            required property var modelData
                                            visible: !!modelData.record
                                            text: "Copy from " + pane.device(modelData.deviceId)
                                            onClicked: pane.updateResult(field.modelData,modelData.record[field.modelData] || "",false)
                                        }
                                    }
                                }
                            }
                        }
                        Label { visible: pane.card; text: "Destination deck"; color: Theme.inkMuted }
                        AppComboBox {
                            visible: pane.card
                            Layout.fillWidth: true
                            model: app.decks.map(d => d.name)
                            currentIndex: app.decks.findIndex(d => d.id === pane.record.deckId)
                            onActivated: index => pane.updateResult("deckId",app.decks[index].id,false)
                        }
                        AppSwitch { text: "Rendered preview"; checked: pane.showPreview; onToggled: pane.showPreview = checked }
                        MarkdownPane {
                            visible: pane.showPreview
                            Layout.fillWidth: true
                            Layout.preferredHeight: implicitHeight
                            baseFontSize: 16
                            mediaRoot: app.mediaPath
                            markdown: !visible ? "" : pane.card ? (pane.record.front || "")+"\n\n"+(pane.record.back || "") : (pane.record.name || "")+"\n\n"+(pane.record.description || "")
                        }
                        Label {
                            visible: pane.card
                            text: pane.chosen?.devices?.length ? "Inherit selected reviews" : "Review history · Start fresh"
                            font.bold: true; color: Theme.ink
                        }
                        Repeater {
                            model: pane.card ? pane.historyDevices : []
                            delegate: AppSwitch {
                                required property var modelData
                                text: pane.device(modelData.deviceId) + " (" + (modelData.reviewCount || modelData.count || 0) + ")"
                                checked: !!pane.chosen?.devices?.includes(modelData.deviceId)
                                onToggled: pane.updateResult("devices",checked ? pane.chosen.devices.concat([modelData.deviceId]) : pane.chosen.devices.filter(d => d !== modelData.deviceId),false)
                            }
                        }
                        AppButton {
                            visible: pane.card
                            text: "Preview schedule"
                            onClicked: { pane.previewKey = pane.resultKey; sync.previewHistory(pane.current,pane.chosen) }
                        }
                        Label {
                            visible: !!pane.previewData.variants
                            Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.ink
                            textFormat: Text.PlainText
                            text: (pane.previewData.variants || []).map(v => v.key + " · " + v.reviewCount + " reviews · due " + pane.ui.dateTime(v.due)).concat(pane.previewData.warnings || []).join("\n")
                        }
                    }
                }
            }
        }
        Label {
            Layout.fillWidth: true; color: Theme.inkMuted; wrapMode: Text.Wrap
            visible: pane.bulk || !!pane.draft.mode
            text: pane.ready.length + " ready · " + (pane.rows.length-pane.ready.length) + " pending · " + pane.copyCount + " copies · " + pane.deletionCount + " deletions"
        }
        AppButton {
            Layout.fillWidth: true
            primary: true
            objectName: "confirmResolution"
            text: pane.bulk ? "Review batch" : "Review resolution"
            enabled: !sync.busy && pane.ready.length > 0 && !sync.draftError
            onClicked: pane.ask("commit")
        }
    }
    Dialog {
        id: confirmDialog
        parent: Overlay.overlay; modal: true; anchors.centerIn: parent
        width: Math.min(500,parent.width-24)
        closePolicy: Popup.NoAutoClose
        title: pane.confirmation === "commit" ? "Confirm resolution" : pane.confirmation === "reset" ? "Reset draft?" : "Restart session?"
        background: Rectangle { radius: 8; color: Theme.surface; border.color: Theme.rule }
        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.ink
                text: pane.confirmation === "commit"
                    ? pane.ready.filter(p => p.row.entity === "card").length + " cards · " + pane.ready.filter(p => p.row.entity === "deck").length + " decks\n"
                      + pane.deletionCount + " deletions · " + pane.copyCount + " copies\n"
                      + pane.inheritCount + " results inherit reviews. Other retained cards start fresh.\n"
                      + (pane.rows.length-pane.ready.length) + " pending conflicts will be skipped. All confirmed decisions are saved together."
                    : pane.confirmation === "reset" ? "Discard the current result draft? The competing versions are preserved."
                    : "Discard all unconfirmed drafts in this collection? Saved decisions and reviews are preserved."
            }
            RowLayout {
                Layout.fillWidth: true
                AppButton { text: "Cancel"; onClicked: confirmDialog.close() }
                AppButton {
                    primary: true
                    text: pane.confirmation === "commit" ? "Confirm resolution" : "Discard"
                    onClicked: pane.confirm()
                }
            }
        }
    }
}
