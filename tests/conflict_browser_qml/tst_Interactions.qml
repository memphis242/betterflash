import QtQuick
import QtQuick.Controls
import QtTest
import "."
Item {
    property alias sync: window.sync
    property alias app: window.app
    width: 1100; height: 760
    ApplicationWindow {
    id: window
    visible: true
    width: 1100
    height: 760
    property QtObject app: QtObject {
        property string mediaPath: ""
        property var decks: [{id:"deck",name:"Deck"}]
        property var cards: []
        property bool busy: false
    }
    property QtObject sync: QtObject {
        property bool busy: false
        property string workspaceError: ""
        property string draftError: ""
        property var workspace: ({status:"open",rows:[]})
        signal changed()
        signal workspaceCommitted(string kind)
        property var submitted: null
        property var draftValues: ({})
        property bool failNext: false
        property int loadCalls: 0
        function loadWorkspace(status, target, offset) {
            ++loadCalls
            if (failNext) {
                failNext = false
                workspaceError = "fixture failure"
                changed()
                return
            }
            workspaceError = ""
            const rows = [
                {entity:"card",id:"a",seq:1,title:"Card A",deckId:"deck",revision:"a",deviceIds:["one","two"],versions:[{seq:1,deviceId:"one",deleted:false},{seq:2,deviceId:"two",deleted:false}]},
                {entity:"card",id:"b",seq:2,title:"Card B",deckId:"deck",revision:"b",deviceIds:["one","two"],versions:[{seq:1,deviceId:"one",deleted:false},{seq:2,deviceId:"two",deleted:false}]}
            ]
            const detail = target?.id ? {entity:"card",id:target.id,seq:target.id === "a" ? 1 : 2,revision:target.id,
                versions:[{seq:1,deviceId:"one",record:{id:target.id,front:"Alpha",back:"Answer",kind:"basic"}},
                          {seq:2,deviceId:"two",record:{id:target.id,front:"Beta",back:"Answer",kind:"basic"}}],
                ancestor:{record:{front:"Alpha",back:"Answer"}},history:[],copies:[]} : null
            Qt.callLater(() => { workspace = {status:status,rows:rows,detail:detail,collectionId:"fixture",deviceId:"one",cursor:10}; changed() })
        }
        function closeConflictReview() {}
        function readDraft(id) { return draftValues[id] || ({}) }
        function saveDraft(id,value) { const d = Object.assign({},draftValues); d[id] = value; draftValues=d; return true }
        function restartDrafts() { return true }
        function previewHistory(row,result) {}
        function submitWorkspace(kind,cursor,items) { submitted={kind:kind,cursor:cursor,items:items} }
        function newRecordId() { return "copy" }
    }
    property QtObject ui: QtObject { function dateTime(value) { return String(value || "") } }
    SyncConflictDialog { id: dialog; ui: window.ui }
    Component.onCompleted: dialog.showCategory("open", "card", "a")
    TestCase {
        name: "ConflictInteractions"
        when: window.visible
        function test_busySynchronizationLoadsAfterCompletion() {
            tryVerify(() => dialog.visible && dialog.hasDetail, 3000)
            dialog.close()
            sync.busy = true
            sync.changed()
            const before = sync.loadCalls
            dialog.showCategory("open", "card", "b")
            wait(30)
            compare(sync.loadCalls, before)
            sync.busy = false
            sync.changed()
            tryVerify(() => dialog.hasDetail && dialog.detail.id === "b", 3000)
            dialog.close()
            dialog.showCategory("open", "card", "a")
            tryVerify(() => dialog.hasDetail && dialog.detail.id === "a", 3000)
        }
        function test_desktopAndPhone() {
            dialog.showCategory("open", "card", "a")
            tryVerify(() => dialog.visible && dialog.hasDetail, 3000)
            compare(dialog.selectedRows.length, 1)
            compare(dialog.detail.id, "a")
            dialog.phoneDetail = false
            dialog.focusedKey = ""
            wait(100)
            const list = findChild(dialog.contentItem, "conflictList")
            verify(list !== null)
            const recordA = list.itemAtIndex(1)
            verify(recordA !== null)
            mouseClick(recordA, recordA.width / 2, recordA.height / 2)
            tryVerify(() => dialog.hasDetail && dialog.detail.id === "a", 3000)
            wait(150)
            const recordB = list.itemAtIndex(2)
            verify(recordB !== null)
            mouseClick(recordB, recordB.width / 2, recordB.height / 2, Qt.LeftButton, Qt.ControlModifier)
            tryCompare(dialog, "selectedKeys", ["card/a/1", "card/b/2"], 3000)
            const comparison = findChild(dialog.contentItem, "conflictComparison")
            const resolutionComparison = findChild(dialog.contentItem, "resolutionComparison")
            verify(comparison !== null && resolutionComparison !== null)
            comparison.showAll = true
            comparison.rawMarkdown = true
            dialog.startResolution(null)
            compare(dialog.tab, "resolution")
            tryCompare(dialog, "hasDetail", true, 3000)
            compare(dialog.detail.id, "b")
            verify(resolutionComparison.showAll)
            verify(resolutionComparison.rawMarkdown)
            resolutionComparison.showAncestor = false
            verify(!comparison.showAncestor)
            dialog.tab = "view"
            window.width = 390
            window.height = 780
            wait(100)
            verify(dialog.phoneDetail)
            dialog.phoneDetail = false
            verify(!dialog.showingDetails)
            dialog.close()
        }
        function test_closingWhileBusyCancelsDeferredView() {
            sync.busy = true
            sync.changed()
            const before = sync.loadCalls
            dialog.showCategory("open", "card", "b")
            dialog.close()
            sync.busy = false
            sync.changed()
            wait(30)
            compare(sync.loadCalls, before)
        }
        function test_draftAndConfirm() {
            window.width = 1100
            window.height = 760
            sync.submitted = null
            dialog.showCategory("open", "card", "a")
            tryVerify(() => dialog.visible && dialog.hasDetail && dialog.detail.id === "a", 3000)
            dialog.startResolution(null)
            compare(dialog.tab, "resolution")
            const pane = findChild(dialog.contentItem, "conflictResolutionPane")
            verify(pane !== null)
            tryVerify(() => pane.current !== null, 3000)
            pane.start("manual", dialog.detail.versions[0])
            wait(150)
            compare(pane.record.front, "")
            const front = findChild(pane, "resolutionField_front")
            const back = findChild(pane, "resolutionField_back")
            verify(front !== null)
            verify(back !== null)
            window.requestActivate()
            wait(100)
            front.forceActiveFocus()
            for (const letter of "Front") keyClick(letter)
            back.forceActiveFocus()
            for (const letter of "Back") keyClick(letter)
            tryVerify(() => pane.ready.length === 1, 1000)
            compare(sync.submitted, null)
            pane.ask("commit")
            compare(sync.submitted, null)
            pane.confirm()
            verify(sync.submitted !== null)
            compare(sync.submitted.kind, "resolve")
            compare(sync.submitted.items[0].results[0].edits.front, "Front")
            compare(sync.submitted.items[0].results[0].edits.back, "Back")
            dialog.close()
        }
        function test_failedCategoryChangeDoesNotShowStaleRecords() {
            sync.failNext = false
            dialog.showCategory("open", "card", "a")
            tryVerify(() => dialog.visible && dialog.hasDetail, 3000)
            sync.failNext = true
            dialog.openHistory()
            compare(dialog.rows.length, 0)
            verify(!dialog.hasDetail)
            verify(sync.workspaceError.length > 0)
            dialog.refresh()
            tryVerify(() => dialog.workspace.status === "resolved", 3000)
            dialog.close()
        }
    }
}

}
