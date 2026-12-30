import QtQuick
import QtQuick.Controls

AppMenu {
    id: menu
    required property var ui
    property string deckId: ""
    property bool headerMode: false
    signal beforeAction()

    readonly property var deck: ui.deckById(deckId)
    readonly property bool deckAvailable: !!deck && !!deck.id

    function selectDeck(stayOnPage) {
        if (menu.deckAvailable)
            menu.ui.setDeck(menu.deckId, stayOnPage)
    }

    AppMenuItem { glyph: "plus"
        visible: menu.headerMode
        height: visible ? implicitHeight : 0
        text: "New deck"
        enabled: !app.busy
        onTriggered: { menu.beforeAction(); menu.ui.openDeckEditor("") }
    }
    AppMenuSeparator { visible: menu.headerMode }

    AppMenuItem { glyph: "plus"
        text: "Add card"
        enabled: menu.deckAvailable && !app.busy
        onTriggered: { menu.beforeAction(); menu.selectDeck(true); menu.ui.openCardEditor("") }
    }
    AppMenuItem { glyph: "card-add"
        objectName: "deckGenerateNewCard"
        text: "Generate New Card"
        enabled: menu.deckAvailable && !app.busy && !cardGenerator.busy
        onTriggered: { menu.beforeAction(); menu.ui.openGenerateNewCard(menu.deckId) }
    }
    AppMenuItem { glyph: "check"
        text: "Check correctness"
        enabled: menu.deckAvailable && !app.busy && !cardChecker.busy && !deckChecker.busy
        onTriggered: { menu.beforeAction(); menu.ui.openDeckCheck(menu.deckId, "correctness") }
    }
    AppMenuItem { glyph: "check"
        text: "Check completeness"
        enabled: menu.deckAvailable && !app.busy && !cardChecker.busy && !deckChecker.busy
        onTriggered: { menu.beforeAction(); menu.ui.openDeckCheck(menu.deckId, "completeness") }
    }
    AppMenuItem { glyph: "edit"
        text: "Manage tags / Suggest card tags"
        enabled: menu.deckAvailable && !app.busy && !tagAssistant.busy
        onTriggered: { menu.beforeAction(); menu.ui.openDeckTags(menu.deckId) }
    }
    AppMenuItem { glyph: "folder"
        text: "Add subdeck"
        enabled: menu.deckAvailable && !app.busy
        onTriggered: { menu.beforeAction(); menu.ui.openDeckEditor("", menu.deckId) }
    }
    AppMenuItem { glyph: "edit"
        text: "Rename deck"
        enabled: menu.deckAvailable && !app.busy
        onTriggered: { menu.beforeAction(); menu.ui.openDeckEditor(menu.deckId) }
    }
    AppMenuItem { glyph: "this-device"
        objectName: "deckLocalOnly"
        readonly property bool marked: !!menu.deck && !!menu.deck.localOnly
        text: marked ? "Remove local only mark" : "Mark local only"
        enabled: menu.deckAvailable && !app.busy
        hint: marked
            ? (menu.ui.deckById(menu.deck.parentId || "").localOnlyEffective
                ? "Remove this deck's own mark. A parent deck is local only, so this deck stays local only."
                : "Allow remote models and services to receive this deck again. Cards and subdecks with their own mark keep it.")
            : "Keep this deck, its subdecks, and their cards away from remote models, embeddings, web search, and cloud speech."
        onTriggered: app.setDeckLocalOnly(menu.deckId, !marked)
    }
    AppMenuSeparator {}
    AppMenuItem { glyph: "review-flip"
        text: "Start review"
        enabled: menu.deckAvailable && !app.busy
        onTriggered: {
            menu.beforeAction()
            menu.selectDeck(false)
            menu.ui.page = 0
            app.startReview(menu.deckId)
        }
    }
    AppMenuItem { glyph: "calendar-page"
        text: "Heatmap"
        enabled: menu.deckAvailable
        onTriggered: { menu.beforeAction(); menu.ui.openDeckHeatmap(menu.deckId) }
    }
    AppMenuItem { glyph: "empty-box"
        text: "Reset deck state"
        visible: app.developmentToolsEnabled
        height: visible ? implicitHeight : 0
        enabled: menu.deckAvailable && !app.busy
        onTriggered: { menu.beforeAction(); menu.ui.confirmReset("deck", menu.deckId, menu.deck.name) }
    }
    AppMenuSeparator {}
    AppMenuItem { glyph: "pin"
        text: "Checkpoint"
        enabled: menu.deckAvailable && !app.busy
        onTriggered: { menu.beforeAction(); menu.ui.openDeckCheckpoint(menu.deckId, false) }
    }
    AppMenuItem { glyph: "clock"
        text: "Restore to known checkpoint"
        enabled: menu.deckAvailable && !app.busy
        onTriggered: { menu.beforeAction(); menu.ui.openDeckCheckpoint(menu.deckId, true) }
    }
    AppMenuSeparator {}
    AppMenuItem { glyph: "close"; danger: true
        text: "Delete deck"
        enabled: menu.deckAvailable && !app.busy
        onTriggered: { menu.beforeAction(); menu.ui.confirmDelete("deck", menu.deckId, menu.deck.name) }
    }
}
