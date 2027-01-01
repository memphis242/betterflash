import QtQuick
import QtQuick.Controls

AppMenu {
    id: menu
    required property var ui
    property string cardId: ""
    property Dialog detailView: null
    signal beforeAction()

    readonly property var card: ui.cardById(cardId)
    readonly property bool cardAvailable: !!card && !!card.id
    readonly property bool cardReadable: cardAvailable && !(card.loadError && card.loadError.code)

    function cardName() {
        return ui.compactText(card.front || "").slice(0, 80)
    }

    AppMenuItem { glyph: "cards"
        text: "View card"
        visible: !menu.detailView
        height: visible ? implicitHeight : 0
        enabled: menu.cardAvailable
        onTriggered: {
            menu.beforeAction()
            menu.ui.selectedCardId = menu.cardId
            menu.ui.openSelectedDetail()
        }
    }
    AppMenuItem { glyph: "edit"
        text: "Edit card"
        enabled: menu.cardAvailable && !app.busy
        onTriggered: {
            if (menu.detailView) {
                menu.close()
                Qt.callLater(menu.detailView.requestEdit)
                return
            }
            menu.beforeAction()
            menu.ui.openCardEditor(menu.cardId)
        }
    }
    AppMenuItem { glyph: "mic"
        text: "Record narration"
        enabled: menu.cardReadable
        onTriggered: {
            if (!menu.detailView) menu.beforeAction()
            menu.ui.openCardNarration(menu.cardId)
        }
    }
    AppMenuItem { glyph: "arrow-right"
        text: "Move card"
        enabled: menu.cardAvailable && !app.busy
        onTriggered: {
            menu.beforeAction()
            menu.ui.openMoveCard(menu.cardId)
        }
    }
    AppMenuItem { glyph: "this-device"
        objectName: "cardLocalOnly"
        readonly property bool marked: !!menu.card && !!menu.card.localOnly
        text: marked ? "Remove local only mark" : "Mark local only"
        enabled: menu.cardAvailable && !app.busy
        hint: marked
            ? (menu.ui.deckById(menu.card.deckId || "").localOnlyEffective
                ? "Remove this card's own mark. Its deck is local only, so the card stays local only."
                : "Allow remote models and services to receive this card again.")
            : "Keep this card away from remote models, embeddings, web search, and cloud speech."
        onTriggered: app.setCardLocalOnly(menu.cardId, !marked)
    }
    AppMenuSeparator {}
    AppMenuItem { glyph: "cards"
        text: "Generate similar card"
        enabled: menu.cardReadable && !app.busy
        onTriggered: {
            menu.beforeAction()
            menu.ui.openGenerateSimilar(menu.cardId)
        }
    }
    AppMenuItem { glyph: "robot"
        text: "Ask"
        enabled: menu.cardReadable
        ToolTip.visible: hovered
        ToolTip.text: "Open chats about this card with read-only information retrieval tools."
        onTriggered: menu.detailView ? menu.detailView.showChat() : menu.ui.openCardChat(menu.cardId)
    }
    AppMenuItem { glyph: "book"
        text: "Recall and study help"
        visible: !!menu.detailView
        height: visible ? implicitHeight : 0
        enabled: menu.cardAvailable
        onTriggered: menu.ui.openStudyGuidance(menu.cardId, "")
    }
    AppMenuItem { glyph: "check"
        objectName: "menuCheckCorrectness"
        text: "Check correctness"
        enabled: menu.cardReadable && !app.busy && !cardChecker.busy
        ToolTip.visible: hovered
        ToolTip.text: "Check this saved card's facts and logic with the configured model."
        onTriggered: menu.ui.openCardCheck("correctness", menu.card.front, menu.card.back, menu.card.kind, true, menu.cardId)
    }
    AppMenuItem { glyph: "check"
        objectName: "menuCheckCompleteness"
        text: "Check completeness"
        enabled: menu.cardReadable && !app.busy && !cardChecker.busy
        ToolTip.visible: hovered
        ToolTip.text: "Look for missing parts or qualifications within this saved card's scope."
        onTriggered: menu.ui.openCardCheck("completeness", menu.card.front, menu.card.back, menu.card.kind, true, menu.cardId)
    }
    AppMenuItem { glyph: "check"
        text: "Dismiss check follow-up"
        visible: menu.cardAvailable && menu.ui.hasCheckFollowUp(menu.card)
        height: visible ? implicitHeight : 0
        enabled: menu.cardReadable && !app.busy
        ToolTip.visible: hovered
        ToolTip.text: "Remove correctness and completeness follow-up marks. Keeps other tags and review schedules."
        onTriggered: menu.ui.dismissCheckFollowUp(menu.cardId)
    }
    AppMenuItem { glyph: "edit"
        text: "Suggest tags"
        enabled: menu.cardReadable && !app.busy && !tagAssistant.busy
        ToolTip.visible: hovered
        ToolTip.text: "Choose tags for this card from its deck's saved vocabulary, using the configured model."
        onTriggered: { menu.beforeAction(); menu.ui.openCardTags(menu.cardId) }
    }
    AppMenuItem { glyph: "atom"
        text: "Atomicize card"
        enabled: menu.cardReadable
        ToolTip.visible: hovered
        ToolTip.text: "Preview proposed focused cards split from distinct ideas before applying them."
        onTriggered: {
            menu.beforeAction()
            menu.ui.openAtomicize(menu.cardId)
        }
    }
    AppMenuItem { glyph: "empty-box"
        text: "Reset card"
        visible: app.developmentToolsEnabled
        height: visible ? implicitHeight : 0
        enabled: menu.cardAvailable && !app.busy
        ToolTip.visible: hovered
        ToolTip.text: "Reset scheduling, difficulty and review counts without deleting the card. Retained review history is preserved."
        onTriggered: {
            menu.beforeAction()
            menu.ui.confirmReset("card", menu.cardId, menu.cardName())
        }
    }
    AppMenuSeparator {}
    AppMenuItem { glyph: "close"; danger: true
        text: "Delete card"
        enabled: menu.cardAvailable
        onTriggered: {
            menu.beforeAction()
            menu.ui.confirmDelete("card", menu.cardId, menu.cardName())
        }
    }
}
