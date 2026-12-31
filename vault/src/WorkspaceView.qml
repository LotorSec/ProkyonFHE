import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Rectangle {
    id: page
    objectName: "splitWorkspace"
    required property var shell
    required property Component secretInput
    readonly property var desk: backend.desk
    readonly property color blue: shell.dark ? "#90c6ff" : "#205f99"
    readonly property color wash: shell.dark ? "#223448" : "#e3effc"
    readonly property color line: shell.dark ? "#353940" : "#d9dfe6"
    readonly property color bar: shell.dark ? "#1a1c1f" : "#f5f6f8"
    readonly property string vaultName: backend.currentVault.name || (backend.selectedId ? backend.label : qsTr("Personal"))
    readonly property string target: vaultName + (desk.vault.breadcrumb ? "  /  " + desk.vault.breadcrumb : "")
    readonly property bool modalOpen: editor.visible || review.visible || folders.visible || protect.visible || switcher.visible
        || archive.visible || privateNote.visible || privateEditor.visible || privateViewer.visible || security.visible || shieldPanel.visible || watch.visible || intake.visible
    readonly property bool compact: width < 920
    readonly property bool resumeReview: !!desk.requestPath && backend.canBrowse && shell.canNavigate
    onResumeReviewChanged: if (resumeReview) Qt.callLater(function() {
        if (page.resumeReview && !intake.visible) intake.open()
    })
    property var waiting: []
    property string newLabel: ""
    property var newFolders: []
    color: shell.canvas
    Material.accent: blue
    LayoutMirroring.enabled: shell.rtl
    LayoutMirroring.childrenInherit: true
    Component.onCompleted: {
        desk.activate(true)
        if (!desk.local.hasFolder && !backend.busy) desk.visit(0)
    }
    Component.onDestruction: if (desk) desk.activate(false)

    VaultEditor { id: privateEditor; shell: page.shell }
    PrivateView { id: privateViewer; shell: page.shell }
    ShieldPanel { id: shieldPanel; shell: page.shell }
    readonly property var sharingPanel: shell.sharingPanel
    SecurityCenter {
        id: security; shell: page.shell; vaultName: page.vaultName
        onShowShield: shieldPanel.open()
        onShowSharing: sharingPanel.open()
        onShowWatch: watch.open()
    }
    Shortcut { sequence: "Ctrl+Shift+S"; enabled: page.shell.canNavigate; onActivated: security.open() }
    function chooseVault() { switcher.open() }
    function displayVault(row: var): string {
        if (row.name) return row.name
        if (row.status === "offline") return row.label || qsTr("Disconnected vault")
        return row.id ? row.label : qsTr("Personal")
    }
    function setupVault() { folders.creating = true; folders.open() }
    function newItem(type: string) {
        if (!shell.canNavigate || !desk.beginDraft()) return
        editor.type = type
        editor.open()
    }
    function protectItem(inside: bool, index: int) {
        feedback.text = ""
        const row = (inside ? desk.vault : desk.local).rows[index]
        if (!row) return
        if (row.name.endsWith(".share.age")) {
            sharingPanel.openFor(inside ? desk.vault : desk.local, index, true)
            return
        }
        if (row.name.endsWith(".age") || row.name.endsWith(".pqk")) {
            archive.inside = inside
            archive.index = index
            archive.fileName = row.name
            archive.stamp = row.stamp
            archive.open()
            return
        }
        protect.inside = inside
        protect.index = index
        protect.fileName = row.name
        protect.open()
    }
    function shieldRow(inside: bool, index: int) {
        const browser = inside ? desk.vault : desk.local
        const name = browser.rows[index]?.name || ""
        if (!name.endsWith(".share.age") && (name.endsWith(".age") || name.endsWith(".pqk"))) {
            backend.singleFile.openPrivate(inside, index, false, true)
        } else shieldPanel.openFor(browser, index)
    }
    function preview(indices: var, exporting: bool) {
        feedback.text = ""
        if (!exporting && !backend.mounted) {
            waiting = indices.map(i => desk.local.rows[i].stamp)
            shell.requestVaultAccess()
            return
        }
        if (!desk.prepare(indices, exporting)) return
        review.levels = desk.plan.map(() => exporting ? 1 : page.shell.workspaceLevel)
        review.open()
    }
    // Wait for both scans and their selection invalidation handlers to finish.
    function resume() {
        if (!waiting.length || !backend.canBrowse || desk.vault.busy || desk.local.busy
                || !desk.vault.hasFolder || !desk.local.hasFolder) return
        const rows = desk.local.rows
        const indices = waiting.map(stamp => rows.findIndex(r => r.stamp === stamp))
        waiting = []
        if (indices.every(i => i >= 0)) {
            localPane.selected = indices
            preview(indices, false)
        } else feedback.text = qsTr("The selection changed. Select the files again.")
    }
    Connections {
        target: page.desk
        function onAutomaticCopyStarting() { localPane.rememberSelection(); vaultPane.rememberSelection() }
        function onAutomaticCopyFinished() {
            Qt.callLater(localPane.restoreSelection)
            Qt.callLater(vaultPane.restoreSelection)
        }
        function onReset() {
            if (!backend.singleFile.lockNotice) backend.singleFile.clearNotice()
            page.waiting = []
            page.newLabel = ""
            page.newFolders = []
            folders.proceed = false
            options.close(); security.close(); watch.close(); intake.close()
            editor.close(); folders.close(); review.close(); protect.close(); switcher.close()
            feedback.text = ""
        }
        function onChanged() {
            if (page.desk.running || page.desk.error) feedback.text = ""
            if (!page.desk.plan.length && review.visible) review.close()
        }
        function onOfferRejected() { feedback.text = qsTr("Choose a visible regular file or a supported local folder. Links and recovery keys are excluded.") }
        function onRequestChanged() {
            if (page.desk.requestPath) intake.open()
            else intake.close()
        }
        function onSaved() { editor.close(); folders.close() }
        function onVaultPicked() {
            if (backend.ready && !backend.exists) page.setupVault()
            else if (backend.ready) page.shell.requestVaultAccess()
        }
        function onCreated() { Qt.callLater(function() { if (backend.ready && backend.exists) page.shell.requestVaultAccess() }) }
    }
    Connections { target: page.desk.local; function onChanged() { if (page.waiting.length) Qt.callLater(page.resume) } }
    Connections { target: page.desk.vault; function onChanged() { if (page.waiting.length) Qt.callLater(page.resume) } }
    Shortcut { sequence: "Ctrl+O"; enabled: page.shell.canNavigate && vaultPane.listed; onActivated: page.desk.openFolder() }
    Shortcut { sequence: "Ctrl+N"; enabled: page.shell.canNavigate && backend.canBrowse; onActivated: page.newItem("txt") }
    Shortcut { sequence: "Ctrl+Shift+N"; enabled: page.shell.canNavigate && backend.canBrowse; onActivated: page.newItem("folder") }


    component Copy: Label {
        color: page.shell.ink
        textFormat: Text.PlainText
        font.pixelSize: 14
        Layout.minimumWidth: 0
        elide: Text.ElideRight
    }
    component Hint: Copy {
        Layout.fillWidth: true
        color: page.shell.quiet
        font.pixelSize: 13
        elide: Text.ElideNone
        wrapMode: Text.Wrap
    }
    component Tool: AbstractButton {
        id: tool
        property string glyph: ""
        property bool primary: false
        property bool current: false
        property string hint: ""
        property color tone: primary ? "white" : current ? page.blue : page.shell.ink
        implicitHeight: 36
        implicitWidth: contentItem.implicitWidth + 22
        leftPadding: 10; rightPadding: 10
        hoverEnabled: true
        opacity: enabled ? 1 : 0.45
        Accessible.name: text || hint
        ActionTip { text: tool.hint; visible: !!text && tool.hovered }
        background: Rectangle {
            radius: 5
            color: tool.primary ? (tool.hovered ? "#184e82" : "#205f99")
                 : tool.current ? page.wash : tool.hovered ? Qt.alpha(page.blue, 0.09) : "transparent"
            border.width: tool.visualFocus ? 2 : 0
            border.color: page.blue
        }
        contentItem: RowLayout {
            spacing: 8
            Glyph { visible: !!tool.glyph; name: tool.glyph; ink: tool.tone; pixels: 17 }
            Copy {
                visible: !!tool.text; Layout.fillWidth: true
                color: tool.tone; text: tool.text; font.weight: tool.primary || tool.current ? Font.DemiBold : Font.Normal
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        Rectangle {
            Layout.fillWidth: true; implicitHeight: 52; color: page.bar
            RowLayout {
                anchors.fill: parent; anchors.margins: 7; spacing: 3
                Tool {
                    visible: !page.compact
                    objectName: "workspaceSidebar"; glyph: "sidebar"; hint: qsTr("Toggle sidebar  Ctrl+B")
                    onClicked: theme.sidebarCollapsed = !theme.sidebarCollapsed
                }
                Image {
                    visible: page.width >= 925
                    source: page.shell.dark ? "image://brand/orbit-nav-dark" : "image://brand/orbit-nav-light"
                    sourceSize: Qt.size(64, 64)
                    Layout.preferredWidth: 29; Layout.preferredHeight: 29
                    Layout.leftMargin: 5; smooth: true; mipmap: true
                }
                Copy { visible: page.width >= 925; text: "Prokyon"; font.pixelSize: 16; font.weight: Font.DemiBold; Layout.rightMargin: 12 }
                Tool { text: qsTr("Vaults"); glyph: "vault"; enabled: page.shell.canNavigate; onClicked: page.shell.showAuxiliary("vaults") }
                Tool {
                    objectName: "securityOverview"; text: qsTr("Security"); glyph: "shield"
                    hint: qsTr("Security overview  Ctrl+Shift+S")
                    enabled: page.shell.canNavigate; onClicked: security.open()
                }
                Tool { text: qsTr("Backups"); glyph: "archive"; enabled: page.shell.canNavigate; onClicked: page.shell.showAuxiliary("protection") }
                Tool { visible: page.width >= 1160; text: qsTr("Activity"); glyph: "pulse"; enabled: page.shell.canNavigate; onClicked: page.shell.showAuxiliary("activity") }
                Item { Layout.fillWidth: true }
                Tool {
                    objectName: "compareFolders"; text: page.compact ? "" : qsTr("Compare folders"); glyph: "refresh"
                    enabled: page.shell.canNavigate && backend.canBrowse && localPane.listed && vaultPane.listed
                    hint: qsTr("Compare the contents of same-name files. Subfolders are excluded.")
                    onClicked: page.desk.compare()
                }
                Rectangle { implicitWidth: 1; implicitHeight: 24; color: page.line }
                Tool {
                    objectName: "workspaceLock"
                    Layout.maximumWidth: page.compact ? 130 : 200
                    text: backend.mounted ? qsTr("Lock %1").arg(page.vaultName) : backend.exists ? qsTr("Unlock") : qsTr("New vault")
                    glyph: backend.mounted ? "lock" : backend.exists ? "unlock" : "plus"
                    enabled: backend.mounted || backend.ready
                    onClicked: backend.mounted ? backend.autoLock() : backend.exists ? page.shell.requestVaultAccess() : page.setupVault()
                }
                Tool {
                    visible: !!backend.terminalAccess.label
                    glyph: "terminal"; tone: page.shell.gold; hint: qsTr("Disconnect terminal")
                    onClicked: backend.terminalAccess.revoke()
                }
                Tool {
                    glyph: "settings"; objectName: "workspaceMenu"; hint: qsTr("More options")
                    enabled: page.shell.canNavigate
                    onClicked: options.popup()
                    Menu {
                        id: options
                        MenuItem { text: qsTr("Prokyon Shield"); onTriggered: shieldPanel.open() }
                        MenuItem { text: qsTr("Encrypted sharing"); onTriggered: sharingPanel.open() }
                        MenuItem { text: qsTr("Auto-protect a folder"); onTriggered: watch.open() }
                        MenuItem { text: qsTr("Emergency lockdown    Ctrl+Shift+L"); onTriggered: backend.emergencyLock() }
                        MenuSeparator {}
                        MenuItem { text: qsTr("Drive and backup tools"); onTriggered: page.shell.showDrive() }
                        MenuItem { text: qsTr("Individual files"); onTriggered: page.shell.showAuxiliary("files") }
                        MenuItem { text: qsTr("Activity"); onTriggered: page.shell.showAuxiliary("activity") }
                        MenuItem { text: qsTr("Compute"); onTriggered: page.shell.showCompute() }
                        MenuItem { text: qsTr("Settings"); onTriggered: page.shell.showAuxiliary("settings") }
                        MenuItem { text: page.shell.dark ? qsTr("Light mode") : qsTr("Dark mode"); onTriggered: theme.darkMode = !page.shell.dark }
                        MenuItem { text: qsTr("Help"); onTriggered: page.shell.openHelp() }
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true; Layout.fillHeight: true; spacing: 0
            Rectangle {
                Layout.fillHeight: true
                Layout.preferredWidth: implicitWidth
                implicitWidth: page.compact || theme.sidebarCollapsed ? 0 : Math.min(225, page.width * 0.18)
                Behavior on implicitWidth { enabled: theme.motion; NumberAnimation { duration: 165; easing.type: Easing.OutCubic } }
                color: page.bar
                clip: true
                ColumnLayout {
                    anchors.fill: parent; anchors.margins: 10; spacing: 3
                    visible: parent.width > 100
                    Copy { text: qsTr("This computer"); font.weight: Font.DemiBold; color: page.shell.quiet; padding: 9 }
                    Repeater {
                        model: [qsTr("Home"),qsTr("Documents"),qsTr("Downloads"),qsTr("Pictures")]
                        Tool {
                            required property int index
                            required property string modelData
                            Layout.fillWidth: true; text: modelData
                            glyph: ["screen","document","folder","photo"][index]
                            enabled: page.shell.canNavigate && !page.desk.local.busy
                            onClicked: page.desk.visit(index)
                        }
                    }
                    Rectangle { Layout.fillWidth: true; Layout.topMargin: 10; implicitHeight: 1; color: page.line }
                    Copy { text: qsTr("Vaults"); font.weight: Font.DemiBold; color: page.shell.quiet; padding: 9 }
                    ListView {
                        id: vaultList
                        Layout.fillWidth: true; Layout.fillHeight: true
                        clip: true
                        model: backend.vaults
                        ScrollBar.vertical: ScrollBar {}
                        delegate: Tool {
                            required property var modelData
                            objectName: "workspaceVaultRow"
                            width: vaultList.width; current: modelData.selected
                            text: page.displayVault(modelData)
                            glyph: modelData.status === "locked" ? "lock" : modelData.status === "open" ? "unlock" : "vault"
                            hint: page.shell.vaultText(modelData.status) + " · " + modelData.label
                                + (modelData.driveStatus ? " · " + page.shell.driveText(modelData.driveStatus) : "")
                            enabled: page.shell.canNavigate && modelData.status !== "offline"
                            onClicked: {
                                if (modelData.selected) {
                                    if (backend.canBrowse) page.desk.vault.showVault()
                                    else if (backend.ready) backend.exists ? page.shell.requestVaultAccess() : page.setupVault()
                                } else if (backend.mounted) page.chooseVault()
                                else backend.select(modelData.id)
                            }
                        }
                    }
                    Tool {
                        text: qsTr("New vault…"); glyph: "plus"; tone: page.blue; Layout.fillWidth: true
                        objectName: "workspaceAddVault"; enabled: page.shell.canNavigate
                        onClicked: backend.mounted ? page.chooseVault() : backend.chooseVaultFolder()
                        hint: qsTr("Choose a separate folder for the new vault")
                    }
                    Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: page.line; Layout.bottomMargin: 6 }
                    Tool { text: qsTr("Shield"); objectName: "workspaceShield"; glyph: "shield"; Layout.fillWidth: true; enabled: page.shell.canNavigate; onClicked: shieldPanel.open() }
                    Tool { text: qsTr("Sharing"); objectName: "workspaceSharing"; glyph: "share"; Layout.fillWidth: true; enabled: page.shell.canNavigate; onClicked: sharingPanel.open() }
                    Tool { text: qsTr("Drives"); glyph: "drive"; Layout.fillWidth: true; enabled: page.shell.canNavigate; onClicked: page.shell.showDrive() }
                    Tool { text: qsTr("Settings"); glyph: "settings"; Layout.fillWidth: true; enabled: page.shell.canNavigate; onClicked: page.shell.showAuxiliary("settings") }
                }
            }
            WorkspacePane {
                id: localPane
                Layout.fillWidth: true; Layout.preferredWidth: 1; Layout.minimumWidth: 315; Layout.fillHeight: true
                shell: page.shell; browser: page.desk.local; inside: false; vaultName: page.vaultName; matches: page.desk.matches
                onShieldFile: index => page.shieldRow(false, index)
                onShareFile: index => sharingPanel.openFor(browser, index)
                onProtectFile: index => page.protectItem(false, index)
                onProtectSelection: page.desk.protectSelection(false, selected)
                onTransfer: page.preview(selected, false)
                onPickLocal: browser.chooseFolder()
            }
            WorkspacePane {
                id: vaultPane
                Layout.fillWidth: true; Layout.preferredWidth: 1; Layout.minimumWidth: 315; Layout.fillHeight: true
                shell: page.shell; browser: page.desk.vault; inside: true; vaultName: page.vaultName; matches: page.desk.matches
                onEditFile: index => privateEditor.openRow(index)
                onNewItem: type => page.newItem(type)
                onShieldFile: index => page.shieldRow(true, index)
                onShareFile: index => sharingPanel.openFor(browser, index)
                onProtectFile: index => page.protectItem(true, index)
                onProtectSelection: page.desk.protectSelection(true, selected)
                onTransfer: page.preview(selected, true)
                onOpenPrivate: privateViewer.begin()
                onUnlockVault: page.shell.requestVaultAccess()
                onCreateVault: page.setupVault()
                onChooseVault: page.chooseVault()
                onManageFolders: if (page.desk.beginDraft()) { folders.creating = false; folders.open() }
            }
        }
        Rectangle {
            color: page.bar; Layout.fillWidth: true; implicitHeight: Math.max(36, status.implicitHeight + 12)
            RowLayout {
                anchors.fill: parent; anchors.leftMargin: 14; anchors.rightMargin: 10
                Hint {
                    id: status
                    property bool hasSingle: !!backend.singleFile.note && !backend.singleFile.busy && !page.desk.running
                    objectName: "workspaceStatus"
                    text: feedback.text || (page.desk.running ? page.desk.notice
                          : backend.messageIsError ? backend.message + (page.desk.error ? "\n" + page.desk.notice : "")
                          : hasSingle ? backend.singleFile.note : page.desk.notice || (backend.busy ? backend.message
                          : backend.canBrowse ? qsTr("Ctrl+N  New file     Ctrl+Shift+N  New folder     Ctrl+L  Lock vault")
                          : qsTr("Choose a folder on the left and a vault on the right.")))
                    maximumLineCount: backend.messageIsError && page.desk.error ? 7 : 3; elide: Text.ElideRight
                    color: page.desk.error || backend.messageIsError || (hasSingle && backend.singleFile.failed) ? page.shell.danger : page.shell.quiet
                }
                Item { id: feedback; property string text: ""; visible: false }
                Tool {
                    objectName: "workspaceLockRetry"
                    visible: backend.lockState === "busy" || backend.lockRetry
                    text: backend.lockRetry ? qsTr("Stop retrying") : qsTr("Retry lock for 10 minutes")
                    onClicked: backend.setLockRetry(!backend.lockRetry)
                }
                Tool { text: qsTr("Stop"); visible: page.desk.running; onClicked: page.desk.cancel() }
                Tool {
                    glyph: "close"; hint: qsTr("Dismiss")
                    visible: !backend.busy && !!(feedback.text || page.desk.notice || status.hasSingle)
                    onClicked: { feedback.text = ""; page.desk.dismiss(); backend.singleFile.clearNotice() }
                }
                Tool {
                    visible: !!page.desk.requestPath && !intake.visible
                    text: qsTr("Review item"); glyph: "document"
                    enabled: page.shell.canNavigate; onClicked: intake.open()
                }
                Tool {
                    objectName: "workspaceAutoProtect"
                    glyph: "folder"; current: page.desk.inbox.active
                    tone: page.desk.inbox.skipped || page.desk.inbox.notice ? page.shell.gold : current ? page.blue : page.shell.ink
                    text: page.desk.inbox.active && !page.desk.inbox.ready ? qsTr("Preparing folder…") : page.desk.inbox.active && page.desk.inbox.suspended ? qsTr("Auto-protect paused")
                         : page.desk.inbox.active ? qsTr("Auto · %1 verified · %2 to check").arg(page.desk.inbox.verified).arg(page.desk.inbox.skipped)
                         : page.desk.inbox.notice ? qsTr("Auto-protect stopped") : qsTr("Auto-protect")
                    enabled: page.shell.canNavigate; onClicked: watch.open()
                }
                Tool { glyph: page.shell.dark ? "sun" : "moon"; hint: qsTr("Change appearance"); onClicked: theme.darkMode = !page.shell.dark }
            }
        }
    }

    component Sheet: Popup {
        id: sheet
        Material.accent: page.blue
        // A nested combo popup blocks window shortcuts while it has focus.
        Shortcut {
            sequence: "Ctrl+L"; context: Qt.ApplicationShortcut
            enabled: sheet.visible; onActivated: backend.autoLock()
        }
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(530, page.width - 40)
        modal: true; focus: true
        padding: page.height < 640 ? 12 : 22
        closePolicy: page.desk.running ? Popup.NoAutoClose : Popup.CloseOnEscape
        background: Rectangle { color: page.shell.canvas; radius: 10; border.color: page.line }
    }
    component SheetContents: ColumnLayout {
        LayoutMirroring.enabled: page.shell.rtl
        LayoutMirroring.childrenInherit: true
    }
    component Heading: Copy { font.pixelSize: 20; font.weight: Font.DemiBold; Layout.fillWidth: true }
    component Problem: Hint {
        property bool includeFile: false
        text: page.desk.error ? page.desk.notice
            : includeFile && backend.singleFile.failed && !backend.singleFile.busy ? backend.singleFile.note : ""
        visible: !!text
        color: page.shell.danger
    }
    Sheet {
        id: intake
        objectName: "protectionRequest"
        property bool unlocking: false
        onClosed: {
            if (unlocking) {
                unlocking = false
                page.shell.requestVaultAccess()
            } else if (page.desk.requestPath) page.desk.dismissRequest()
        }
        contentItem: SheetContents {
            spacing: 11
            Heading { text: qsTr("Protect with Prokyon") }
            Hint { text: page.desk.requestPath; color: page.shell.ink; maximumLineCount: 4; elide: Text.ElideMiddle }
            Hint { text: page.desk.requestFolder ? qsTr("Review a copy into the vault root. The original folder stays readable.") : qsTr("Keep the original and make an encrypted copy.") }
            Tool {
                visible: backend.mounted && (page.desk.requestFolder || !/\.(age|pqk)$/.test(page.desk.requestPath))
                enabled: backend.canBrowse && (page.desk.requestFolder || (vaultPane.listed && backend.singleFile.pqAvailable))
                text: page.desk.requestFolder ? qsTr("Review folder for %1…").arg(page.vaultName) : qsTr("Post-quantum copy into %1…").arg(page.target)
                Layout.fillWidth: true; primary: true; glyph: "vault"
                objectName: "confirmProtectionRequest"
                onClicked: page.desk.requestFolder ? page.desk.acceptRequest(false) : page.desk.protectRequest()
            }
            Tool {
                visible: backend.mounted && !page.desk.requestFolder
                enabled: backend.canBrowse && vaultPane.listed
                objectName: "confirmVaultOnlyRequest"; Layout.fillWidth: true
                text: qsTr("Vault only, without post-quantum file locks")
                onClicked: page.desk.acceptRequest(false)
            }
            Tool {
                visible: !backend.mounted; enabled: backend.ready
                Layout.fillWidth: true; primary: true; glyph: "unlock"
                text: backend.exists ? qsTr("Unlock %1 first…").arg(page.vaultName) : qsTr("Create vault first…")
                objectName: "unlockProtectionRequest"
                onClicked: { intake.unlocking = true; intake.close() }
            }
            Tool {
                visible: !page.desk.requestFolder && backend.singleFile.pqAvailable && !/\.(age|pqk)$/.test(page.desk.requestPath)
                text: qsTr("Post-quantum copy here (.pqk)"); glyph: "lock"; Layout.fillWidth: true
                onClicked: page.desk.acceptRequest(true)
            }
            Tool { text: qsTr("Cancel"); onClicked: intake.close() }
        }
    }
    Sheet {
        id: watch
        objectName: "autoProtectSheet"
        onAboutToShow: watchPlain.checked = false
        readonly property var inbox: page.desk.inbox
        readonly property bool canStart: backend.canBrowse && localPane.listed && vaultPane.listed
        contentItem: SheetContents {
            spacing: 11
            Heading { text: qsTr("Auto-protect new files") }
            Hint {
                text: watch.inbox.active ? watch.inbox.ready ? qsTr("Paused during review. Watching resumes when you close this dialog and ends on lock.") : qsTr("Listing existing files. Wait before adding new ones.")
                    : watch.canStart ? qsTr("Use the two folders currently open in your workspace until you lock this vault.")
                    : qsTr("Choose a dedicated local folder on the left and open a vault folder on the right.")
            }
            Hint {
                visible: watch.inbox.active || watch.canStart
                color: page.shell.ink
                text: qsTr("From   %1").arg(watch.inbox.active ? watch.inbox.source : page.desk.local.breadcrumb)
                maximumLineCount: 3; elide: Text.ElideMiddle
            }
            Hint {
                visible: watch.inbox.active || watch.canStart
                color: page.shell.ink
                text: qsTr("Into     %1").arg(watch.inbox.active ? page.vaultName + "  /  " + watch.inbox.destination : page.target)
                maximumLineCount: 3; elide: Text.ElideMiddle
            }
            Hint { text: qsTr("New, nonempty files are copied after at least 6 quiet seconds. Check stalled downloads and later edits yourself. Existing names, hidden items, subfolders and recovery keys are excluded. Up to 500 visible items.") }
            Hint { text: qsTr("Original files remain readable outside the vault. Existing copies are never overwritten."); color: page.shell.gold }
            CheckBox {
                id: watchPlain; objectName: "watchVaultOnly"
                visible: !watch.inbox.active
                text: qsTr("Vault only, without post-quantum file locks")
            }
            Hint {
                visible: !watch.inbox.active && !watchPlain.checked
                text: backend.singleFile.pqAvailable
                    ? qsTr("Post-quantum skips .age and .pqk files. Choose a separate key folder and two passphrases for this session.")
                    : qsTr("Post-quantum tools are unavailable. No file was locked.")
            }
            Hint { visible: watch.inbox.active; text: qsTr("%1 verified · %2 to check.").arg(watch.inbox.verified).arg(watch.inbox.skipped) }
            ListView {
                visible: watch.inbox.skipped > 0
                Layout.fillWidth: true; Layout.preferredHeight: Math.min(contentHeight, page.height < 640 ? 45 : 100)
                clip: true; model: watch.inbox.issues
                ScrollBar.vertical: ScrollBar {}
                delegate: Label {
                    required property string modelData
                    width: ListView.view.width - 14; wrapMode: Text.WrapAnywhere
                    color: page.shell.gold; textFormat: Text.PlainText; text: modelData
                }
            }
            Hint { visible: !!text; text: watch.inbox.notice; color: page.shell.danger }
            Problem {}
            RowLayout {
                Tool { text: qsTr("Close"); onClicked: watch.close() }
                Item { Layout.fillWidth: true }
                Tool {
                    objectName: "startAutoProtect"
                    primary: true; enabled: watch.inbox.active || (watch.canStart && (watchPlain.checked || backend.singleFile.pqAvailable))
                    text: watch.inbox.active ? qsTr("Stop watching") : qsTr("Start watching")
                    onClicked: {
                        if (watch.inbox.active) page.desk.stopInbox()
                        else if (!(watchPlain.checked ? page.desk.startInbox() : page.desk.startProtectedInbox())) return
                        watch.close()
                    }
                }
            }
        }
    }
    component Field: TextField {
        Layout.fillWidth: true; maximumLength: 255; selectByMouse: true
        Accessible.name: placeholderText; inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
    }
    Sheet {
        id: switcher
        objectName: "chooseVault"
        contentItem: SheetContents {
            spacing: 10
            Heading { text: qsTr("Vaults") }
            Hint {
                text: backend.mounted ? qsTr("Lock the open vault before switching or creating another. Close any open documents first.")
                    : qsTr("Choose a vault or pick a separate folder for a new one. Files already there stay outside the vault.")
            }
            ListView {
                id: choices
                Layout.fillWidth: true; Layout.preferredHeight: Math.min(210, contentHeight)
                model: backend.vaults; clip: true
                ScrollBar.vertical: ScrollBar {}
                delegate: Tool {
                    required property var modelData
                    objectName: "workspaceVaultChoice"
                    width: choices.width; current: modelData.selected; glyph: "vault"
                    text: page.displayVault(modelData) + "  ·  " + page.shell.vaultText(modelData.status)
                    enabled: !backend.mounted && modelData.status !== "offline"
                    onClicked: { switcher.close(); backend.select(modelData.id) }
                }
            }
            RowLayout {
                Tool { text: qsTr("Close"); onClicked: switcher.close() }
                Item { Layout.fillWidth: true }
                Tool {
                    primary: true; text: backend.mounted ? qsTr("Lock vault") : qsTr("New or existing folder…")
                    onClicked: { switcher.close(); backend.mounted ? backend.autoLock() : backend.chooseVaultFolder() }
                }
            }
        }
    }
    Connections {
        target: backend.singleFile
        function onPrivateTextReady(title, text) {
            if (!page.visible || !page.shell.visible || backend.lockdown) return
            privateNote.title = title
            readOnlyText.text = text
            privateNote.open()
        }
        function onPrivateShieldReady() {
            if (page.visible && page.shell.visible && !backend.lockdown) shieldPanel.open()
            else if (typeof shield !== "undefined") shield.stop()
        }
    }
    Connections {
        target: backend
        function onAccessEnding() { privateNote.close(); archive.close() }
        function onClearFields() { privateNote.close(); archive.close() }
    }
    Sheet {
        id: privateNote
        objectName: "privateNote"
        property string title
        width: Math.min(740, page.width - 36)
        height: Math.min(590, page.height - 36)
        exit: Transition {}
        onAboutToHide: { readOnlyText.text = ""; title = "" }
        Connections {
            target: page.shell
            function onVisibleChanged() { if (!page.shell.visible) privateNote.close() }
        }
        Timer { interval: 300000; running: privateNote.visible; onTriggered: privateNote.close() }
        contentItem: SheetContents {
            Heading { text: privateNote.title; maximumLineCount: 1; elide: Text.ElideMiddle }
            Hint { text: qsTr("Private preview · Closes after five minutes") }
            ScrollView {
                id: privateScroll
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                Text {
                    id: readOnlyText
                    objectName: "privateText"
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: page.shell.ink
                    width: privateScroll.availableWidth - 16
                    font.family: page.shell.mono
                    font.pixelSize: 14
                }
            }
            RowLayout {
                Tool {
                    visible: backend.canBrowse && backend.singleFile.pqAvailable
                    text: qsTr("Edit as new locked note…")
                    onClicked: {
                        if (!page.desk.beginDraft()) return
                        editor.type = privateNote.title.endsWith(".md") ? "md" : "txt"
                        body.text = readOnlyText.text
                        privateNote.close()
                        editor.open()
                        editor.protectedRevision = true
                    }
                }
                Item { Layout.fillWidth: true }
                Tool { text: qsTr("Close"); onClicked: privateNote.close() }
            }
        }
    }
    Sheet {
        id: archive
        objectName: "archiveActions"
        property bool inside: false
        property int index: -1
        property string fileName
        property string stamp
        function choose(action: string) {
            const row = (inside ? page.desk.vault : page.desk.local).rows[index]
            const valid = row && row.name === fileName && row.stamp === stamp
            close()
            if (!valid || backend.lockdown) return
            if (action === "export") page.desk.protect(inside, index, 0)
            else backend.singleFile.openPrivate(inside, index, action === "check", action === "shield")
        }
        onClosed: { fileName = ""; stamp = "" }
        contentItem: SheetContents {
            Heading { text: archive.fileName }
            Tool {
                objectName: "privateRead"
                text: qsTr("Read privately in Prokyon"); glyph: "eye"
                primary: true; Layout.fillWidth: true
                onClicked: archive.choose("read")
            }
            Hint { text: qsTr("UTF-8 text up to 1 MiB. The preview closes after five minutes.") }
            Tool {
                objectName: "archiveShield"
                visible: typeof shield !== "undefined" && shield.available
                text: qsTr("Open once in Shield…"); glyph: "shield"; Layout.fillWidth: true
                onClicked: archive.choose("shield")
            }
            Tool {
                objectName: "checkRecovery"
                visible: archive.fileName.endsWith(".pqk")
                text: qsTr("Check recovery"); glyph: "key"; Layout.fillWidth: true
                onClicked: archive.choose("check")
            }
            Hint { text: qsTr("Shield and recovery checks support up to 64 MiB without exporting a readable file.") }
            Tool {
                objectName: "archiveExport"
                text: qsTr("Export readable copy…"); glyph: "unlock"; Layout.fillWidth: true
                onClicked: archive.choose("export")
            }
            Hint { text: qsTr("An exported copy stays readable after locking.") }
            Tool { text: qsTr("Cancel"); onClicked: archive.close() }
        }
    }
    Sheet {
        id: protect
        objectName: "singleProtection"
        property bool inside: false
        property int index: -1
        property string fileName
        function start(level: int) {
            close()
            page.desk.protect(inside, index, level)
        }
        onClosed: fileName = ""
        contentItem: SheetContents {
            Heading { text: qsTr("Protect file") }
            Copy { text: protect.fileName; Layout.fillWidth: true }
            Hint { text: protect.inside ? page.target : qsTr("Copies in the current folder stay outside the vault.") }
            Tool {
                objectName: "protectPostQuantum"
                enabled: backend.singleFile.pqAvailable; primary: true
                Layout.fillWidth: true; glyph: "key"; text: qsTr("Post-quantum copy here (.pqk)")
                onClicked: protect.start(4)
            }
            Hint {
                text: backend.singleFile.pqAvailable
                    ? qsTr("ML-KEM-1024 + ML-DSA-87. Keep both keys separate. The original stays readable.")
                    : qsTr("Post-quantum tools are unavailable. No file was locked.")
            }
            Tool { visible: !protect.inside; Layout.fillWidth: true; glyph: "lock"; text: qsTr("Classic · Passphrase copy here (.age)"); onClicked: protect.start(1) }
            Tool {
                objectName: "resilientPreset"
                visible: !protect.inside && backend.singleFile.pqAvailable && backend.protection.ninefold && backend.canBrowse
                enabled: !backend.protection.backupPending
                Layout.fillWidth: true; glyph: "archive"
                text: qsTr("Resilient · Post-quantum + Ninefold")
                onClicked: protect.start(5)
            }
            Hint {
                visible: !protect.inside && backend.singleFile.pqAvailable
                text: backend.canBrowse && backend.protection.ninefold
                    ? qsTr("Resilient also stores the .pqk in this vault, locks it and backs up the whole vault. Budget extra space for five-of-nine recovery.")
                    : qsTr("For Resilient, set up Ninefold in Backups and unlock the vault.")
            }
            Tool { enabled: backend.canBrowse; Layout.fillWidth: true; glyph: "vault"; text: qsTr("Double lock in %1").arg(page.target); onClicked: protect.start(2) }
            Tool { visible: !protect.inside; enabled: backend.canBrowse; Layout.fillWidth: true; glyph: "archive"; text: qsTr("Double lock in vault and back up with Ninefold"); onClicked: protect.start(3) }
            Tool { text: qsTr("Cancel"); onClicked: protect.close() }
        }
    }

    Sheet {
        id: folders
        objectName: "starterFolders"
        property bool creating: false
        property bool proceed: false
        property var chosen: []
        readonly property var names: [qsTr("Documents"),qsTr("Photos"),qsTr("Videos"),qsTr("Music"),qsTr("Scans"),qsTr("Projects")]
        onAboutToShow: {
            page.desk.dismiss()
            proceed = false
            chosen = creating ? names.slice(0, 3) : []
            label.text = ""; custom.text = ""
        }
        onClosed: {
            chosen = []; label.text = ""; custom.text = ""
            if (proceed) page.shell.requestVaultAccess()
            proceed = false
        }
        contentItem: SheetContents {
            spacing: 6
            Heading { text: folders.creating ? qsTr("New vault") : qsTr("Add folders") }
            Hint { text: folders.creating ? backend.location : page.target; maximumLineCount: 2; elide: Text.ElideMiddle }
            Field { id: label; objectName: "vaultLabel"; visible: folders.creating; placeholderText: qsTr("Local vault name (optional)"); maximumLength: 40 }
            Hint {
                text: folders.creating ? qsTr("Choose optional starter folders. Unlock after creation to add them in this session. Your vault name is saved on this computer.")
                    : qsTr("Select folders to add here. Existing names are skipped.")
            }
            GridLayout {
                columns: 3; Layout.fillWidth: true
                Repeater {
                    model: folders.names
                    CheckBox {
                        required property string modelData
                        Layout.fillWidth: true
                        text: modelData; checked: folders.chosen.includes(modelData)
                        onToggled: folders.chosen = checked ? folders.chosen.concat([modelData]) : folders.chosen.filter(v => v !== modelData)
                    }
                }
            }
            Field { id: custom; objectName: "customFolder"; placeholderText: qsTr("Another folder name (optional)") }
            Problem {}
            RowLayout {
                Tool { text: qsTr("Cancel"); enabled: !page.desk.running; onClicked: folders.close() }
                Item { Layout.fillWidth: true }
                Tool {
                    primary: true; text: folders.creating ? qsTr("Set passphrase…") : qsTr("Create folders")
                    objectName: "confirmFolders"
                    enabled: !page.desk.running && (folders.creating || folders.chosen.length || custom.text.trim().length)
                    onClicked: {
                        const names = folders.chosen.concat(custom.text.trim() ? [custom.text.trim()] : [])
                        if (folders.creating) {
                            page.newLabel = label.text
                            page.newFolders = names
                            if (!page.desk.validSetup(page.newLabel, names)) return
                            folders.proceed = true
                            folders.close()
                        } else page.desk.addFolders(names)
                    }
                }
            }
        }
    }

    Sheet {
        id: editor
        objectName: "vaultEditor"
        property string type: "txt"
        property bool protectedRevision: false
        readonly property bool folder: type === "folder"
        readonly property bool writing: type === "txt" || type === "md"
        readonly property bool hasDraft: writing && body.length > 0
        closePolicy: page.desk.running || hasDraft ? Popup.NoAutoClose : Popup.CloseOnEscape
        readonly property string suffix: folder || filename.text.endsWith("." + type) ? "" : "." + type
        function save() {
            if (!filename.text.length || backend.busy) return
            if (folder || (!protectedRevision && plainDocument.checked))
                page.desk.save(filename.text + suffix, type, writing ? body.text : "")
            else if (backend.singleFile.pqAvailable)
                page.desk.saveProtected(filename.text + suffix, type, writing ? body.text : "")
        }
        onAboutToShow: { plainDocument.checked = false; backend.singleFile.clearNotice() }
        onOpened: filename.forceActiveFocus()
        onAboutToHide: {
            protectedRevision = false
            filename.text = " "; filename.text = ""
            body.text = " "; body.text = ""
        }
        Shortcut { sequence: "Ctrl+S"; enabled: editor.visible; onActivated: editor.save() }
        contentItem: SheetContents {
            spacing: 10
            Heading { text: editor.folder ? qsTr("New folder") : qsTr("New file") }
            Hint { text: page.target; maximumLineCount: 2; elide: Text.ElideMiddle }
            RowLayout {
                Field {
                    id: filename; objectName: "vaultFilename"
                    enabled: !page.desk.running
                    placeholderText: editor.folder ? qsTr("Folder name") : qsTr("File name")
                    onAccepted: editor.writing ? body.forceActiveFocus() : editor.save()
                }
                Copy { visible: !editor.folder; text: "." + editor.type; color: page.shell.quiet }
            }
            ScrollView {
                Layout.fillWidth: true; Layout.preferredHeight: Math.min(260, Math.max(80, page.height - 405))
                visible: editor.writing; clip: true
                TextArea {
                    id: body; objectName: "vaultBody"; enabled: !page.desk.running
                    textFormat: TextEdit.PlainText; wrapMode: TextEdit.Wrap
                    Accessible.name: qsTr("Write here, or leave blank…")
                    topPadding: 14; bottomPadding: 14; leftPadding: 14; rightPadding: 14
                    topInset: 0; bottomInset: 0
                    verticalAlignment: TextEdit.AlignTop
                    Label {
                        x: body.leftPadding; y: body.topPadding
                        visible: !body.length && !body.activeFocus
                        color: page.shell.quiet; font: body.font
                        text: body.Accessible.name
                    }
                    inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
                    font.family: page.shell.mono; font.pixelSize: 14
                    background: Rectangle { radius: 5; color: page.bar; border.color: body.activeFocus ? page.blue : page.line }
                }
            }
            CheckBox {
                id: plainDocument; objectName: "documentVaultOnly"
                visible: !editor.folder && !editor.protectedRevision
                text: qsTr("Vault only, without post-quantum file locks")
            }
            Hint {
                visible: !editor.folder
                text: !plainDocument.checked && !backend.singleFile.pqAvailable
                    ? qsTr("Post-quantum tools are unavailable. No file was locked.")
                    : editor.writing ? qsTr("Up to 1 MiB. Save often. Locking discards unsaved text, including after 15 minutes without vault access. Typing alone doesn’t reset the timer.")
                    : plainDocument.checked ? qsTr("Creates a blank OpenDocument file. Open the vault folder to edit it in your office app.")
                    : qsTr("The blank document is encrypted. Restore a copy before editing it in your office app.")
            }
            Problem { objectName: "editorProblem"; includeFile: !editor.folder && !plainDocument.checked }
            RowLayout {
                Tool { text: editor.hasDraft ? qsTr("Discard draft") : qsTr("Cancel"); enabled: !page.desk.running; onClicked: editor.close() }
                Item { Layout.fillWidth: true }
                Copy { text: "Ctrl+S"; color: page.shell.quiet }
                Tool {
                    primary: true; objectName: "saveInVault"; text: editor.folder ? qsTr("Create folder") : plainDocument.checked ? qsTr("Save in vault") : qsTr("Save .pqk in vault")
                    enabled: filename.text.length && !backend.busy && (editor.folder || plainDocument.checked || backend.singleFile.pqAvailable)
                    onClicked: editor.save()
                }
            }
        }
    }

    component ProtectionChoice: ComboBox {
        id: choice
        Layout.preferredWidth: 155
        model: review.choices
        Connections {
            target: review
            function onAboutToHide() { if (choice.popup.visible) choice.popup.close() }
        }
    }
    Sheet {
        id: review
        objectName: "reviewTransfer"
        width: Math.min(600, page.width - 40)
        property var levels: []
        readonly property bool exporting: page.desk.exporting
        readonly property bool extra: !exporting && levels.includes(2)
        readonly property bool postQuantum: !exporting && levels.includes(3)
        readonly property bool hasArchive: postQuantum && page.desk.plan.some(r => /\.(age|pqk)$/.test(r.name))
        readonly property var choices: [qsTr("Vault only"), qsTr("Double lock"), qsTr("Post-quantum")]
        onAboutToShow: { lockAfter.checked = false; approved.checked = false; backend.singleFile.clearNotice() }
        onAboutToHide: {
            levels = []
            if (page.desk.plan.length) page.desk.discardPlan()
        }
        contentItem: SheetContents {
            spacing: page.height < 640 ? 2 : 6
            Heading { text: review.exporting ? qsTr("Export readable copies") : qsTr("Send to %1").arg(page.vaultName) }
            Hint {
                text: qsTr("From  %1").arg(review.exporting ? page.target : page.desk.local.breadcrumb)
                maximumLineCount: 2; elide: Text.ElideMiddle
            }
            Hint {
                text: qsTr("To       %1").arg(review.exporting ? page.desk.local.breadcrumb : page.target)
                maximumLineCount: 2; elide: Text.ElideMiddle; color: page.blue
            }
            RowLayout {
                visible: !review.exporting
                Copy { text: qsTr("Protection for this transfer"); Layout.fillWidth: true }
                ProtectionChoice {
                    objectName: "defaultProtection"; currentIndex: review.levels.length ? review.levels[0] - 1 : 2
                    onActivated: index => { review.levels = page.desk.plan.map(() => index + 1) }
                }
            }
            ListView {
                id: summary
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(contentHeight, Math.max(60, page.height - (review.extra ? 525 : 380)), 220)
                model: page.desk.plan; clip: true
                ScrollBar.vertical: ScrollBar {}
                delegate: Rectangle {
                    required property int index
                    required property var modelData
                    height: 60; width: summary.width
                    color: index % 2 ? page.shell.canvas : page.bar
                    RowLayout {
                        anchors.fill: parent; anchors.leftMargin: 8; anchors.rightMargin: 10
                        Glyph { name: "document"; ink: page.blue; pixels: 17 }
                        Copy {
                            Layout.fillWidth: true; elide: Text.ElideMiddle
                            text: modelData.name + (review.postQuantum ? ".pqk" : review.levels[index] === 2 ? ".age" : "")
                        }
                        Copy { text: localPane.bytes(modelData.size); color: page.shell.quiet; font.pixelSize: 12 }
                        ProtectionChoice {
                            visible: !review.exporting && !review.postQuantum
                            model: review.choices.slice(0, 2)
                            currentIndex: review.levels[index] === 2 ? 1 : 0
                            onActivated: value => {
                                let next = review.levels.slice()
                                next[index] = value + 1
                                review.levels = next
                            }
                        }
                    }
                }
            }
            Hint {
                text: review.exporting && page.desk.plan.some(r => r.name.endsWith(".pqk"))
                    ? qsTr("Export copies outside the vault. A .pqk is copied as-is. Verify it with its key before relying on it. Other files remain readable.")
                    : review.exporting ? qsTr("These copies stay readable outside the vault after you lock it. Originals stay in the vault.")
                    : review.hasArchive ? qsTr("For existing .age or .pqk archives, choose Vault only or remove them from the selection.")
                    : review.postQuantum ? backend.singleFile.pqAvailable
                        ? qsTr("Each file uses ML-KEM-1024, ML-DSA-87 and SLH-DSA. Choose a separate key folder. Originals stay readable.")
                        : qsTr("Post-quantum tools are unavailable. No file was locked.")
                    : review.extra ? qsTr("Double lock adds one separate file passphrase to the selected .age copies. Use 15+ characters. Originals stay on this computer.")
                    : qsTr("The vault encrypts these copies. The originals stay on this computer. Existing files are never replaced.")
                color: review.exporting ? page.shell.danger : page.shell.quiet
            }
            PassphraseChoice {
                id: batchChoice
                objectName: "batchPassphrase"
                shell: page.shell
                field: batchPass.item
                confirmation: batchRepeat.item
                creating: batchPass.active
            }
            Loader {
                property var field: item
                id: batchPass; active: review.extra && review.visible; visible: active; Layout.fillWidth: true
                sourceComponent: page.secretInput
                onLoaded: { field.caption = qsTr("Separate file passphrase"); item.objectName = "batchPass" }
            }
            Loader {
                property var field: item
                id: batchRepeat; active: batchPass.active; visible: active; Layout.fillWidth: true
                sourceComponent: page.secretInput
                onLoaded: { field.caption = qsTr("Repeat file passphrase"); item.objectName = "batchRepeat" }
            }
            CheckBox { id: approved; objectName: "approveReadableExport"; visible: review.exporting; text: qsTr("I want readable copies outside the vault") }
            CheckBox { id: lockAfter; visible: !review.exporting; text: qsTr("Lock this vault after all copies verify") }
            Problem { objectName: "reviewProblem"; includeFile: review.postQuantum }
            RowLayout {
                Tool { text: qsTr("Cancel"); onClicked: review.close() }
                Item { Layout.fillWidth: true }
                Tool {
                    objectName: "confirmTransfer"; primary: true
                    text: review.exporting ? qsTr("Export copies (%1)").arg(review.levels.length) : qsTr("Send and verify (%1)").arg(review.levels.length)
                    enabled: review.levels.length && (!review.exporting || approved.checked) && !backend.busy
                        && (!review.extra || batchChoice.ready)
                        && !review.hasArchive && (!review.postQuantum || backend.singleFile.pqAvailable)
                    onClicked: review.postQuantum ? page.desk.sendProtected(lockAfter.checked)
                        : page.desk.transfer(review.levels, lockAfter.checked, batchPass.field?.text ?? "", batchRepeat.field?.text ?? "")
                }
            }
        }
    }
}
