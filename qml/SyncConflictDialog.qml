import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtCore

Dialog {
    id: review
    required property var ui
    property string category: "open"
    property string tab: "view"
    property var selectedKeys: []
    property var collapsed: ({})
    property var comparisonSelections: ({})
    property var comparisonInspected: ({})
    property string focusedKey: ""
    property string anchorKey: ""
    property bool comparisonVisible: true
    property bool phoneDetail: false
    property bool pendingTarget: false
    readonly property bool compact: parent.width < 700
    readonly property var workspace: sync.workspace || ({})
    readonly property var rows: workspace.rows || []
    readonly property var detail: workspace.detail || ({})
    readonly property var selectedRows: rows.filter(row => selectedKeys.includes(key(row)))
    readonly property bool hasDetail: !!detail.id && !!detail.seq && focusedKey === key(detail)
    readonly property bool showingDetails: tab === "view" && hasDetail && (!compact || phoneDetail)
    readonly property var listRows: buildList()

    parent: Overlay.overlay
    modal: true
    anchors.centerIn: parent
    width: compact ? parent.width : Math.min(parent.width - 32, 1500)
    height: compact ? parent.height : Math.min(parent.height - 32, 950)
    padding: compact ? 10 : 16
    closePolicy: tab === "resolution" ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    background: Rectangle { color: Theme.surface; radius: review.compact ? 0 : 10; border.color: Theme.rule }
    Overlay.modal: Rectangle { color: Theme.scrim }

    Settings {
        id: preferences
        category: "syncConflictBrowser"
        property int listWidth: 340
    }

    function key(row) { return [row.entity || "", row.id || "", row.seq || ""].join("/") }
    function target(row) { return { entity: row.entity, id: row.id, seq: row.seq } }
    function reopenTarget(row) {
        const result = target(row)
        if (row.batchId) result.batchId = row.batchId
        if (row.revision !== undefined) result.revision = row.revision
        return result
    }
    function deckLabel(id) {
        const deck = (app.decks || []).find(value => value.id === id)
        return deck ? deck.name : id ? "Deck " + String(id).slice(0, 8) : "Other conflicts"
    }
    function buildList() {
        const groups = []
        const byId = ({})
        for (const row of rows) {
            const deckId = String(row.deckId || (row.entity === "deck" ? row.id : ""))
            if (!byId[deckId]) {
                byId[deckId] = { heading: true, deckId: deckId, name: deckLabel(deckId), entries: [] }
                groups.push(byId[deckId])
            }
            byId[deckId].entries.push(row)
        }
        groups.sort((a, b) => a.name.localeCompare(b.name) || a.deckId.localeCompare(b.deckId))
        const result = []
        for (const group of groups) {
            result.push(group)
            if (!collapsed[group.deckId])
                for (const row of group.entries) result.push({ heading: false, row: row, deckId: group.deckId })
        }
        return result
    }
    function toggleDeck(deckId) {
        const value = Object.assign({}, collapsed)
        value[deckId] = !value[deckId]
        collapsed = value
    }
    function selectDeck(group) {
        const keys = new Set(selectedKeys)
        const all = group.entries.every(row => keys.has(key(row)))
        for (const row of group.entries) {
            if (all) keys.delete(key(row))
            else keys.add(key(row))
        }
        selectedKeys = Array.from(keys)
    }
    function inspect(row) {
        if (!row || sync.busy) return
        focusedKey = key(row)
        phoneDetail = true
        sync.loadWorkspace(category, target(row), 0)
    }
    function select(row, modifiers) {
        const id = key(row)
        let selection = []
        if (modifiers & Qt.ShiftModifier && anchorKey) {
            const start = rows.findIndex(item => key(item) === anchorKey)
            const end = rows.findIndex(item => key(item) === id)
            if (start >= 0 && end >= 0)
                selection = rows.slice(Math.min(start, end), Math.max(start, end) + 1).map(key)
        } else if (modifiers & Qt.ControlModifier || modifiers & Qt.MetaModifier) {
            selection = selectedKeys.slice()
            const existing = selection.indexOf(id)
            if (existing < 0) selection.push(id)
            else selection.splice(existing, 1)
            anchorKey = id
        } else {
            selection = [id]
            anchorKey = id
        }
        selectedKeys = selection
        inspect(row)
    }
    function selectAll() { selectedKeys = rows.map(key) }
    function showCategory(status, entity, id) {
        category = status
        tab = "view"
        selectedKeys = []
        focusedKey = ""
        phoneDetail = !!entity && !!id
        pendingTarget = phoneDetail
        open()
        sync.loadWorkspace(status, entity && id ? { entity: entity, id: id } : {}, 0)
    }
    function startResolution(row) {
        if (row && !selectedKeys.includes(key(row))) selectedKeys = [key(row)]
        if (row && key(row) !== focusedKey) inspect(row)
        if (selectedKeys.length) tab = "resolution"
    }
    readonly property bool hasLocalOnlyVersion: (detail.versions || []).some(version =>
        !!(version.record || version.lastRecord)?.localOnly)
    function openHistory() {
        category = "resolved"
        tab = "view"
        selectedKeys = []
        focusedKey = ""
        phoneDetail = false
        pendingTarget = false
        sync.loadWorkspace("resolved", {}, 0)
    }
    function openConflicts() {
        category = "open"
        tab = "view"
        selectedKeys = []
        focusedKey = ""
        phoneDetail = false
        pendingTarget = false
        sync.loadWorkspace("open", {}, 0)
    }
    onClosed: sync.closeConflictReview()
    onWorkspaceChanged: {
        if (!pendingTarget || !detail.id || !detail.seq) return
        const row = rows.find(value => key(value) === key(detail))
        if (!row) return
        selectedKeys = [key(row)]
        anchorKey = key(row)
        focusedKey = key(row)
        pendingTarget = false
    }

    Connections {
        target: sync
        function onWorkspaceCommitted(kind) {
            if (!review.visible) return
            review.selectedKeys = []
            review.tab = "view"
            review.focusedKey = ""
            review.phoneDetail = false
            review.pendingTarget = false
            if (kind === "reopen") review.category = "open"
            sync.loadWorkspace(review.category, {}, 0)
        }
    }

    contentItem: ColumnLayout {
        spacing: 10
        RowLayout {
            Layout.fillWidth: true
            AppButton {
                visible: review.compact && review.phoneDetail && review.tab === "view"
                text: "Back"
                onClicked: review.phoneDetail = false
            }
            Label {
                Layout.fillWidth: true
                text: review.category === "resolved" ? "Resolution history" : "Synchronization conflicts"
                color: Theme.ink
                font.bold: true
                font.pixelSize: 18
                elide: Text.ElideRight
            }
            AppButton {
                text: review.category === "open" ? "History" : "Open conflicts"
                enabled: !sync.busy
                onClicked: review.category === "open" ? review.openHistory() : review.openConflicts()
            }
            AppButton { text: "Close"; onClicked: review.close() }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: review.category === "open"
            AppTabButton {
                text: "View"
                checked: review.tab === "view"
                onClicked: review.tab = "view"
                Layout.preferredWidth: 120
            }
            AppTabButton {
                text: "Resolution"
                checked: review.tab === "resolution"
                enabled: review.selectedRows.length > 0
                onClicked: review.tab = "resolution"
                Layout.preferredWidth: 140
            }
            Item { Layout.fillWidth: true }
            AppButton {
                visible: review.selectedRows.length > 1 && review.tab === "view"
                text: "Resolve " + review.selectedRows.length
                primary: true
                enabled: !sync.busy
                onClicked: review.startResolution(null)
            }
        }
        Label {
            visible: !!sync.workspaceError
            text: sync.workspaceError
            textFormat: Text.PlainText
            color: Theme.error
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        Label {
            visible: sync.busy
            text: "Loading synchronization conflicts..."
            color: Theme.inkMuted
        }
        Label {
            visible: !sync.busy && !sync.workspaceError && review.rows.length === 0
            text: review.category === "open" ? "No open conflicts." : "No resolved conflicts."
            color: Theme.inkMuted
            Layout.fillWidth: true
        }

        RowLayout {
            visible: review.tab === "view" && review.rows.length > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0
            ListView {
                id: conflictList
                visible: !review.compact || !review.phoneDetail
                Layout.fillWidth: !review.showingDetails
                Layout.preferredWidth: review.showingDetails ? Math.min(preferences.listWidth, parent.width * 0.45) : -1
                Layout.fillHeight: true
                Layout.minimumWidth: review.showingDetails ? 180 : 0
                clip: true
                model: review.listRows
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AlwaysOn }
                Keys.onPressed: event => {
                    if (event.key === Qt.Key_A && (event.modifiers & Qt.ControlModifier)) {
                        review.selectAll(); event.accepted = true
                    } else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Space) && currentIndex >= 0) {
                        const entry = review.listRows[currentIndex]
                        if (entry.heading) review.toggleDeck(entry.deckId)
                        else review.select(entry.row, event.modifiers)
                        event.accepted = true
                    }
                }
                delegate: Item {
                    id: listEntry
                    required property var modelData
                    required property int index
                    width: ListView.view.width - 14
                    height: modelData.heading ? 48 : rowContent.implicitHeight + 20
                    Rectangle {
                        anchors.fill: parent
                        color: !listEntry.modelData.heading && review.selectedKeys.includes(review.key(listEntry.modelData.row))
                            ? Theme.accentSoft : Theme.transparent
                        border.color: !listEntry.modelData.heading && review.focusedKey === review.key(listEntry.modelData.row)
                            ? Theme.accent : Theme.rule
                        border.width: !listEntry.modelData.heading && review.focusedKey === review.key(listEntry.modelData.row) ? 2 : 1
                    }
                    RowLayout {
                        id: rowContent
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: 8
                        spacing: 8
                        AppButton {
                            visible: !!listEntry.modelData.heading
                            text: review.collapsed[listEntry.modelData.deckId] ? "+" : "-"
                            hint: review.collapsed[listEntry.modelData.deckId] ? "Expand deck" : "Collapse deck"
                            Accessible.name: hint
                            implicitWidth: 38
                            onClicked: review.toggleDeck(listEntry.modelData.deckId)
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: 3
                            Label {
                                Layout.fillWidth: true
                                text: listEntry.modelData.heading
                                    ? listEntry.modelData.name + " (" + listEntry.modelData.entries.length + ")"
                                    : String(listEntry.modelData.row.title || (listEntry.modelData.row.entity === "deck" ? "Deck" : "Card"))
                                textFormat: Text.PlainText
                                color: Theme.ink
                                font.bold: !!listEntry.modelData.heading
                                elide: Text.ElideRight
                            }
                            Label {
                                visible: !listEntry.modelData.heading
                                Layout.fillWidth: true
                                text: listEntry.modelData.heading ? "" : (listEntry.modelData.row.deleted ? "Deletion and edit" : "Competing changes")
                                    + "  " + String(listEntry.modelData.row.createdAt || "")
                                color: Theme.inkMuted
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }
                            Label {
                                visible: !listEntry.modelData.heading
                                Layout.fillWidth: true
                                text: listEntry.modelData.heading ? "" : (listEntry.modelData.row.deviceIds || []).map(id =>
                                    id === review.workspace.deviceId ? "This device" : "Device " + String(id).slice(0, 8)).join(", ")
                                color: Theme.inkMuted
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }
                        }
                        AppButton {
                            visible: !!listEntry.modelData.heading && review.category === "open"
                            text: "Select deck"
                            onClicked: review.selectDeck(listEntry.modelData)
                        }
                        AppButton {
                            visible: !listEntry.modelData.heading && review.category === "open" && !review.showingDetails
                            text: "Resolve"
                            enabled: !sync.busy
                            onClicked: { review.select(listEntry.modelData.row, Qt.NoModifier); review.startResolution(listEntry.modelData.row) }
                        }
                    }
                    TapHandler {
                        acceptedButtons: Qt.LeftButton
                        onTapped: (point, button) => {
                            conflictList.currentIndex = listEntry.index
                            conflictList.forceActiveFocus()
                            if (listEntry.modelData.heading) review.toggleDeck(listEntry.modelData.deckId)
                            else review.select(listEntry.modelData.row, Qt.application.keyboardModifiers)
                        }
                        onLongPressed: {
                            if (!listEntry.modelData.heading) review.select(listEntry.modelData.row, Qt.ControlModifier)
                        }
                    }
                }
            }
            Rectangle {
                visible: review.showingDetails && !review.compact
                Layout.fillHeight: true
                Layout.preferredWidth: 8
                color: dividerHover.hovered ? Theme.accent : Theme.rule
                HoverHandler { id: dividerHover; cursorShape: Qt.SplitHCursor }
                DragHandler {
                    id: dividerDrag
                    target: null
                    property real initialWidth: 0
                    onActiveChanged: if (active) initialWidth = preferences.listWidth
                    onTranslationChanged: if (active)
                        preferences.listWidth = Math.max(180, Math.min(650, initialWidth + translation.x))
                }
                focus: true
                Keys.onLeftPressed: preferences.listWidth = Math.max(180, preferences.listWidth - 20)
                Keys.onRightPressed: preferences.listWidth = Math.min(650, preferences.listWidth + 20)
                Accessible.name: "Resize conflict list"
            }
            ColumnLayout {
                visible: review.showingDetails
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                spacing: 8
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: (review.detail.entity === "deck" ? "Deck" : "Card")
                              + (review.hasLocalOnlyVersion ? " · Local only in one or more versions" : "")
                        elide: Text.ElideRight
                        color: Theme.ink
                        font.bold: true
                    }
                    AppButton {
                        visible: review.category === "open"
                        text: "Resolve"
                        primary: true
                        enabled: !sync.busy && review.selectedRows.length > 0
                        onClicked: review.startResolution(null)
                    }
                    AppButton {
                        visible: review.category === "resolved"
                        text: review.selectedRows.length > 1 ? "Reopen selected" : "Reopen conflict"
                        enabled: !sync.busy
                        onClicked: reopenConfirmation.open()
                    }
                    AppButton {
                        visible: review.category === "resolved" && !!review.detail.batchId
                        text: "Select batch"
                        hint: "Select all resolutions from this batch"
                        onClicked: review.selectedKeys = review.rows.filter(row => row.batchId === review.detail.batchId).map(review.key)
                    }
                }
                SyncConflictComparison {
                    id: comparison
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 0
                    detail: review.detail
                    deviceId: String(review.workspace.deviceId || "")
                    compact: review.compact
                    selections: review.comparisonSelections
                    inspected: review.comparisonInspected
                }
            }
        }
        ColumnLayout {
            visible: review.tab === "resolution" && review.category === "open"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            spacing: 8
            RowLayout {
                Layout.fillWidth: true
                Label { text: "Comparison"; color: Theme.ink; font.bold: true; Layout.fillWidth: true }
                AppButton {
                    text: review.comparisonVisible ? "Collapse" : "Expand"
                    onClicked: review.comparisonVisible = !review.comparisonVisible
                }
            }
            SyncConflictComparison {
                visible: review.comparisonVisible && review.hasDetail
                Layout.fillWidth: true
                Layout.preferredHeight: review.comparisonVisible ? Math.max(160, parent.height * 0.42) : 0
                Layout.minimumHeight: 0
                detail: review.detail
                deviceId: String(review.workspace.deviceId || "")
                compact: review.compact
                selections: review.comparisonSelections
                inspected: review.comparisonInspected
            }
            ResolutionPane {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                ui: review.ui
                rows: review.selectedRows
                detail: review.detail
                onFinished: review.tab = "view"
                onInspectRequested: row => review.inspect(row)
            }
        }
    }

    Dialog {
        id: reopenConfirmation
        parent: Overlay.overlay
        modal: true
        anchors.centerIn: parent
        width: Math.min(520, parent.width - 24)
        padding: 16
        closePolicy: Popup.NoAutoClose
        background: Rectangle { color: Theme.surface; radius: 8; border.color: Theme.rule }
        contentItem: ColumnLayout {
            Label { text: "Reopen conflict?"; color: Theme.ink; font.bold: true; font.pixelSize: 17 }
            Label {
                Layout.fillWidth: true
                text: (review.selectedRows.length > 1 ? review.selectedRows.length + " conflicts will reopen. " : "")
                    + "Existing results, independent copies, later edits and reviews remain available. Conflicted cards leave the review queue until resolved."
                color: Theme.ink
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton { text: "Cancel"; onClicked: reopenConfirmation.close() }
                AppButton {
                    text: "Reopen conflict"
                    primary: true
                    onClicked: {
                        sync.submitWorkspace("reopen", review.workspace.cursor,
                            review.selectedRows.map(review.reopenTarget))
                        reopenConfirmation.close()
                    }
                }
            }
        }
    }
}
