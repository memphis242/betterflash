import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtCore
import "CardDifficulty.js" as CardDifficulty

Item {
    id: comparison
    required property var detail
    property string deviceId: ""
    property bool compact: false
    property bool rawMarkdown: false
    property bool showUnchanged: false
    property bool showAll: false
    property bool showAncestor: true
    property var selections: ({})
    property var inspected: ({})
    property int leftIndex: 0
    property int rightIndex: 0
    readonly property var versions: detail.versions || []
    readonly property string identity: [detail.entity || "", detail.id || "", detail.seq || ""].join("/")
    readonly property var ancestor: detail.ancestor || null
    readonly property var ancestorRecord: ancestor ? ancestor.record : null
    signal selectionChanged()

    Settings {
        id: comparisonSettings
        category: "syncComparison"
        property int columnWidth: 360
    }

    function versionKey(version) {
        return String(version?.deviceId || "") + "/" + String(version?.seq || "")
    }
    function label(version) {
        if (!version) return "Common ancestor"
        const device = version.deviceId === deviceId ? "This device"
             : "Device " + String(version.deviceId || "").slice(0, 8)
        const name = version.current ? "Current version - " + device : device
        return name + (inspected[identity + "/" + versionKey(version)] ? "" : " - not inspected")
    }
    function markInspected(version) {
        if (!version) return
        const key = identity + "/" + versionKey(version)
        if (!inspected[key]) { inspected[key] = true; inspectedChanged() }
    }
    function selectSide(side, index) {
        if (index < 0 || index >= versions.length) return
        if (side === "left") leftIndex = index
        else rightIndex = index
        selections[identity] = { left: versionKey(versions[leftIndex]), right: versionKey(versions[rightIndex]) }
        selectionsChanged()
        markInspected(versions[index])
        selectionChanged()
    }
    function restoreSelection() {
        let left = versions.findIndex(v => v.deviceId === deviceId)
        if (left < 0) left = 0
        let right = versions.length > 1 ? (left === 0 ? 1 : 0) : left
        for (let i = 0; i < versions.length; ++i) {
            if (i !== left && String(versions[i].createdAt || "") > String(versions[right]?.createdAt || "")) right = i
        }
        const saved = selections[identity]
        if (saved) {
            const savedLeft = versions.findIndex(v => versionKey(v) === saved.left)
            const savedRight = versions.findIndex(v => versionKey(v) === saved.right)
            if (savedLeft >= 0) left = savedLeft
            if (savedRight >= 0) right = savedRight
        }
        leftIndex = left
        rightIndex = right
        if (versions.length) {
            markInspected(versions[leftIndex])
            markInspected(versions[rightIndex])
        }
        viewport.contentX = 0
    }
    onIdentityChanged: restoreSelection()
    onVersionsChanged: restoreSelection()

    function escapeHtml(value) {
        return String(value || "").replace(/&/g, "&amp;").replace(/</g, "&lt;")
            .replace(/>/g, "&gt;").replace(/"/g, "&quot;").replace(/\n/g, "<br>")
    }
    function highlighted(value, base, color) {
        const text = String(value || "")
        const original = String(base || "")
        if (text === original) return escapeHtml(text)
        const words = text.match(/\s+|[^\s]+/g) || []
        const oldWords = original.match(/\s+|[^\s]+/g) || []
        // Bound the comparison so opening a large card remains responsive.
        if (words.length > 250 || oldWords.length > 250)
            return "<span style='color:" + color + "'>" + escapeHtml(text) + "</span>"
        const rows = []
        for (let i = 0; i <= oldWords.length; ++i) rows.push(new Array(words.length + 1).fill(0))
        for (let i = oldWords.length - 1; i >= 0; --i)
            for (let j = words.length - 1; j >= 0; --j)
                rows[i][j] = oldWords[i] === words[j] ? rows[i + 1][j + 1] + 1
                           : Math.max(rows[i + 1][j], rows[i][j + 1])
        const same = new Set()
        let i = 0, j = 0
        while (i < oldWords.length && j < words.length) {
            if (oldWords[i] === words[j]) { same.add(j); ++i; ++j }
            else if (rows[i + 1][j] >= rows[i][j + 1]) ++i
            else ++j
        }
        return words.map((word, index) => same.has(index) || /^\s+$/.test(word)
            ? escapeHtml(word) : "<span style='color:" + color + "'><b>" + escapeHtml(word) + "</b></span>").join("")
    }
    function fields() {
        return detail.entity === "deck"
            ? [{ key: "name", label: "Name" }, { key: "description", label: "Description" },
               { key: "parentId", label: "Parent deck" }, { key: "tagVocabulary", label: "Deck tags" }]
            : [{ key: "front", label: "Front" }, { key: "back", label: "Back" },
               { key: "tags", label: "Tags" }, { key: "manualDifficulty", label: "Difficulty" },
               { key: "deckId", label: "Deck" },
               { key: "kind", label: "Card type" }, { key: "pointCount", label: "Points" },
               { key: "narrations", label: "Recordings" }]
    }
    function fieldValue(record, key) {
        if (!record) return ""
        const value = record[key]
        switch (key) {
        case "deckId":
        case "parentId": {
            if (!value) return key === "parentId" ? "Top level" : ""
            const deck = app.decks.find(d => d.id === value)
            return deck ? deck.name + " (" + value.slice(0,8) + ")" : value
        }
        case "tags": return CardDifficulty.ordinaryTags(value).join(", ")
        case "manualDifficulty": return CardDifficulty.label(record.tags)
        case "tagVocabulary": return (value || []).join(", ")
        case "narrations": return Object.keys(value || {}).map(k => k + " · " + JSON.stringify(value[k])).join("\n")
        default: return value === undefined || value === null ? "" : String(value)
        }
    }
    function differs(key) {
        if (!ancestorRecord) return true
        const value = fieldValue(ancestorRecord,key)
        return versions.some(version => !version.record || fieldValue(version.record,key) !== value)
    }
    function shownColumns() {
        const result = []
        if (showAll) {
            for (let i = 0; i < versions.length; ++i) {
                if (i === 1 && showAncestor) result.push({ ancestor: true })
                result.push({ version: versions[i] })
            }
            if (versions.length < 2 && showAncestor) result.push({ ancestor: true })
        } else {
            if (versions.length) result.push({ version: versions[leftIndex] })
            if (showAncestor) result.push({ ancestor: true })
            if (versions.length > 1) result.push({ version: versions[rightIndex] })
        }
        return result
    }
    function markVisibleVersions() {
        if (!showAll || viewport.width <= 0) return
        const items = shownColumns()
        const columnWidth = Math.max(comparisonSettings.columnWidth, viewport.width / Math.max(1, items.length))
        const first = Math.max(0, Math.floor(viewport.contentX / columnWidth))
        const last = Math.min(items.length - 1, Math.floor((viewport.contentX + viewport.width - 1) / columnWidth))
        for (let i = first; i <= last; ++i) if (items[i].version) markInspected(items[i].version)
    }
    onShowAllChanged: Qt.callLater(markVisibleVersions)

    ColumnLayout {
        anchors.fill: parent
        spacing: 8
        Flow {
            Layout.fillWidth: true
            spacing: 8
            AppComboBox {
                id: leftChoice
                visible: !comparison.showAll && comparison.versions.length > 1
                width: comparison.compact ? 170 : 190
                model: comparison.versions.map(v => comparison.label(v))
                currentIndex: comparison.leftIndex
                comboHint: "Choose the first version"
                onActivated: index => comparison.selectSide("left", index)
            }
            AppComboBox {
                visible: !comparison.showAll && comparison.versions.length > 1
                width: comparison.compact ? 170 : 190
                model: comparison.versions.map(v => comparison.label(v))
                currentIndex: comparison.rightIndex
                comboHint: "Choose the second version"
                onActivated: index => comparison.selectSide("right", index)
            }
            AppButton { text: comparison.showAll ? "Compare two" : "Show all versions"; onClicked: comparison.showAll = !comparison.showAll }
            AppButton { text: comparison.showAncestor ? "Hide ancestor" : "Show ancestor"; onClicked: comparison.showAncestor = !comparison.showAncestor }
            AppButton { text: comparison.rawMarkdown ? "Rendered" : "Raw Markdown"; onClicked: comparison.rawMarkdown = !comparison.rawMarkdown }
            AppButton { text: comparison.showUnchanged ? "Hide unchanged" : "Show unchanged"; onClicked: comparison.showUnchanged = !comparison.showUnchanged }
            AppButton {
                visible: !comparison.compact || comparison.showAll
                text: "Narrower"
                enabled: comparisonSettings.columnWidth > 240
                onClicked: comparisonSettings.columnWidth = Math.max(240, comparisonSettings.columnWidth - 40)
            }
            AppButton {
                visible: !comparison.compact || comparison.showAll
                text: "Wider"
                enabled: comparisonSettings.columnWidth < 800
                onClicked: comparisonSettings.columnWidth = Math.min(800, comparisonSettings.columnWidth + 40)
            }
            AppButton {
                visible: comparisonSettings.columnWidth !== 360
                text: "Reset widths"
                onClicked: comparisonSettings.columnWidth = 360
            }
        }
        Label {
            Layout.fillWidth: true
            text: comparison.versions.length + (comparison.versions.length === 1 ? " version" : " versions")
                  + (comparison.compact ? " - swipe to compare" : "")
            color: Theme.inkMuted
            font.pixelSize: 12
        }
        Flow {
            visible: comparison.compact && !comparison.showAll
            Layout.fillWidth: true
            spacing: 5
            Repeater {
                model: comparison.shownColumns()
                delegate: AppButton {
                    required property var modelData
                    required property int index
                    text: modelData.ancestor ? "Ancestor" : comparison.label(modelData.version)
                    onClicked: {
                        viewport.contentX = index * viewport.width
                        if (modelData.version) comparison.markInspected(modelData.version)
                    }
                }
            }
        }
        Flickable {
            id: viewport
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 140
            clip: true
            contentWidth: columns.width
            contentHeight: columns.height
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: Flickable.AutoFlickDirection
            onMovementEnded: {
                if (comparison.compact && !comparison.showAll && width > 0) {
                    contentX = Math.max(0, Math.min(contentWidth - width, Math.round(contentX / width) * width))
                    const column = comparison.shownColumns()[Math.round(contentX / width)]
                    if (column?.version) comparison.markInspected(column.version)
                }
                comparison.markVisibleVersions()
            }
            ScrollBar.horizontal: ScrollBar { policy: viewport.contentWidth > viewport.width ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff }
            ScrollBar.vertical: ScrollBar { policy: viewport.contentHeight > viewport.height ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff }
            Row {
                id: columns
                spacing: 1
                width: Math.max(viewport.width, repeater.count * (comparison.compact && !comparison.showAll
                    ? viewport.width : Math.max(comparisonSettings.columnWidth, viewport.width / Math.max(1, repeater.count))))
                Repeater {
                    id: repeater
                    model: comparison.shownColumns()
                    delegate: Rectangle {
                        id: column
                        required property var modelData
                        readonly property var version: modelData.version || null
                        readonly property bool isAncestor: !!modelData.ancestor
                        readonly property var currentRecord: isAncestor ? comparison.ancestorRecord : (version?.record || version?.lastRecord || null)
                        readonly property bool deleted: !isAncestor && version && !version.record
                        readonly property color changeColor: comparison.versions.findIndex(item => item.seq === version?.seq) % 2 === 0
                            ? Theme.warning : Theme.info
                        width: comparison.compact && !comparison.showAll ? viewport.width
                            : Math.max(comparisonSettings.columnWidth, viewport.width / Math.max(1, repeater.count))
                        height: Math.max(viewport.height, content.implicitHeight + 24)
                        color: Theme.surfaceRaised
                        border.color: Theme.rule
                        ColumnLayout {
                            id: content
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 12
                            anchors.rightMargin: 22
                            spacing: 10
                            Label {
                                Layout.fillWidth: true
                                text: column.isAncestor ? "Common ancestor" : comparison.label(column.version)
                                font.bold: true
                                color: Theme.ink
                                elide: Text.ElideRight
                            }
                            Label {
                                Layout.fillWidth: true
                                text: column.isAncestor && !comparison.ancestor ? "Common ancestor unavailable"
                                    : column.deleted ? "Deleted  " + String(column.version?.createdAt || "")
                                    : String((column.isAncestor ? comparison.ancestor : column.version)?.createdAt || "")
                                color: column.deleted ? Theme.warning : Theme.inkMuted
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }
                            Label {
                                visible: column.deleted && !column.currentRecord
                                text: "No saved content is available."
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                color: Theme.inkMuted
                            }
                            LocalOnlyBadge {
                                readonly property var enclosingDeck: (app.decks || []).find(deck =>
                                    deck.id === (comparison.detail.entity === "deck"
                                        ? column.currentRecord?.id : column.currentRecord?.deckId)) || ({})
                                isDeck: comparison.detail.entity === "deck"
                                record: Object.assign({}, column.currentRecord || ({}), {
                                    localOnlyEffective: !!column.currentRecord?.localOnly || !!enclosingDeck.localOnlyEffective
                                })
                            }
                            Repeater {
                                model: comparison.fields()
                                delegate: ColumnLayout {
                                    required property var modelData
                                    readonly property string value: comparison.fieldValue(column.currentRecord,modelData.key)
                                    readonly property string base: comparison.fieldValue(comparison.ancestorRecord,modelData.key)
                                    visible: !!column.currentRecord && (comparison.showUnchanged || column.deleted || !comparison.ancestorRecord
                                        || (column.isAncestor ? comparison.differs(modelData.key) : value !== base))
                                    Layout.fillWidth: true
                                    spacing: 5
                                    Label { text: parent.modelData.label; color: Theme.inkMuted; font.bold: true }
                                    MarkdownPane {
                                        visible: !comparison.rawMarkdown && !column.deleted && !!parent.value
                                        Layout.fillWidth: true
                                        markdown: parent.value
                                        mediaRoot: app.mediaPath
                                        baseFontSize: 15
                                    }
                                    Label {
                                        visible: comparison.rawMarkdown || column.deleted || !parent.value
                                        Layout.fillWidth: true
                                        textFormat: Text.RichText
                                        text: column.isAncestor || column.deleted || !comparison.ancestorRecord
                                            ? comparison.escapeHtml(parent.value)
                                            : comparison.highlighted(parent.value, parent.base, column.changeColor.toString())
                                        color: column.deleted ? Theme.inkMuted : Theme.ink
                                        font.strikeout: column.deleted && !!parent.value
                                        wrapMode: Text.Wrap
                                    }
                                    Label {
                                        visible: !comparison.rawMarkdown && !column.deleted && !column.isAncestor
                                            && !!comparison.ancestorRecord && parent.value !== parent.base
                                        text: "Changes from ancestor"
                                        color: Theme.inkMuted
                                        font.pixelSize: 11
                                    }
                                    Label {
                                        visible: !comparison.rawMarkdown && !column.deleted && !column.isAncestor
                                            && !!comparison.ancestorRecord && parent.value !== parent.base
                                        Layout.fillWidth: true
                                        textFormat: Text.RichText
                                        text: comparison.highlighted(parent.value, parent.base, column.changeColor.toString())
                                        color: Theme.ink
                                        wrapMode: Text.Wrap
                                    }
                                }
                            }
                        }
                        Rectangle {
                            visible: !comparison.compact || comparison.showAll
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            width: 8
                            color: widthHover.hovered ? Theme.accent : Theme.rule
                            HoverHandler { id: widthHover; cursorShape: Qt.SplitHCursor }
                            DragHandler {
                                id: widthDrag
                                target: null
                                property real initialWidth: 0
                                onActiveChanged: if (active) initialWidth = comparisonSettings.columnWidth
                                onTranslationChanged: if (active)
                                    comparisonSettings.columnWidth = Math.max(240, Math.min(800, initialWidth + translation.x))
                            }
                            focus: true
                            Accessible.name: "Resize comparison columns"
                            Keys.onLeftPressed: comparisonSettings.columnWidth = Math.max(240, comparisonSettings.columnWidth - 20)
                            Keys.onRightPressed: comparisonSettings.columnWidth = Math.min(800, comparisonSettings.columnWidth + 20)
                            ToolTip.visible: widthHover.hovered
                            ToolTip.text: Theme.phonePlatform ? "Drag to resize comparison columns"
                                                        : "Drag or use arrow keys to resize comparison columns"
                        }
                    }
                }
            }
        }
    }
}
