import QtQuick
import QtTest
import "../../src"

// Exercise both views without opening real files or launching a helper.
Item {
    id: fixture
    width: 850
    height: 830
    readonly property var theme: ({
        canNavigate: true, choosing: true, dark: false, rtl: false,
        ink: "black", quiet: "grey", buttonInk: "white", accent: "blue",
        success: "green", danger: "red", gold: "orange", surface: "white",
        outline: "grey", canvas: "white", vaultTone: () => "green", vaultText: () => "Open"
    })
    QtObject {
        id: backend
        property bool canBrowse: true
        property bool mounted: true
        property bool ready: true
        property bool exists: true
        property bool busy: false
        property bool messageIsError: false
        property string statusKey: "open"
        property var files: browser
        property var singleFile: helper
    }
    QtObject {
        id: browser
        signal changed()
        signal discarded()
        property bool inVault: false
        property bool hasFolder: true
        property bool canGoUp: false
        property bool busy: false
        property bool failed: false
        property bool truncated: false
        property bool hiddenPartial: false
        property int hiddenCount: 0
        property string folder: "Test"
        property string breadcrumb: "Test"
        readonly property var rows: [
            "alpha.txt", "bravo.txt", "copy.pqk", "legacy.age", "package.share.age",
            "file.pqkey", "secret.identity", "backup.prokyon-key"
        ].map((name, index) => ({ name, folder: false, size: index, stamp: name,
                                  status: inVault ? "inside" : "outside" }))
    }
    QtObject {
        id: helper
        property bool pqAvailable: true
        property bool available: true
        property bool busy: false
        property bool failed: false
        property string note: ""
        signal applyLevel(int index, int level)
    }
    FilesView {
        id: files
        anchors.fill: parent
        shell: fixture.theme
    }
    WorkspacePane {
        id: pane
        visible: !files.visible
        width: 390
        height: parent.height
        shell: fixture.theme
        inside: backend.files.inVault
        browser: backend.files
        vaultName: "Test"
        matches: ({})
    }
    SignalSpy { id: apply; target: helper; signalName: "applyLevel" }
    SignalSpy { id: one; target: pane; signalName: "protectFile" }
    SignalSpy { id: batch; target: pane; signalName: "protectSelection" }
    TestCase {
        name: "FileActions"
        when: windowShown
        function init() {
            browser.discarded()
            helper.pqAvailable = true
            files.sortColumn = "name"
            files.sortDescending = false
            pane.selected = []
            apply.clear()
            one.clear()
            batch.clear()
        }
        function locations() {
            return [{ tag: "local", inside: false }, { tag: "vault", inside: true }]
        }
        function test_levels_data() { return locations() }
        function test_levels(data) {
            browser.inVault = data.inside
            files.visible = true
            const list = findChild(files, "fileList")
            tryVerify(() => !!list.itemAtIndex(7))
            const picker = findChild(list.itemAtIndex(0), "fileLevel")
            const lock = findChild(list.itemAtIndex(0), "previewFileAction")
            compare(picker.count, data.inside ? 2 : 4)
            compare(picker.currentValue, 4)
            mouseClick(lock)
            compare(Array.from(apply.signalArguments[0]), [0, 4])
            for (const i of [2, 3]) {
                const unlock = findChild(list.itemAtIndex(i), "previewFileAction")
                mouseClick(unlock)
                compare(Array.from(apply.signalArguments[i - 1]), [i, 0])
            }
            for (const i of [5, 6, 7])
                verify(!findChild(list.itemAtIndex(i), "previewFileAction"))
            helper.pqAvailable = false
            verify(!lock.enabled)
            verify(!findChild(list.itemAtIndex(2), "previewFileAction"))
            picker.activated(0)
            compare(picker.currentValue, data.inside ? 2 : 1)
            verify(lock.enabled)
            mouseClick(lock)
            compare(Array.from(apply.signalArguments[3]), [0, data.inside ? 2 : 1])
            verify(!findChild(list.itemAtIndex(1), "previewFileAction").enabled)
        }
        function test_sortedKeyboard_data() { return locations() }
        function test_sortedKeyboard(data) {
            browser.inVault = data.inside
            files.visible = true
            files.sortBy("level")
            const list = findChild(files, "fileList")
            tryVerify(() => list.itemAtIndex(7)?.sourceIndex === 1)
            findChild(list.itemAtIndex(7), "fileLevel").forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Up)
            tryVerify(() => list.itemAtIndex(6)?.sourceIndex === 1)
            const picker = findChild(list.itemAtIndex(6), "fileLevel")
            verify(picker.activeFocus)
            compare(picker.currentValue, data.inside ? 2 : 3)
            keyClick(Qt.Key_Down)
            tryVerify(() => list.itemAtIndex(7)?.sourceIndex === 1)
            compare(findChild(list.itemAtIndex(7), "fileLevel").currentValue, 4)
            compare(apply.count, 0)
        }
        function test_workspace_data() { return locations() }
        function test_workspace(data) {
            browser.inVault = data.inside
            files.visible = false
            const action = findChild(pane, pane.prefix + "ProtectFile")
            compare(pane.selectable, [0, 1, 2, 3, 4])
            for (const i of [0, 2, 3, 4]) {
                pane.selected = [i]
                verify(action.enabled && action.visible)
                verify(waitForPolish(pane))
                mouseClick(action)
                compare(one.signalArguments[one.count - 1][0], i)
            }
            compare(one.count, 4)
            pane.selected = [0, 2]
            verify(!action.enabled)
            pane.selected = [1, 3]
            verify(!action.enabled)
            findChild(pane, pane.prefix + "Row0").forceActiveFocus()
            keyClick(Qt.Key_A, Qt.ControlModifier)
            compare(pane.selected, [0, 1])
            verify(action.enabled)
            verify(waitForPolish(pane))
            mouseClick(action)
            compare(batch.count, 1)
            compare(one.count, 4)
            helper.pqAvailable = false
            verify(!action.enabled)
            pane.selected = [2]
            verify(!action.enabled)
            pane.selected = [3]
            verify(action.enabled)
            pane.beginSearch()
            pane.filter = "txt"
            keyClick(Qt.Key_A, Qt.ControlModifier)
            compare(pane.selected, [])
            compare(findChild(pane, pane.prefix + "Filter").selectedText, "txt")
            pane.endSearch()
        }
    }
}
