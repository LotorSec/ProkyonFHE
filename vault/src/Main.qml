import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Templates as T
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1060
    height: 806
    minimumWidth: 680
    minimumHeight: 540
    visible: true
    title: inDesk ? "Prokyon Vault — " + qsTr("Workspace") : "Prokyon"
    color: win.canvas
    readonly property string mono: Qt.fontFamilies().includes("JetBrainsMono Nerd Font") ? "JetBrainsMono Nerd Font" : "monospace"
    readonly property bool dark: theme.darkMode
    readonly property color ink: dark ? "#f4f4f4" : "#18231d"
    readonly property color canvas: dark ? "#111111" : "#ffffff"
    readonly property color outline: dark ? "#363636" : "#dfe6e2"
    readonly property color accent: dark ? "#f2f2f2" : "#006d40"
    readonly property color success: dark ? "#70d89b" : "#006d40"
    readonly property color buttonInk: dark ? "#151515" : "#ffffff"
    readonly property color danger: dark ? "#ff9488" : "#ab231d"
    font.family: Qt.fontFamilies().includes("Adwaita Sans") ? "Adwaita Sans" : "sans-serif"
    font.pixelSize: 14
    Material.theme: win.dark ? Material.Dark : Material.Light
    Material.accent: win.accent
    Material.background: win.canvas
    Material.foreground: win.ink

    readonly property var job: backend.compute
    readonly property var protectedSession: typeof unifiedController !== "undefined" ? unifiedController : null
    readonly property bool unifiedEnabled: !!protectedSession && protectedSession.configured
    property bool computing: false
    property int workspaceLevel: 3
    property string auxiliary: ""
    property bool returnToDesk: false
    readonly property bool inDesk: auxiliary === "workspace"
    readonly property bool onDrive: !computing && !auxiliary
    readonly property bool rtl: Application.layoutDirection === Qt.RightToLeft
    readonly property color quiet: dark ? "#ababab" : "#5c6a63"
    readonly property color surface: dark ? "#1e1e1e" : "#f7f9f8"
    readonly property color accentFill: dark ? "#303030" : "#def2e7"
    readonly property color gold: dark ? "#f4c55b" : "#865606"
    readonly property int inset: Math.round(Math.max(18, Math.min(38, (workspace.width - 470) / 6 + 18)))
    readonly property int step: backend.completed ? 4 : backend.mounted ? (backend.copied ? 3 : 2) : backend.exists ? 1 : 0
    readonly property bool choosing: !backend.lockdown && !backend.busy && !backend.mounted && backend.known && !win.job.busy
    readonly property bool dialogOpen: (deskPage.item?.modalOpen ?? false) || sharing.visible || fileDialog.visible || folderDialog.visible || forgetDialog.visible || driveDialog.visible || pairing.visible || commands.visible || labelDialog.visible || password.visible || help.visible || copyDialog.visible || sendDialog.visible || answerDialog.visible || protectionPage.guideOpen
    readonly property bool modalOpen: backend.lockdown || dialogOpen
    Binding { target: backend.desk.inbox; property: "suspended"; value: win.modalOpen || !!backend.desk.requestPath }
    readonly property bool activityExpanded: log.visible && !log.collapsed
    AnswerDialog { id: answerDialog; shell: win }
    readonly property alias sharingPanel: sharing
    SharingPanel {
        id: sharing
        shell: win
        session: typeof sharingController !== "undefined" ? sharingController : null
    }
    Shortcut { sequence: "Ctrl+L"; enabled: answerDialog.visible || protectionPage.guideOpen; onActivated: backend.autoLock() }
    readonly property bool hiddenMount: backend.mounted && !backend.canBrowse && !backend.busy
    readonly property bool canNavigate: !win.modalOpen && !backend.busy && !win.job.busy
    readonly property var vault: backend.currentVault
    readonly property string driveStatus: backend.external ? vault.driveStatus || "checking" : ""
    readonly property var selectedDrive: backend.external && backend.selectedId
        ? backend.drives.find(d => d.id === backend.selectedId) : null
    property real lockAngle: 0
    property bool observedOpen: false
    NumberAnimation {
        id: lockTurn
        objectName: "lockTurn"
        target: win
        property: "lockAngle"
        from: 0
        to: 360
        duration: 740
        easing.type: Easing.InOutCubic
        onStopped: win.lockAngle = 0
    }
    readonly property color statusColor: vaultTone(backend.statusKey)
    function vaultTone(key: string): color {
        switch (key) {
        case "locked": return success
        case "busy": case "open": case "unavailable": return danger
        case "locking": case "working": case "readonly": return gold
        default: return quiet
        }
    }
    function vaultText(key: string): string {
        switch (key) {
        case "locking": return qsTr("Locking…")
        case "busy": return qsTr("Still open · Busy")
        case "locked": return qsTr("Locked")
        case "open": return qsTr("Unlocked")
        case "offline": return qsTr("Offline")
        case "working": return qsTr("Working")
        case "readonly": return qsTr("Read-only")
        case "empty": return qsTr("No vault")
        case "unavailable": return qsTr("Unavailable")
        default: return qsTr("Unknown")
        }
    }
    // Identification is independent of the vault's open/closed state.
    function driveText(key: string): string {
        switch (key) {
        case "paired": return qsTr("Prokyon drive")
        case "unpaired": return qsTr("Not paired")
        case "unfamiliar": return qsTr("Not paired here")
        case "permissions": return qsTr("Check drive permissions")
        case "inaccessible": return qsTr("Pairing unavailable")
        case "full": return qsTr("Pairing list full")
        case "invalid": return qsTr("Unreadable ID")
        case "unsupported": return qsTr("No pairing support")
        case "unavailable": return qsTr("Pairing unavailable")
        case "offline": return qsTr("Disconnected")
        case "": return ""
        default: return qsTr("Checking drive…")
        }
    }
    function driveTone(key: string): color {
        if (["invalid", "unavailable", "inaccessible", "permissions", "full"].includes(key)) return gold
        return key === "paired" ? ink : quiet
    }
    function driveHint(): string {
        if (backend.mounted && (driveStatus === "unpaired" || driveStatus === "unfamiliar"))
            return qsTr("Lock the vault before pairing this drive.")
        switch (driveStatus) {
        case "permissions": return qsTr("Pairing needs a drive owned by your account without group or public write access.")
        case "inaccessible": return qsTr("Check drive access and refresh. Vault storage and recovery folders can’t be paired.")
        case "full": return qsTr("This PC remembers 256 drives. Forget a paired drive to make room.")
        case "invalid": return qsTr("Prokyon could not read the drive ID. Check the drive and refresh.")
        case "unsupported": return qsTr("Prokyon couldn’t get a stable ID for this file system.")
        case "unavailable": return qsTr("Prokyon can’t read the pairing records on this PC.")
        case "offline": return qsTr("Reconnect the drive and select it in Locations.")
        case "paired": return qsTr("Recognized on this PC. The vault protects only files saved inside it.")
        case "unfamiliar": return qsTr("This drive has a Prokyon ID. Pair it only if you recognize it.")
        case "unpaired":
            if (selectedDrive && !selectedDrive.writable) return qsTr("Pairing needs a writable drive.")
            return qsTr("Pair to recognize this drive next time. Pairing doesn’t encrypt files.")
        default: return ""
        }
    }
    function showDrive() {
        returnToDesk = false
        auxiliary = ""
        computing = false
    }
    function chooseVaultFolder() {
        if (!choosing || modalOpen) return
        showDrive()
        backend.chooseVaultFolder()
    }
    function forgetVault(record: var) {
        forgetDialog.folderPath = record.folder
        forgetDialog.folderId = record.id
        forgetDialog.failed = false
        forgetDialog.open()
    }
    function requestVaultAccess() {
        if (!backend.ready || win.modalOpen) return
        password.creating = !backend.exists
        password.open()
    }
    function showCompute() {
        if (!canNavigate) return
        if (!job.allowed) job.setAllowed(true)
        returnToDesk = false
        auxiliary = ""
        computing = true
    }
    // CLI navigation is idempotent. Repeated requests for a page leave it open.
    function terminalView(section: string) {
        if (section === "drive") showDrive()
        else if (section === "compute") showCompute()
        else if (auxiliary !== section) showAuxiliary(section)
    }
    function localTarget(gpu: bool) {
        panel.resetTarget()
        panel.gpu = gpu
    }
    function terminalActivity(expanded: bool) {
        if (auxiliary === "activity") auxiliary = ""
        log.setExpanded(expanded)
    }
    function showAuxiliary(section: string) {
        if (!canNavigate) return
        if (section === "" && returnToDesk) section = "workspace"
        if (section === "workspace") {
            computing = false
            returnToDesk = false
        } else if (inDesk) returnToDesk = true
        const restoreFocus = auxiliary === "settings" && (section === "" || section === "settings")
        auxiliary = section
        if (restoreFocus) navigation.focusSettings()
    }
    signal terminalDecision(bool approved)
    function askTerminal(terminal: string, number: string) {
        pairing.terminal = terminal
        pairing.number = number
        pairing.open()
    }
    function dismissTerminal() { pairing.close() }
    function openHelp() {
        if (!fileDialog.visible && !folderDialog.visible && !forgetDialog.visible && !driveDialog.visible && !pairing.visible && !commands.visible && !labelDialog.visible && !password.visible && !copyDialog.visible && !sendDialog.visible)
            help.visible ? help.close() : help.open()
    }
    function resetScroll() { (page.contentItem as Flickable).contentY = 0 }
    onComputingChanged: resetScroll()
    onAuxiliaryChanged: {
        resetScroll()
        if (auxiliary !== "unified" && unifiedEnabled) protectedSession.close()
        if (auxiliary !== "files") { backend.files.clear(); backend.singleFile.clearNotice() }
    }
    Connections {
        target: win.job
        function onCleared() { win.computing = false; panel.resetTarget() }
        function onChanged() { if (win.job.result.verified) win.resetScroll() }
    }
    onClosing: function(event) { event.accepted = backend.requestClose() }
    onActiveChanged: if (active) backend.refresh(false)
    Connections {
        target: backend
        function onChanged() {
            if (backend.mounted) {
                win.observedOpen = true
                lockTurn.stop()
            } else if (!backend.busy) {
                // A request alone never implies success. Wait for the actual
                // open-to-closed mount transition, including an idle unmount.
                if (win.observedOpen && theme.motion && backend.currentVault.status === "locked")
                    lockTurn.restart()
                win.observedOpen = false
            }
        }
        function onReviewFolderRequested() { folderDialog.open() }
        function onFolderSourceChanged() { if (!backend.folderSource) folderDialog.close() }
        function onClearFields() {
            answerDialog.close()
            protectionPage.closeGuide()
            folderDialog.close()
            forgetDialog.close()
            driveDialog.close()
            if (!win.inDesk) win.showDrive()
            pairing.accepted = false; pairing.close(); commands.close(); labelDialog.close(); sendDialog.close(); help.close(); password.close(); copyDialog.close()
            if (backend.lockdown) fileDialog.close()
            else workspace.forceActiveFocus()
            first.clear(); second.clear()
        }
        function onCloseReady() { win.close() }
    }
    Shortcut {
        sequence: "Ctrl+Shift+L"
        context: Qt.ApplicationShortcut
        autoRepeat: false
        onActivated: backend.emergencyLock()
    }
    Shortcut { sequence: "F1"; enabled: !win.modalOpen; onActivated: win.openHelp() }
    Shortcut { sequence: "Ctrl+?"; enabled: !win.modalOpen || help.visible; onActivated: win.openHelp() }
    Shortcut { sequence: "Ctrl+Q"; enabled: !win.modalOpen; onActivated: win.close() }
    Shortcut { sequence: "Ctrl+W"; enabled: !win.modalOpen; onActivated: win.close() }
    Shortcut {
        sequence: "Ctrl+L"; context: win.inDesk ? Qt.ApplicationShortcut : Qt.WindowShortcut
        enabled: !win.modalOpen; onActivated: backend.autoLock()
    }
    Shortcut { sequence: "Ctrl+E"; enabled: win.onDrive && backend.canBrowse && !win.modalOpen; onActivated: backend.chooseProtectedFile() }
    Shortcut { sequence: "Ctrl+O"; enabled: win.onDrive && backend.canBrowse && !win.modalOpen; onActivated: backend.browse() }
    Shortcut {
        sequence: "Ctrl+R"
        enabled: !win.modalOpen && !backend.busy
        onActivated: {
            if (win.inDesk) { backend.refresh(); backend.desk.refresh() }
            else if (win.auxiliary === "files" && backend.files.hasFolder) backend.files.refresh()
            else {
                backend.refresh()
                if (win.auxiliary === "protection") backend.protection.refresh()
            }
        }
    }
    Shortcut {
        sequence: "Space"
        enabled: win.onDrive && !win.modalOpen && primary.enabled && primary.visible
                 && !(win.activeFocusItem instanceof T.AbstractButton)
        onActivated: primary.clicked()
    }
    Shortcut { sequence: "Ctrl+I"; enabled: win.canNavigate && !win.auxiliary; onActivated: win.computing ? win.showDrive() : win.showCompute() }
    Shortcut { sequence: "Ctrl+B"; enabled: !win.modalOpen; onActivated: win.inDesk ? theme.sidebarCollapsed = !theme.sidebarCollapsed : navigation.fold() }
    Shortcut { sequence: "Ctrl+,"; enabled: win.canNavigate; onActivated: win.showAuxiliary(win.auxiliary === "settings" ? "" : "settings") }
    Shortcut {
        sequence: "Escape"
        enabled: win.canNavigate && !win.inDesk && win.auxiliary.length > 0
        onActivated: filesPage.finding ? filesPage.endSearch() : win.showAuxiliary("")
    }

    component Note: Label {
        Layout.fillWidth: true
        color: win.quiet
        textFormat: Text.PlainText
        font.pixelSize: 14
        wrapMode: Text.Wrap
        lineHeight: 1.22
    }
    component Action: Button {
        id: action
        Material.roundedScale: Material.NotRounded
        focusPolicy: Qt.TabFocus
        font.weight: Font.DemiBold
        font.capitalization: Font.MixedCase
        horizontalPadding: 15
        font.pixelSize: 14
        background: Rectangle {
            implicitHeight: 42
            implicitWidth: 64
            radius: 10
            color: !action.enabled ? win.surface : action.highlighted ? win.accent
                 : action.flat ? "transparent" : win.surface
            border.width: action.visualFocus ? 2 : action.highlighted || action.flat ? 0 : 1
            border.color: action.visualFocus ? win.ink : win.outline
            Rectangle {
                anchors.fill: parent
                radius: parent.radius
                color: action.highlighted ? win.buttonInk : win.ink
                opacity: action.down ? 0.18 : action.hovered && action.enabled ? 0.08 : 0
            }
        }
        contentItem: Label {
            text: action.text
            font: action.font
            color: action.enabled ? (action.highlighted ? win.buttonInk : win.ink) : win.quiet
            textFormat: Text.PlainText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }
    component Preference: RowLayout {
        id: pref
        required property string glyph
        required property string label
        required property string keyName
        required property bool value
        signal changeRequested()
        Layout.fillWidth: true
        Layout.minimumHeight: 54
        Layout.preferredHeight: 58
        spacing: 14
        Glyph { name: pref.glyph; ink: win.quiet; pixels: 20 }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: pref.label
            font.weight: Font.Medium
            TapHandler { onTapped: pref.changeRequested() }
        }
        SlideSwitch {
            shell: win
            objectName: pref.keyName
            checked: pref.value
            Accessible.name: pref.label
            onClicked: {
                checked = Qt.binding(() => pref.value)
                pref.changeRequested()
            }
        }
    }

    component Pages: ColumnLayout {
        id: view
        // Page replacement changes no backend state. Even a rapid second
        // navigation restarts the short entrance from a known position.
        property int direction: 1
        transform: Translate { id: pose }
        onVisibleChanged: {
            if (visible && theme.motion && win.visible) reveal.restart()
            else { reveal.stop(); opacity = 1; pose.x = 0 }
        }
        ParallelAnimation {
            id: reveal
            NumberAnimation { target: view; property: "opacity"; from: 0.5; to: 1; duration: 155; easing.type: Easing.OutCubic }
            NumberAnimation {
                target: pose; property: "x"
                from: view.direction * (win.rtl ? -14 : 14); to: 0
                duration: 195; easing.type: Easing.OutCubic
            }
        }
    }
    Shortcut { sequence: "Ctrl+1"; enabled: win.canNavigate; onActivated: win.showAuxiliary("workspace") }
    Loader {
        id: deskPage
        anchors.fill: parent
        active: win.inDesk
        visible: !backend.lockdown
        sourceComponent: WorkspaceView {
            shell: win
            secretInput: Component { Passphrase { caption: ""; maximumLength: 255 } }
        }
    }
    RowLayout {
        visible: !win.inDesk && !backend.lockdown
        anchors.fill: parent
        spacing: 0
        LayoutMirroring.enabled: win.rtl
        LayoutMirroring.childrenInherit: true
        Navigation { id: navigation; objectName: "sidebar"; shell: win }
        ColumnLayout {
            id: workspace
            objectName: "workspace"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.preferredWidth: 1
            Layout.fillHeight: true
            spacing: 0
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: win.inset
                Layout.rightMargin: win.inset
                Layout.preferredHeight: win.height < 640 ? 56 : 76
                spacing: 11
                IconButton {
                    visible: !!win.auxiliary
                    glyph: "back"
                    ink: win.quiet
                    reflect: win.rtl
                    text: qsTr("Back")
                    onClicked: win.showAuxiliary("")
                }
                VaultStatus { shell: win; stateKey: backend.statusKey; labelId: "status" }
                Label {
                    text: win.auxiliary === "settings" ? qsTr("Settings") : win.auxiliary === "activity"
                        ? qsTr("Activity") : win.auxiliary === "vaults" ? qsTr("Vaults")
                        : win.auxiliary === "protection" ? qsTr("Protection")
                        : win.auxiliary === "unified" ? qsTr("Compute preview")
                        : win.auxiliary === "files" ? qsTr("Files") : win.computing ? qsTr("Compute") : qsTr("Drive")
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                }
                Glyph {
                    visible: win.onDrive && !win.hiddenMount
                    pixels: 14
                    name: "chevron"
                    ink: win.quiet
                    rotation: win.rtl ? 180 : 0
                }
                Label {
                    Layout.fillWidth: true
                    text: win.onDrive && !win.hiddenMount ? backend.label : ""
                    textFormat: Text.PlainText
                    color: win.quiet
                    elide: Text.ElideMiddle
                    font.pixelSize: 14
                }
                IconButton {
                    visible: !!backend.terminalAccess.label
                    glyph: "terminal"
                    ink: win.gold
                    text: qsTr("Disconnect terminal") + "  " + backend.terminalAccess.label
                    onClicked: backend.terminalAccess.revoke()
                }
                IconButton {
                    objectName: "returnWorkspace"
                    text: qsTr("Workspace")
                    glyph: "folder"
                    ink: win.quiet
                    enabled: win.canNavigate
                    onClicked: win.showAuxiliary("workspace")
                }
                IconButton {
                    objectName: "darkMode"
                    text: win.dark ? qsTr("Light mode") : qsTr("Dark mode")
                    ink: win.quiet
                    glyph: win.dark ? "sun" : "moon"
                    onClicked: theme.darkMode = !win.dark
                }
            }
            Rectangle {
                readonly property bool definite: ["locked", "open", "busy", "locking"].includes(backend.statusKey)
                Layout.fillWidth: true
                implicitHeight: 2
                color: definite && !win.dark ? win.statusColor : win.outline
            }
            Pages {
                visible: win.auxiliary === "vaults" || win.auxiliary === "files"
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                Layout.minimumHeight: 0
                Layout.margins: win.inset
                VaultLibrary {
                    objectName: "vaultLibrary"
                    shell: win
                    visible: win.auxiliary === "vaults"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    onEditRequested: record => labelDialog.edit(record)
                }
                FilesView {
                    id: filesPage
                    objectName: "filesView"
                    shell: win
                    visible: win.auxiliary === "files"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    onAccessRequested: win.requestVaultAccess()
                    onAnswerRequested: answerDialog.open()
                    onReceivePackage: index => sharing.openFor(backend.files, index, true)
                }
            }
            ScrollView {
                id: page
                visible: !win.auxiliary || win.auxiliary === "settings" || win.auxiliary === "protection" || win.auxiliary === "unified"
                Layout.fillWidth: true
                Layout.minimumHeight: 0
                Layout.fillHeight: true
                contentWidth: availableWidth
                clip: true
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ColumnLayout {
                    width: page.availableWidth
                    spacing: 0
                    ProtectionPanel {
                        id: protectionPage
                        visible: win.auxiliary === "protection"
                        shell: win
                        Layout.fillWidth: true
                        Layout.margins: win.inset
                    }
                    Loader {
                        active: win.unifiedEnabled && win.auxiliary === "unified"
                        visible: active
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.margins: win.inset
                        sourceComponent: UnifiedPanel {
                            shell: win
                            session: win.protectedSession
                            enabled: win.canNavigate
                        }
                    }
                    Pages {
                        objectName: "settingsPanel"
                        visible: win.auxiliary === "settings"
                        Layout.fillWidth: true
                        Layout.margins: win.inset
                        spacing: 16
                        Label { text: qsTr("Appearance"); font.pixelSize: 25; font.weight: Font.DemiBold }
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: options.implicitHeight + 12
                            color: win.surface
                            border.color: win.outline
                            radius: 16
                            ColumnLayout {
                                id: options
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.margins: 18
                                spacing: 0
                                Preference {
                                    glyph: "moon"
                                    label: qsTr("Dark mode")
                                    keyName: "settingsDark"
                                    value: win.dark
                                    onChangeRequested: theme.darkMode = !win.dark
                                }
                                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: win.outline }
                                Preference {
                                    glyph: "sidebar"
                                    label: qsTr("Compact sidebar")
                                    keyName: "settingsSidebar"
                                    value: theme.sidebarCollapsed
                                    onChangeRequested: theme.sidebarCollapsed = !theme.sidebarCollapsed
                                }
                                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: win.outline }
                                Preference {
                                    glyph: "terminal"
                                    label: qsTr("Show live activity")
                                    keyName: "settingsActivity"
                                    value: !log.collapsed
                                    onChangeRequested: log.setExpanded(log.collapsed)
                                }
                                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: win.outline }
                                Preference {
                                    glyph: "clock"
                                    label: qsTr("Reduce motion")
                                    keyName: "settingsMotion"
                                    value: theme.reduceMotion
                                    onChangeRequested: theme.reduceMotion = !theme.reduceMotion
                                }
                                Note {
                                    visible: theme.saveFailed
                                    text: qsTr("Could not save this preference. It applies until you quit.")
                                    color: win.danger
                                }
                            }
                        }
                        Label { Layout.topMargin: 12; text: qsTr("Protection"); font.pixelSize: 21; font.weight: Font.DemiBold }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 12
                            Glyph { name: "clock"; ink: win.quiet }
                            Note { text: qsTr("Locks after 15 minutes of vault inactivity. Open files can delay locking.") }
                        }
                        Action {
                            objectName: "settingsProtection"
                            text: qsTr("Protection and recovery")
                            onClicked: win.showAuxiliary("protection")
                        }
                        Note { visible: backend.mounted; color: win.gold; text: qsTr("Vault unlocked. Press Ctrl+L to lock and clear results.") }
                        Rectangle { Layout.topMargin: 8; Layout.fillWidth: true; implicitHeight: 1; color: win.outline }
                        RowLayout {
                            Layout.fillWidth: true
                            Glyph { name: "terminal"; ink: win.quiet }
                            Note {
                                text: (backend.terminalNotice ? backend.terminalNotice + "\n" : "") + (backend.terminalAccess.label
                                    ? qsTr("Connected terminal") + "  " + backend.terminalAccess.label
                                    : qsTr("Terminal access is off. Run prokyon connect to request access."))
                            }
                            Action {
                                objectName: "settingsDisconnect"
                                visible: !!backend.terminalAccess.label
                                text: qsTr("Disconnect terminal")
                                onClicked: backend.terminalAccess.revoke()
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Note { text: "Prokyon  " + Application.version; font.family: win.mono; font.pixelSize: 12 }
                            Action { objectName: "commandsButton"; text: qsTr("Terminal commands"); onClicked: commands.open() }
                            Action { objectName: "settingsHelp"; flat: true; text: qsTr("Help and keys"); onClicked: win.openHelp() }
                        }
                    }
                    Pages {
                        id: panel
                        objectName: "jobPanel"
                        visible: win.computing && !win.auxiliary
                        Layout.fillWidth: true
                        Layout.margins: win.inset
                        spacing: 9
                        readonly property bool ready: !!panel.report.verified
                        readonly property var report: win.job.result
                        property bool gpu: false
                        property bool remote: false
                        function resetTarget() {
                            sendDialog.close()
                            host.clear()
                            remote = false
                            gpu = false
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Glyph { name: "compute"; ink: win.accent; pixels: 25 }
                            Label {
                                Layout.fillWidth: true
                                text: "Prokyon Compute"
                                horizontalAlignment: Text.AlignLeft
                                font.pixelSize: page.width < 515 ? 19 : 26
                                font.weight: Font.DemiBold
                                wrapMode: Text.Wrap
                            }
                            Label {
                                text: panel.remote ? "SSH" : qsTr("Local")
                                color: panel.remote ? win.gold : win.quiet
                                font.pixelSize: 13
                            }
                            IconButton {
                                objectName: "endCompute"; glyph: "power"; ink: win.quiet
                                text: qsTr("Clear and turn off"); onClicked: win.job.reset()
                            }
                        }
                        Note {
                            visible: backend.mounted
                            color: win.gold
                            text: qsTr("Vault unlocked. Press Ctrl+L to lock and clear results.")
                        }
                        ColumnLayout {
                            visible: !panel.ready
                            Layout.fillWidth: true
                            spacing: 6
                            RowLayout {
                                Layout.fillWidth: true
                                enabled: !win.job.busy
                                spacing: 8
                                Action {
                                    text: qsTr("Linear model")
                                    objectName: "linearMode"
                                    highlighted: !win.job.selection
                                    onClicked: { panel.resetTarget(); win.job.selection = false }
                                }
                                Action {
                                    text: qsTr("Selection")
                                    objectName: "selectionMode"
                                    highlighted: win.job.selection
                                    onClicked: { panel.resetTarget(); win.job.selection = true }
                                }
                            }
                            Note {
                                text: win.job.selection
                                    ? qsTr("A private flag selects the left (1) or right (0) encrypted value in each row. Use only non-sensitive inputs.")
                                    : qsTr("Run a linear model with encrypted weights, bias and inputs. The secret key stays on this computer.")
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 12
                                Action {
                                    objectName: "chooseJob"
                                    text: qsTr("Choose job")
                                    enabled: !win.job.busy
                                    highlighted: !win.job.file.length
                                    onClicked: win.job.pick()
                                }
                                Note {
                                    text: win.job.file || qsTr("Select a .prokyon job file.")
                                    textFormat: Text.PlainText
                                    wrapMode: Text.NoWrap
                                    elide: Text.ElideMiddle
                                    Layout.minimumWidth: 0
                                }
                            }
                            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Qt.alpha(win.ink, 0.16) }
                            RowLayout {
                                visible: !win.job.selection
                                Layout.fillWidth: true
                                enabled: !win.job.busy
                                Label { text: qsTr("Run on"); font.bold: true; Layout.fillWidth: true; wrapMode: Text.Wrap }
                                CheckBox {
                                    text: qsTr("Remote")
                                    objectName: "remote"
                                    checked: panel.remote
                                    onClicked: {
                                        panel.remote = checked
                                        if (!checked && !win.job.linearGpu) panel.gpu = false
                                        win.job.clearResult()
                                    }
                                }
                                CheckBox {
                                    text: "GPU"
                                    objectName: "gpu"
                                    enabled: panel.remote || win.job.linearGpu
                                    checked: panel.gpu
                                    onClicked: { panel.gpu = checked; win.job.clearResult() }
                                }
                            }
                            RowLayout {
                                visible: win.job.selection
                                Layout.fillWidth: true
                                Label { text: "BGV"; font.bold: true; Layout.fillWidth: true }
                                Switch {
                                    objectName: "ninefold"
                                    text: qsTr("Ninefold recovery")
                                    enabled: !win.job.busy
                                    checked: win.job.ninefold
                                    onClicked: win.job.ninefold = checked
                                }
                            }
                            Note {
                                visible: win.job.selection && win.job.saveFailed
                                text: qsTr("Could not save this preference. It applies until you quit.")
                                color: win.danger
                            }
                            Item {
                                readonly property bool open: win.job.selection && win.job.ninefold
                                property real progress: open ? 1 : 0
                                Behavior on progress {
                                    enabled: theme.motion
                                    NumberAnimation { duration: 175; easing.type: Easing.OutCubic }
                                }
                                visible: open || progress > 0
                                enabled: open
                                Layout.fillWidth: true
                                implicitHeight: Math.round(modeRow.implicitHeight * progress)
                                opacity: progress
                                clip: true
                                RowLayout {
                                    id: modeRow
                                    width: parent.width
                                    spacing: 10
                                    ComboBox {
                                        id: execution
                                        rightPadding: win.rtl ? 16 : 36
                                        leftPadding: win.rtl ? 36 : 16
                                        objectName: "selectionModePicker"
                                        Layout.preferredWidth: page.width < 560 ? 148 : 185
                                        enabled: !win.job.busy
                                        model: [qsTr("Auto"), qsTr("Local"), qsTr("Accelerated")]
                                        currentIndex: win.job.mode
                                        delegate: ItemDelegate {
                                            required property int index
                                            required property string modelData
                                            width: execution.width
                                            text: modelData
                                            enabled: index < 2 || (index === 2 && win.job.device.length > 0)
                                            highlighted: execution.highlightedIndex === index
                                        }
                                        onActivated: index => {
                                            win.job.mode = index
                                            // Keyboard navigation can reach a disabled delegate.
                                            if (index !== win.job.mode)
                                                currentIndex = Qt.binding(() => win.job.mode)
                                        }
                                    }
                                    Note {
                                        text: win.job.mode === 2 ? qsTr("Experimental GPU · %1").arg(win.job.device)
                                            : win.job.mode === 1 ? qsTr("Local CPU · no network")
                                            : win.job.probing ? qsTr("Detecting NVIDIA hardware…")
                                            : win.job.calibratedGpu ? qsTr("GPU for 4,096 rows · CPU for other sizes")
                                            : win.job.device.length ? qsTr("Auto selects CPU · %1 detected").arg(win.job.device)
                                            : qsTr("Local CPU · no compatible GPU detected")
                                    }
                                }
                            }
                            TextField {
                                Layout.fillWidth: true
                                id: host
                                objectName: "host"
                                placeholderText: qsTr("SSH host or user@host")
                                visible: panel.remote
                                enabled: !win.job.busy
                                maximumLength: 317
                                onTextEdited: win.job.clearResult()
                            }
                            Note {
                                text: win.job.selection && win.job.ninefold
                                     ? qsTr("9 local stores in memory · 5 needed to recover. This does not back up files.")
                                     : win.job.selection ? qsTr("Ninefold can recover this request from any 5 of 9 stores in memory. It does not back up files.")
                                     : panel.remote ? qsTr("Review the destination before sending. The key stays here.")
                                     : win.job.linearProbing ? qsTr("Detecting NVIDIA hardware…")
                                     : !win.job.linearGpu ? qsTr("Local CPU · no compatible GPU detected")
                                     : panel.gpu ? qsTr("This computer · NVIDIA GPU · no network")
                                     : qsTr("This computer · CPU · no network")
                                font.pixelSize: 13
                            }
                            Note {
                                visible: win.job.message.length > 0
                                text: win.job.message
                                color: win.danger
                            }
                            RowLayout {
                                Action {
                                    objectName: "runJob"
                                    highlighted: win.job.file.length > 0
                                    enabled: win.job.allowed && !win.job.busy && win.job.file.length > 0 && (!panel.remote || host.text.trim().length > 0)
                                    text: win.job.busy ? qsTr("Working")
                                        : panel.remote ? qsTr("Review and send") : qsTr("Run encrypted job")
                                    onClicked: {
                                        if (panel.remote) sendDialog.open()
                                        else win.job.run(panel.gpu, false, "")
                                    }
                                }
                                Action { objectName: "cancelJob"; visible: win.job.busy; text: qsTr("Cancel"); onClicked: win.job.cancel() }
                            }
                            Note {
                                visible: win.job.busy && win.job.progress.length > 0
                                text: win.job.progress
                                color: win.accent
                            }
                        }
                        ColumnLayout {
                            objectName: "verifiedResult"
                            Layout.fillWidth: true
                            visible: panel.ready
                            spacing: 10
                            Note {
                                color: win.success
                                text: qsTr("Verified on this computer")
                                font.weight: Font.Bold
                            }
                            Note {
                                text: !panel.ready ? "" : win.job.selection
                                    ? qsTr("Values selected  %1   ·   BGV batches  %2").arg(panel.report.values.length).arg(panel.report.batches)
                                    : qsTr("%1 predictions · %2 inputs per prediction").arg(panel.report.values.length).arg(panel.report.features)
                            }
                            Note {
                                visible: panel.ready && win.job.selection
                                text: panel.report.ninefold
                                    ? qsTr("Ninefold · request recovered · %1/9 in-memory stores · %2").arg(panel.report.stores).arg(panel.report.backend === "bgv-cuda" ? "NVIDIA GPU" : "CPU")
                                    : qsTr("Standard selection · local CPU")
                            }
                            Label {
                                Layout.fillWidth: true
                                text: panel.ready ? panel.report.values.slice(0, 8).map(v => Number(v).toLocaleString(Qt.locale(), "f", win.job.selection ? 0 : 4)).join("  ") : ""
                                color: win.ink
                                font.family: win.mono
                                font.pixelSize: 20
                                wrapMode: Text.Wrap
                            }
                            Note { text: win.job.selection ? qsTr("Showing up to eight outputs. Every selection matched exactly.")
                                                         : qsTr("Showing up to eight outputs. Each passed the local accuracy check.") }
                            Flow {
                                Layout.fillWidth: true
                                spacing: 6
                                Action { text: qsTr("New job"); highlighted: true; onClicked: { win.job.clearResult(); panel.resetTarget() } }
                                Action { text: qsTr("Clear and turn off"); onClicked: win.job.reset() }
                            }
                        }
                    }
                    Pages {
                        direction: -1
                        visible: win.onDrive
                        Layout.fillWidth: true
                        Layout.leftMargin: win.inset
                        Layout.rightMargin: win.inset
                        Layout.topMargin: win.height < 650 ? 14 : 26
                        Layout.bottomMargin: 18
                        spacing: win.height < 650 ? 11 : 17
                        RowLayout {
                            visible: !!backend.singleFile.lockNotice || (backend.canBrowse && !backend.singleFile.busy && !!backend.singleFile.note)
                            Layout.fillWidth: true
                            Note {
                                objectName: "interruptedFileNotice"
                                text: backend.singleFile.lockNotice || backend.singleFile.note
                                color: backend.singleFile.failed ? win.danger : win.ink
                            }
                            Action {
                                flat: true
                                text: qsTr("Dismiss")
                                onClicked: backend.singleFile.clearNotice()
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: page.width < 540 ? 4 : 10
                            Repeater {
                                model: [qsTr("Create"), qsTr("Unlock"), qsTr("Encrypt"), qsTr("Lock")]
                                delegate: RowLayout {
                                    id: phase
                                    required property int index
                                    required property string modelData
                                    readonly property bool active: index === win.step
                                    readonly property bool done: index < win.step
                                    Layout.fillWidth: index < 3
                                    spacing: page.width < 540 ? 4 : 9
                                    Rectangle {
                                        implicitWidth: page.width < 540 ? 21 : 26
                                        implicitHeight: implicitWidth
                                        radius: width/2
                                        color: phase.active ? win.accent : phase.done ? win.accentFill : win.surface
                                        border.color: phase.active || phase.done ? "transparent" : win.outline
                                        Label {
                                            anchors.centerIn: parent
                                            visible: !phase.done
                                            text: phase.index + 1
                                            font.weight: Font.DemiBold
                                            font.pixelSize: 12
                                            color: phase.active ? win.buttonInk : win.quiet
                                        }
                                        Glyph { anchors.centerIn: parent; visible: phase.done; name: "check"; pixels: 15; weight: 2.4; ink: win.accent }
                                    }
                                    Label {
                                        text: phase.modelData
                                        font.pixelSize: page.width < 540 ? 12 : 14
                                        font.weight: phase.active ? Font.DemiBold : Font.Medium
                                        color: phase.active || phase.done ? win.accent : win.quiet
                                    }
                                    Rectangle {
                                        visible: phase.index < 3
                                        Layout.fillWidth: true
                                        Layout.leftMargin: page.width < 540 ? 0 : 5
                                        Layout.rightMargin: Layout.leftMargin
                                        implicitHeight: 1
                                        color: phase.done ? win.accent : win.outline
                                    }
                                }
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.topMargin: win.height < 650 ? 0 : 8
                            spacing: 20
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                Label {
                                    Layout.fillWidth: true
                                    objectName: "headline"
                                    font.pixelSize: page.width < 520 ? 25 : 32
                                    font.weight: Font.DemiBold
                                    font.letterSpacing: -0.6
                                    text: win.hiddenMount ? qsTr("Lock the open vault")
                                        : backend.folderImport ? qsTr("Encrypting a folder")
                                        : backend.importing ? (backend.progress < 50 ? qsTr("Encrypting a copy") : qsTr("Checking the copy"))
                                        : backend.completed ? qsTr("Vault locked")
                                        : backend.mounted ? (backend.copied ? qsTr("Lock when finished") : qsTr("Add files or folders"))
                                        : backend.exists ? qsTr("Unlock your vault") : qsTr("Create a vault")
                                    wrapMode: Text.Wrap
                                }
                                Note {
                                    font.pixelSize: 15
                                    text: win.hiddenMount ? qsTr("Close any files, then lock this session before continuing.")
                                          : backend.folderImport ? qsTr("Keep this window open until verification finishes.")
                                          : backend.completed ? qsTr("Your encrypted copy is locked. The original is still in its old location.")
                                          : backend.mounted ? (backend.copied ? qsTr("Close open files, then lock the vault or add another copy.")
                                          : backend.folderVault ? qsTr("Copy the contents of this folder, choose another folder or add a single file. Only copies inside the vault are protected.")
                                          : qsTr("Choose a file or folder. Prokyon verifies the encrypted copy and leaves the original in place."))
                                          : backend.exists ? qsTr("Unlock this vault or choose a different folder to create or open another vault.")
                                          : backend.folderVault ? qsTr("Create an empty vault here. After unlocking, choose Copy this folder to encrypt copies of its contents.")
                                          : qsTr("Create a vault here or choose a folder on this computer or a drive. Existing files stay unchanged.")
                                }
                            }
                            Item {
                                visible: page.width >= 620 && win.height >= 680
                                implicitWidth: 144
                                implicitHeight: 110
                                LayoutMirroring.enabled: false
                                LayoutMirroring.childrenInherit: true
                                Rectangle {
                                    anchors.centerIn: parent
                                    width: 110; height: 110; radius: 55
                                    color: win.dark ? win.surface : Qt.alpha(win.statusColor, 0.045)
                                    Image {
                                        objectName: "vaultOrbit"
                                        anchors.fill: parent
                                        source: win.dark ? "image://brand/orbit-dark" : "image://brand/orbit-light"
                                        sourceSize: Qt.size(220, 220)
                                        mipmap: true
                                        rotation: win.lockAngle
                                    }
                                    Glyph {
                                        anchors.centerIn: parent
                                        name: backend.mounted ? "unlock" : win.vault.status === "locked"
                                            ? "lock" : win.vault.status === "empty" ? "plus" : "help"
                                        pixels: 30
                                        weight: 1.85
                                        ink: win.statusColor
                                    }
                                }
                            }
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            visible: !win.hiddenMount
                            implicitHeight: locationRow.implicitHeight + 32 + (driveInfo.visible ? driveInfo.implicitHeight + 12 : 0)
                            radius: 15
                            color: win.dark ? win.surface : Qt.alpha(win.statusColor, 0.045)
                            border.color: win.dark ? win.outline : Qt.alpha(win.statusColor, 0.21)
                            RowLayout {
                                id: locationRow
                                anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                                anchors.margins: 17
                                anchors.topMargin: 16
                                spacing: 14
                                Rectangle {
                                    implicitWidth: 40; implicitHeight: 40
                                    radius: 11
                                    color: win.canvas
                                    border.color: win.outline
                                    Glyph { anchors.centerIn: parent; name: backend.external ? "drive" : "folder"; ink: win.statusColor; pixels: 21 }
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 4
                                    Label { text: win.vault.name ? win.vault.name + "  ·  " + backend.label : backend.label; textFormat: Text.PlainText; Layout.fillWidth: true; elide: Text.ElideMiddle; font.weight: Font.DemiBold; font.pixelSize: 15 }
                                    Note {
                                        id: storagePath
                                        visible: !backend.mounted
                                        text: backend.location
                                        font.family: win.mono
                                        font.pixelSize: 12
                                        wrapMode: Text.NoWrap
                                        elide: Text.ElideMiddle
                                        ToolTip.visible: truncated && pathHover.hovered
                                        ToolTip.text: text
                                        HoverHandler { id: pathHover }
                                    }
                                    Note {
                                        text: backend.mounted ? qsTr("For multiple files, open the file manager and copy them into the vault.")
                                            : qsTr("Encrypted storage only. Never paste files directly into this folder.")
                                        font.pixelSize: 13
                                    }
                                }
                                IconButton {
                                    objectName: "labelVault"
                                    glyph: "edit"
                                    text: qsTr("Edit label")
                                    visible: !!win.vault.key
                                    ink: win.quiet
                                    enabled: win.canNavigate
                                    onClicked: labelDialog.edit(win.vault)
                                }
                            }
                            ColumnLayout {
                                id: driveInfo
                                visible: backend.external
                                anchors.left: locationRow.left
                                anchors.right: locationRow.right
                                anchors.top: locationRow.bottom
                                anchors.topMargin: 12
                                spacing: 8
                                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: win.outline }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 10
                                    Glyph {
                                        name: win.driveStatus === "paired" ? "key" : "drive"
                                        ink: win.driveTone(win.driveStatus)
                                        pixels: 17
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        spacing: 2
                                        Note {
                                            objectName: "driveIdentity"
                                            text: backend.driveWorking ? qsTr("Updating pairing…") : win.driveText(win.driveStatus)
                                            font.weight: Font.DemiBold
                                            color: win.driveTone(win.driveStatus)
                                        }
                                        Note {
                                            visible: !!text && !backend.driveWorking
                                            text: win.driveHint()
                                            font.pixelSize: 13
                                        }
                                    }
                                    Action {
                                        objectName: "pairDrive"
                                        text: qsTr("Pair drive")
                                        visible: win.driveStatus === "unpaired" || win.driveStatus === "unfamiliar"
                                        enabled: win.choosing && backend.canPairDrive
                                        onClicked: driveDialog.review(false)
                                    }
                                    Action {
                                        objectName: "forgetDrive"
                                        text: qsTr("Forget drive")
                                        flat: true
                                        visible: win.driveStatus === "paired" && !backend.mounted
                                        enabled: win.choosing && backend.canForgetDrive
                                        onClicked: driveDialog.review(true)
                                    }
                                }
                                Note {
                                    objectName: "driveNotice"
                                    visible: !!text
                                    text: backend.driveNotice
                                    color: win.ink
                                    font.pixelSize: 13
                                    onTextChanged: function(value) { if (value && backend.external) Accessible.announce(value) }
                                }
                            }
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: 10
                            Action {
                                id: primary
                                objectName: "primary"
                                highlighted: true
                                visible: !backend.busy
                                enabled: backend.mounted ? !backend.busy : backend.ready
                                text: backend.mounted ? (backend.canBrowse && !backend.copied ? qsTr("Encrypt a copy") : qsTr("Lock vault"))
                                      : backend.exists ? qsTr("Unlock vault") : qsTr("Create vault")
                                onClicked: {
                                    if (backend.canBrowse && !backend.copied) backend.chooseProtectedFile()
                                    else if (backend.mounted) backend.lock()
                                    else win.requestVaultAccess()
                                }
                            }
                            Action {
                                visible: backend.canBrowse
                                objectName: "secondaryVaultAction"
                                text: backend.copied ? qsTr("Encrypt another") : qsTr("Lock vault")
                                onClicked: backend.copied ? backend.chooseProtectedFile() : backend.lock()
                            }
                            Action {
                                visible: backend.canBrowse
                                objectName: "vaultOnlyCopy"
                                text: qsTr("Vault-only copy")
                                onClicked: backend.chooseFile()
                            }
                            Action {
                                visible: win.choosing
                                objectName: "chooseVaultFolder"
                                text: qsTr("Choose vault folder")
                                onClicked: win.chooseVaultFolder()
                            }
                            Action {
                                visible: backend.canBrowse && backend.folderVault
                                objectName: "copyThisFolder"
                                text: qsTr("Copy this folder")
                                onClicked: backend.reviewFolder(false)
                            }
                            Action {
                                visible: backend.canBrowse
                                objectName: "addFolder"
                                text: qsTr("Add folder")
                                onClicked: backend.chooseImportFolder()
                            }
                            Action {
                                visible: backend.canBackup || backend.canRestore
                                objectName: "copyButton"
                                text: backend.canRestore ? qsTr("Restore desktop") : qsTr("Back up desktop")
                                onClicked: {
                                    copyDialog.restoring = backend.canRestore
                                    copyDialog.backup = backend.backupName
                                    copyDialog.open()
                                }
                            }
                            Action {
                                visible: backend.canBrowse
                                text: qsTr("Browse vault")
                                onClicked: { win.showAuxiliary("files"); backend.files.showVault() }
                            }
                            Action { visible: backend.canBrowse; text: qsTr("Open in file manager"); onClicked: backend.browse() }
                        }
                        RowLayout {
                            visible: backend.importing
                            Layout.fillWidth: true
                            ProgressBar {
                                Layout.fillWidth: true
                                from: 0
                                to: 100
                                indeterminate: backend.folderImport
                                value: backend.progress
                                Accessible.name: qsTr("Copy and verification progress")
                            }
                            Label { visible: !backend.folderImport; text: backend.progress + "%" }
                        }
                        Note {
                            objectName: "terminalNotice"
                            visible: !!backend.terminalNotice
                            text: backend.terminalNotice
                            color: win.danger
                            font.weight: Font.DemiBold
                        }
                        Note {
                            visible: backend.protection.busy || backend.protection.failed
                            text: backend.protection.note
                            color: backend.protection.failed ? win.danger : win.quiet
                            textFormat: Text.PlainText
                        }
                        Action {
                            objectName: "lockRetry"
                            visible: backend.lockState === "busy" || backend.lockRetry
                            text: backend.lockRetry ? qsTr("Stop retrying") : qsTr("Retry lock for 10 minutes")
                            onClicked: backend.setLockRetry(!backend.lockRetry)
                        }
                        Action {
                            visible: backend.protection.previousLocations.length > 0 || backend.protection.backupPending
                            text: backend.protection.backupPending ? qsTr("Review pending backup") : qsTr("Review previous backup settings")
                            onClicked: win.showAuxiliary("protection")
                        }
                        Note {
                            visible: backend.message.length > 0
                            objectName: "message"
                            id: notice
                            property bool announcedWait: false
                            onTextChanged: {
                                if (notice.text && (!backend.unlockWait || !notice.announcedWait)) notice.Accessible.announce(notice.text)
                                notice.announcedWait = backend.unlockWait > 0
                            }
                            text: backend.message
                            font.weight: Font.Medium
                            color: backend.messageIsError ? win.danger : win.ink
                        }
                        RowLayout {
                            visible: !backend.completed && !backend.importing
                            Layout.fillWidth: true
                            spacing: 7
                            Glyph { name: "clock"; ink: win.quiet; pixels: 15 }
                            Note {
                                text: qsTr("Locks after 15 minutes of vault inactivity. Open files can delay locking.")
                                font.pixelSize: 13
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            visible: backend.external && !backend.mounted && (backend.canBackup || backend.canRestore || backend.backupName.length > 0)
                            Note {
                                text: backend.canRestore ? qsTr("Latest desktop backup on this drive") : qsTr("Desktop backup")
                                font.weight: Font.DemiBold
                            }
                            Note {
                                text: backend.backupName || qsTr("Back up a locked desktop vault to this drive.")
                                font.pixelSize: 12
                            }
                        }
                    }
                }
            }
            Terminal {
                id: log
                objectName: "activityPanel"
                visible: !win.auxiliary || win.auxiliary === "activity"
                Layout.fillWidth: true
                Layout.fillHeight: fullscreen
                Layout.leftMargin: win.inset
                Layout.rightMargin: win.inset
                Layout.topMargin: fullscreen ? 24 : 6
                Layout.bottomMargin: win.height > 630 ? 26 : 15
                feed: backend.activity
                shell: win
                busy: backend.busy || win.job.busy
                corners: 15
                fullscreen: win.auxiliary === "activity"
                onLeaveFullscreen: win.showAuxiliary("")
            }
        }
    }

    Popup {
        id: lockdown
        objectName: "emergencyLockdown"
        parent: Overlay.overlay
        z: 100
        width: win.width
        height: win.height
        padding: 0
        visible: backend.lockdown
        modal: true
        focus: true
        closePolicy: Popup.NoAutoClose
        enter: Transition {}
        exit: Transition {}
        background: Rectangle { color: win.canvas }
        // Wait for the final close signal from any previous approval sheet.
        // It must never overlap an approval made after resuming.
        readonly property bool working: backend.busy || win.dialogOpen || !!sharing.session?.busy || !!win.protectedSession?.busy
            || (typeof shield !== "undefined" && shield.busy)
        readonly property bool closedView: backend.known && !backend.mounted && backend.lockState === "locked"
        readonly property bool needsRetry: !working && !closedView
        contentItem: Item {
            ColumnLayout {
                width: Math.min(490, win.width - 56)
                anchors.centerIn: parent
                spacing: 18
                LayoutMirroring.enabled: win.rtl
                LayoutMirroring.childrenInherit: true
                RowLayout {
                    spacing: 12
                    Glyph { name: "shield"; pixels: 27; ink: win.ink }
                    Label {
                        text: qsTr("Emergency lockdown")
                        color: win.ink
                        font.pixelSize: 24
                        font.weight: Font.DemiBold
                        Accessible.role: Accessible.Heading
                    }
                }
                Note {
                    text: qsTr("Terminal access and folder watching have ended. Shield and Compute are off. Copies already saved or sent remain outside the vault.")
                }
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: win.outline }
                Note {
                    id: lockdownNotice
                    objectName: "lockdownNotice"
                    color: !backend.known || lockdown.needsRetry ? win.danger : lockdown.working ? win.gold : win.success
                    font.weight: Font.DemiBold
                    text: !backend.known ? qsTr("Could not verify the mount state. Check your login session and retry.")
                        : backend.lockState === "busy" ? backend.message
                        : lockdown.working ? (lockdown.closedView
                            ? qsTr("No vault is open. Waiting for the current operation to finish.")
                            : qsTr("Waiting for the vault to close. Keep drives connected."))
                        : backend.mounted ? qsTr("The vault is still open. Close files and terminals in the vault and retry.")
                        : qsTr("No vault is open. Resuming keeps the vault locked and requires fresh approvals.")
                    onTextChanged: if (lockdown.visible) Accessible.announce(lockdownNotice.text)
                }
                Note { text: qsTr("Lockdown lasts for this app session. Lock your computer before stepping away.") }
                RowLayout {
                    spacing: 10
                    Action {
                        objectName: "retryEmergencyLock"
                        visible: lockdown.needsRetry
                        text: qsTr("Retry lock now")
                        highlighted: true
                        onClicked: backend.autoLock()
                    }
                    Action {
                        objectName: "lockdownRetry"
                        visible: backend.lockState === "busy" || backend.lockRetry
                        text: backend.lockRetry ? qsTr("Stop retrying") : qsTr("Retry lock for 10 minutes")
                        onClicked: backend.setLockRetry(!backend.lockRetry)
                    }
                    Action {
                        objectName: "resumeAccess"
                        visible: !lockdown.working && lockdown.closedView
                        text: qsTr("Resume access")
                        highlighted: true
                        onClicked: backend.resumeAccess()
                    }
                }
            }
        }
    }

    component Sheet: Popup {
        id: sheet
        Shortcut { sequence: "Ctrl+L"; enabled: sheet.visible; onActivated: backend.autoLock() }
        Shortcut { sequence: "Ctrl+Q"; enabled: sheet.visible; onActivated: win.close() }
        Shortcut { sequence: "Ctrl+W"; enabled: sheet.visible; onActivated: win.close() }
        anchors.centerIn: Overlay.overlay
        width: Math.min(490, win.width - 56)
        modal: true
        Overlay.modal: Rectangle { color: "#75000000" }
        focus: true
        padding: 22
        background: Rectangle { color: win.canvas; border.color: win.outline; radius: 17 }
        closePolicy: Popup.CloseOnEscape
    }
    Sheet {
        id: pairing
        objectName: "terminalPairing"
        property string terminal: ""
        property string number: ""
        onOpened: denyPairing.forceActiveFocus(Qt.TabFocusReason)
        property bool accepted: false
        onClosed: { win.terminalDecision(accepted); accepted = false }
        Timer { interval: 60000; running: pairing.visible; onTriggered: pairing.close() }
        contentItem: ColumnLayout {
            spacing: 14
            LayoutMirroring.enabled: win.rtl
            LayoutMirroring.childrenInherit: true
            Label { text: qsTr("Allow terminal access?"); font.pixelSize: 22; font.weight: Font.DemiBold }
            Note { text: qsTr("Only approve if you ran prokyon connect and the numbers match. This shell can control vaults and list files.") }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 78
                color: win.surface
                border.color: win.outline
                radius: 12
                Column {
                    anchors.centerIn: parent
                    Label { anchors.horizontalCenter: parent.horizontalCenter; text: pairing.number; font.family: win.mono; font.pixelSize: 25; font.letterSpacing: 4 }
                    Label { anchors.horizontalCenter: parent.horizontalCenter; text: pairing.terminal; color: win.quiet; font.family: win.mono; font.pixelSize: 12 }
                }
            }
            Note { text: qsTr("Access ends on lock, after 5 minutes idle or after 30 minutes total.") }
            RowLayout {
                Layout.fillWidth: true
                Action {
                    id: denyPairing
                    objectName: "denyTerminal"
                    text: qsTr("Deny")
                    onClicked: pairing.close()
                }
                Item { Layout.fillWidth: true }
                Action {
                    objectName: "approveTerminal"
                    text: qsTr("Allow this terminal")
                    highlighted: true
                    onClicked: {
                        pairing.accepted = true
                        pairing.close()
                    }
                }
            }
        }
    }
    Sheet {
        id: commands
        objectName: "commandsDialog"
        width: Math.min(790, win.width - 48)
        height: Math.min(650, win.height - 48)
        contentItem: ColumnLayout {
            LayoutMirroring.enabled: win.rtl
            LayoutMirroring.childrenInherit: true
            spacing: 10
            RowLayout {
                Glyph { name: "terminal"; ink: win.accent }
                Label { Layout.fillWidth: true; text: qsTr("Terminal commands"); font.weight: Font.DemiBold; font.pixelSize: 20 }
                IconButton { text: qsTr("Close"); glyph: "close"; ink: win.quiet; onClicked: commands.close() }
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                TextArea {
                    LayoutMirroring.enabled: false
                    topInset: 0
                    bottomInset: 0
                    topPadding: 14
                    bottomPadding: 14
                    readOnly: true
                    selectByMouse: true
                    textFormat: TextEdit.PlainText
                    text: backend.terminalHelp()
                    font.family: win.mono
                    font.pixelSize: 13
                    wrapMode: TextEdit.Wrap
                    background: Rectangle { color: win.surface; radius: 10 }
                }
            }
        }
    }
    Sheet {
        id: labelDialog
        objectName: "labelDialog"
        property string vaultKey: ""
        property bool failed: false
        property bool saved: false
        function edit(record: var) {
            vaultKey = record.key
            vaultName.text = record.name
            vaultGroup.text = record.group
            pin.checked = record.pinned
            saved = !!record.name || !!record.group || record.pinned
            failed = false
            open()
        }
        function save(remove: bool) {
            failed = !backend.labelVault(vaultKey, remove ? "" : vaultName.text,
                                         remove ? "" : vaultGroup.text, !remove && pin.checked)
            if (!failed) close()
        }
        onOpened: { vaultName.forceActiveFocus(); vaultName.selectAll() }
        onClosed: { vaultName.clear(); vaultGroup.clear(); vaultKey = "" }
        contentItem: ColumnLayout {
            LayoutMirroring.enabled: win.rtl
            LayoutMirroring.childrenInherit: true
            spacing: 10
            Label { text: qsTr("Edit label"); font.pixelSize: 22; font.weight: Font.DemiBold }
            Note { text: qsTr("Names and groups are visible while locked. Use non-sensitive labels. Only this computer remembers them.") }
            FormField {
                id: vaultName
                objectName: "vaultName"
                caption: qsTr("Vault name")
                maximumLength: 40
                inputMethodHints: Qt.ImhNoPredictiveText
                onAccepted: vaultGroup.forceActiveFocus()
            }
            FormField {
                id: vaultGroup
                objectName: "vaultGroup"
                caption: qsTr("Group (optional)")
                maximumLength: 24
                inputMethodHints: Qt.ImhNoPredictiveText
                onAccepted: if (saveLabel.enabled) labelDialog.save(false)
            }
            RowLayout {
                Glyph { name: "pin"; ink: win.quiet }
                Label { Layout.fillWidth: true; text: qsTr("Pin to top") }
                SlideSwitch { shell: win; id: pin; objectName: "vaultPin"; Accessible.name: qsTr("Pin to top") }
            }
            Note { visible: labelDialog.failed; color: win.danger; text: qsTr("Could not save this label. Check the name and the drive, then try again.") }
            RowLayout {
                Layout.fillWidth: true
                Action {
                    objectName: "removeLabel"
                    flat: true
                    visible: labelDialog.saved
                    text: qsTr("Remove label")
                    onClicked: labelDialog.save(true)
                }
                Item { Layout.fillWidth: true }
                Action { text: qsTr("Cancel"); flat: true; onClicked: labelDialog.close() }
                Action {
                    id: saveLabel
                    objectName: "saveLabel"
                    text: qsTr("Save")
                    highlighted: true
                    enabled: vaultName.text.trim().length > 0
                    onClicked: labelDialog.save(false)
                }
            }
        }
    }
    component FormField: TextField {
        id: input
        required property string caption
        Layout.fillWidth: true
        Accessible.name: caption
        topPadding: fieldLabel.implicitHeight + 10
        bottomPadding: 7
        background: Rectangle {
            implicitWidth: 120
            implicitHeight: 58
            radius: 9
            color: win.canvas
            border.width: input.activeFocus ? 2 : 1
            border.color: input.activeFocus ? win.accent : Qt.alpha(win.quiet, 0.55)
        }
        // Keep the caption off the border and independent of mask spacing.
        Label {
            id: fieldLabel
            anchors.left: parent.left
            anchors.leftMargin: 16
            anchors.top: parent.top
            anchors.topMargin: 8
            text: input.caption
            font.letterSpacing: 0
            font.pixelSize: 12
            font.weight: Font.Medium
            color: input.activeFocus ? win.accent : win.quiet
            Accessible.ignored: true
        }
    }
    component Passphrase: FormField {
        id: field
        property bool revealed: false
        // Keep Qt's password, selection and clipboard rules active even
        // while looking. The eye opens a non-editable preview below the
        // bullets so the real cursor still tracks the native editor.
        readonly property int previewHeight: revealed ? peek.height + 3 : 0
        implicitHeight: Math.max(58, contentHeight + topPadding + 7) + previewHeight
        leftPadding: win.rtl ? 50 : 16
        rightPadding: win.rtl ? 16 : 50
        bottomPadding: 7 + previewHeight
        echoMode: TextInput.Password
        // Avoid mouse selection gestures that populate PRIMARY on Linux.
        // Keyboard selection and paste remain available while looking.
        selectByMouse: !revealed
        passwordCharacter: "•"
        passwordMaskDelay: 0
        font.letterSpacing: length ? 1.5 : 0
        inputMethodHints: Qt.ImhSensitiveData | Qt.ImhHiddenText | Qt.ImhNoPredictiveText
        // In particular Cut must not delete the selection when copy is disabled.
        Keys.onPressed: event => {
            if (event.matches(StandardKey.Copy) || event.matches(StandardKey.Cut))
                event.accepted = true
        }
        onActiveFocusChanged: if (!activeFocus) revealed = false
        onVisibleChanged: if (!visible) revealed = false
        onTextChanged: if (!length) revealed = false
        Connections {
            target: win
            function onActiveChanged() { if (!win.active) field.revealed = false }
        }
        Timer {
            interval: 15000
            running: field.revealed
            onTriggered: field.revealed = false
        }
        Flickable {
            id: peek
            visible: field.revealed
            anchors.left: parent.left
            anchors.leftMargin: 16
            anchors.right: parent.right
            anchors.rightMargin: 50
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 7
            height: Math.max(20, field.contentHeight)
            clip: true
            contentWidth: preview.implicitWidth
            contentHeight: height
            contentX: Math.max(0, contentWidth - width)
            boundsBehavior: Flickable.StopAtBounds
            interactive: contentWidth > width
            Accessible.ignored: true
            Text {
                id: preview
                objectName: field.objectName + "Preview"
                textFormat: Text.PlainText
                text: field.revealed ? field.text : ""
                font.family: win.mono
                font.pixelSize: field.font.pixelSize
                color: win.ink
                Accessible.ignored: true
            }
        }
        IconButton {
            objectName: field.objectName + "Eye"
            anchors.right: parent.right
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            ink: field.revealed ? win.accent : win.quiet
            glyph: field.revealed ? "eyeOff" : "eye"
            text: field.revealed ? qsTr("Hide passphrase") : qsTr("Show passphrase")
            onClicked: {
                field.forceActiveFocus()
                field.revealed = field.length > 0 && !field.revealed
            }
        }
    }
    Sheet {
        id: password
        objectName: "password"
        property bool creating: false
        function send() {
            if (!first.length || (creating && !vaultChoice.ready)) return
            if (creating && win.inDesk)
                backend.desk.createVault(deskPage.item.newLabel, deskPage.item.newFolders, first.text, second.text, cipherChoice.currentIndex === 1)
            else backend.submit(creating, first.text, second.text, creating && cipherChoice.currentIndex === 1)
            close()
        }
        onAboutToShow: cipherChoice.currentIndex = 0
        onOpened: first.forceActiveFocus()
        padding: win.height < 660 ? 12 : 22
        onClosed: {
            if (!win.inDesk) workspace.forceActiveFocus()
            else {
                deskPage.item.newLabel = ""
                deskPage.item.newFolders = []
                if (!backend.busy && !backend.mounted) deskPage.item.waiting = []
            }
        }
        onAboutToHide: { first.revealed = false; second.revealed = false; first.clear(); second.clear() }
        contentItem: ColumnLayout {
            LayoutMirroring.enabled: win.rtl
            LayoutMirroring.childrenInherit: true
            spacing: win.height < 660 ? 5 : 10
            Label { Layout.fillWidth: true; font.pixelSize: 21; font.bold: true; wrapMode: Text.Wrap; text: password.creating ? qsTr("Create vault") : qsTr("Unlock vault") }
            Note { text: backend.location; font.pixelSize: 13; maximumLineCount: 3; elide: Text.ElideMiddle }
            ComboBox {
                id: cipherChoice
                objectName: "vaultCipher"
                visible: password.creating
                Layout.fillWidth: true
                Accessible.name: qsTr("Vault encryption")
                model: [qsTr("AES-256-GCM · Recommended"), "XChaCha20-Poly1305"]
            }
            Note {
                visible: password.creating ? cipherChoice.currentIndex === 1 : !!backend.vaultCipher
                text: password.creating ? qsTr("New vault only. Earlier Prokyon builds cannot open this format.")
                                        : qsTr("%1 · Unlocking exposes ordinary files to apps with your permissions.").arg(backend.vaultCipher)
                font.pixelSize: 13
            }
            Note { visible: !password.creating; text: qsTr("Five failed attempts pause unlocking for 15 minutes. A successful unlock resets the counter.") }
            Note { visible: backend.folderVault; text: qsTr("The vault list remembers this folder path on this computer. Existing files are unchanged.") }
            Note {
                visible: password.creating
                text: qsTr("Use at least 15 characters. Choose a unique passphrase and save it separately. There is no password reset.")
            }
            PassphraseChoice {
                id: vaultChoice
                objectName: "vaultPassphrase"
                shell: win
                field: first
                confirmation: second
                creating: password.creating
            }
            Passphrase {
                id: first
                objectName: "first"
                caption: qsTr("Passphrase")
                onAccepted: password.creating ? second.forceActiveFocus() : password.send()
            }
            Passphrase {
                id: second
                objectName: "second"
                visible: password.creating
                caption: qsTr("Repeat passphrase")
                onAccepted: password.send()
            }
            RowLayout {
                Item { Layout.fillWidth: true }
                Action { text: qsTr("Cancel"); flat: true; onClicked: password.close() }
                Action {
                    objectName: "submitVault"
                    text: password.creating ? qsTr("Create vault") : qsTr("Unlock vault")
                    highlighted: true
                    enabled: first.length > 0 && (!password.creating || vaultChoice.ready)
                    onClicked: password.send()
                }
            }
        }
    }
    Sheet {
        id: fileDialog
        objectName: "singleFileDialog"
        readonly property var operation: backend.singleFile
        readonly property bool asking: operation.phase === "prompt"
        readonly property bool postQuantum: operation.level === 4
        readonly property bool recovery: operation.recoveryPrompt
        readonly property bool working: operation.phase === "working"
        readonly property bool streaming: working && postQuantum
        readonly property bool saving: operation.phase === "saving"
        readonly property bool removing: operation.phase === "removing"
        readonly property bool verified: operation.phase === "confirm"
        width: Math.min(560, win.width - 56)
        height: Math.min(implicitHeight, win.height - 32)
        closePolicy: asking || verified ? Popup.CloseOnEscape : Popup.NoAutoClose
        Shortcut {
            sequence: "Ctrl+P"
            autoRepeat: false
            enabled: fileDialog.visible && fileDialog.streaming && pauseFile.enabled
            onActivated: fileDialog.operation.togglePause()
        }
        onAskingChanged: if (!asking) resetInput()
        onRecoveryChanged: {
            // Both secrets use the same sheet. Start the second prompt empty.
            resetInput()
            if (asking && recovery) {
                (fileReview.contentItem as Flickable).contentY = 0
                filePassword.forceActiveFocus()
            }
        }
        function resetInput() {
            filePassword.revealed = false
            fileRepeat.revealed = false
            filePassword.text = ""
            fileRepeat.text = ""
        }
        function submit() {
            if (!asking || !filePassword.length || operation.waitSeconds) return
            if (operation.sealing && !fileChoice.ready) {
                fileRepeat.forceActiveFocus()
                return
            }
            operation.submit(filePassword.text, fileRepeat.text)
        }
        Connections {
            target: backend.singleFile
            function onChanged() {
                const state = backend.lockdown ? "" : backend.singleFile.phase
                if (state && !fileDialog.visible) fileDialog.open()
                else if (!state && fileDialog.visible) fileDialog.close()
                if (state === "confirm") keepReadable.forceActiveFocus(Qt.TabFocusReason)
                if (state === "working" && fileDialog.postQuantum) pauseFile.forceActiveFocus(Qt.TabFocusReason)
            }
        }
        onOpened: if (asking) filePassword.forceActiveFocus()
        onAboutToHide: {
            resetInput()
            if (asking || verified) operation.cancel()
        }
        contentItem: ColumnLayout {
            LayoutMirroring.enabled: win.rtl
            LayoutMirroring.childrenInherit: true
            spacing: win.height < 640 ? 8 : 11
            RowLayout {
                Glyph {
                    name: fileDialog.verified ? "check" : fileDialog.operation.sealing ? "lock" : "unlock"
                    ink: fileDialog.verified ? win.success : win.ink
                    pixels: 22
                }
                Note {
                    color: win.ink
                    font.pixelSize: 21
                    font.weight: Font.DemiBold
                    text: fileDialog.operation.privateRead ? qsTr("Private access")
                        : fileDialog.verified ? qsTr("Encrypted copy verified")
                        : fileDialog.postQuantum && !fileDialog.operation.sealing ? qsTr("Unlock post-quantum file")
                        : fileDialog.asking && fileDialog.recovery ? qsTr("Set a recovery passphrase")
                        : fileDialog.operation.resilient ? qsTr("Resilient · Post-quantum and Ninefold")
                        : fileDialog.operation.watchSetup ? qsTr("Post-quantum Auto-protect")
                        : fileDialog.postQuantum ? qsTr("Post-quantum lock")
                        : fileDialog.operation.level === 3 ? qsTr("With recovery")
                        : fileDialog.operation.level === 2 ? qsTr("Double lock")
                        : fileDialog.operation.sealing ? qsTr("Lock file") : qsTr("Unlock file")
                }
                Label {
                    visible: fileDialog.asking && fileDialog.postQuantum && fileDialog.operation.sealing
                    text: fileDialog.recovery ? qsTr("Step 2 of 2") : qsTr("Step 1 of 2")
                    color: win.quiet
                    font.pixelSize: 13
                }
            }
            Note {
                objectName: "singleFilePath"
                text: fileDialog.operation.path
                font.family: win.mono
                font.pixelSize: 13
                color: win.ink
                wrapMode: Text.NoWrap
                elide: Text.ElideMiddle
            }
            ScrollView {
                id: fileReview
                visible: fileDialog.asking
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                Layout.preferredHeight: fileDescription.implicitHeight
                contentWidth: availableWidth
                clip: true
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ScrollBar.vertical.policy: fileDescription.implicitHeight > height + 1 ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                onVisibleChanged: if (visible) (contentItem as Flickable).contentY = 0
                Note {
                    id: fileDescription
                    objectName: "fileDescription"
                    width: fileReview.availableWidth - 18
                    x: win.rtl ? 18 : 0
                    text: fileDialog.operation.description
                }
            }
            RowLayout {
                visible: fileDialog.asking && fileDialog.postQuantum && fileDialog.operation.sealing
                         && !fileDialog.operation.watchSetup
                Layout.fillWidth: true
                Note {
                    id: touchLabel
                    text: fileDialog.operation.verifiedPair
                        ? qsTr("Connect only your main biometric USB key. Keep a second key ready. Recovery works without either.")
                        : fileDialog.operation.requireTouch
                        ? qsTr("USB key required for the file key. Touch three times per file during setup. Recovery stays separate.")
                        : qsTr("Require a FIDO2 USB key as well as the file passphrase")
                    font.pixelSize: 13
                    color: win.ink
                }
                SlideSwitch {
                    objectName: "requireTouch"
                    shell: win
                    enabled: !fileDialog.recovery
                    checked: fileDialog.operation.requireTouch
                    Accessible.name: touchLabel.text
                    onToggled: fileDialog.operation.requireTouch = checked
                }
            }
            RowLayout {
                visible: fileDialog.asking && fileDialog.operation.requireTouch && fileDialog.operation.canPairKeys
                Layout.fillWidth: true
                Note {
                    id: pairLabel
                    text: qsTr("Verify on two biometric keys · Experimental")
                    font.pixelSize: 13
                }
                SlideSwitch {
                    objectName: "verifiedPair"
                    shell: win
                    enabled: !fileDialog.recovery
                    checked: fileDialog.operation.verifiedPair
                    Accessible.name: pairLabel.text
                    onToggled: fileDialog.operation.verifiedPair = checked
                }
            }
            Note {
                objectName: "fileSpaceWarning"
                visible: fileDialog.asking && fileDialog.operation.lowSpace
                text: qsTr("Low disk space. The encrypted copy may not fit unless the file compresses well.")
                color: win.gold
                font.pixelSize: 13
            }
            PassphraseChoice {
                id: fileChoice
                objectName: "filePassphrase"
                shell: win
                field: filePassword
                confirmation: fileRepeat
                creating: fileDialog.asking && fileDialog.operation.sealing
            }
            Passphrase {
                id: filePassword
                objectName: "filePassword"
                visible: fileDialog.asking
                caption: fileDialog.recovery ? qsTr("Recovery passphrase")
                    : fileDialog.postQuantum && !fileDialog.operation.sealing ? qsTr("Passphrase for the selected key")
                    : qsTr("File passphrase")
                onAccepted: fileDialog.submit()
            }
            Passphrase {
                id: fileRepeat
                objectName: "fileRepeat"
                visible: fileDialog.asking && fileDialog.operation.sealing
                caption: fileDialog.recovery ? qsTr("Repeat recovery passphrase") : qsTr("Repeat file passphrase")
                onAccepted: fileDialog.submit()
            }
            RowLayout {
                visible: fileDialog.streaming
                Layout.fillWidth: true
                Note {
                    objectName: "fileActivity"
                    text: fileDialog.operation.progressText
                    color: win.ink
                    font.weight: Font.DemiBold
                }
                Label {
                    objectName: "filePercent"
                    text: fileDialog.operation.progress >= 0 ? Math.floor(fileDialog.operation.progress * 100) + "%" : ""
                    font.family: win.mono
                    color: win.ink
                }
            }
            ProgressBar {
                objectName: "singleFileProgress"
                visible: fileDialog.working || fileDialog.saving || fileDialog.removing
                indeterminate: visible && (!fileDialog.streaming || fileDialog.operation.progress < 0)
                value: fileDialog.streaming ? Math.max(0, fileDialog.operation.progress) : 0
                Accessible.name: fileDialog.streaming ? fileDialog.operation.progressText : fileDialog.operation.note
                Layout.fillWidth: true
            }
            Note {
                objectName: "fileEta"
                visible: fileDialog.streaming && fileDialog.operation.canPause
                text: fileDialog.operation.paused ? qsTr("Keep Prokyon open to resume.")
                    : fileDialog.operation.timeRemaining || qsTr("Estimating time remaining…")
                font.pixelSize: 13
            }
            Note {
                objectName: "fileLockWarning"
                visible: fileDialog.streaming && fileDialog.operation.canPause
                text: qsTr("Locking your screen or pressing Ctrl+L cancels this task.")
                font.pixelSize: 13
            }
            Note {
                visible: !fileDialog.streaming && !!text
                text: fileDialog.operation.note
                color: fileDialog.operation.failed ? win.danger : win.quiet
            }
            Note {
                visible: fileDialog.verified
                text: qsTr("Prokyon decrypted the new file and compared every byte. Keep the readable original or remove it from this folder?")
            }
            Note {
                visible: fileDialog.verified
                font.pixelSize: 13
                color: win.danger
                text: fileDialog.operation.level === 2
                    ? qsTr("Removal skips Trash. You will need both the vault and file passphrases to read the encrypted copy. Backups and other copies may still exist.")
                    : qsTr("Removal skips Trash. You will need your passphrase to read the .age file. Backups and other copies may still exist.")
            }
            RowLayout {
                visible: fileDialog.asking || fileDialog.working
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                Action {
                    objectName: "cancelFile"
                    enabled: !fileDialog.streaming || fileDialog.operation.canCancel
                    text: qsTr("Cancel")
                    onClicked: fileDialog.operation.cancel()
                    flat: true
                }
                Action {
                    id: pauseFile
                    objectName: "pauseFile"
                    visible: fileDialog.streaming
                    enabled: fileDialog.operation.canPause && !fileDialog.operation.pausePending
                    text: fileDialog.operation.paused ? qsTr("Resume") : qsTr("Pause")
                    highlighted: fileDialog.operation.paused
                    Accessible.description: qsTr("Ctrl+P to pause or resume.")
                    ToolTip.visible: hovered
                    ToolTip.text: Accessible.description
                    onClicked: fileDialog.operation.togglePause()
                }
                Action {
                    objectName: "submitFile"
                    visible: fileDialog.asking
                    highlighted: true
                    enabled: !fileDialog.operation.waitSeconds && !!filePassword.length
                             && (!fileDialog.operation.sealing || fileChoice.ready)
                    text: fileDialog.operation.privateRead ? qsTr("Verify and continue")
                        : fileDialog.operation.level === 3 || (fileDialog.operation.resilient && fileDialog.recovery) ? qsTr("Encrypt, lock vault and back up")
                        : fileDialog.postQuantum && fileDialog.operation.sealing && !fileDialog.recovery ? qsTr("Continue to recovery key")
                        : fileDialog.operation.watchSetup ? qsTr("Start watching")
                        : fileDialog.operation.sealing ? qsTr("Encrypt and verify") : qsTr("Unlock file")
                    onClicked: fileDialog.submit()
                }
            }
            GridLayout {
                visible: fileDialog.verified
                Layout.fillWidth: true
                columns: keepReadable.implicitWidth + removeReadable.implicitWidth + 12 > fileDialog.availableWidth ? 1 : 2
                Action {
                    id: keepReadable
                    objectName: "keepOriginal"
                    Layout.fillWidth: true
                    highlighted: true
                    text: qsTr("Keep both")
                    onClicked: fileDialog.operation.keepBoth()
                }
                Action {
                    id: removeReadable
                    objectName: "removeOriginal"
                    Layout.fillWidth: true
                    text: qsTr("Remove readable original")
                    onClicked: fileDialog.operation.removeOriginal()
                }
            }
        }
    }
    Sheet {
        id: folderDialog
        objectName: "folderDialog"
        onOpened: cancelCopy.forceActiveFocus(Qt.TabFocusReason)
        onAboutToHide: backend.cancelFolder()
        contentItem: ColumnLayout {
            LayoutMirroring.enabled: win.rtl
            LayoutMirroring.childrenInherit: true
            spacing: 12
            Note { text: qsTr("Copy folder with vault encryption only?"); font.pixelSize: 21; font.weight: Font.DemiBold; color: win.ink }
            Note { text: qsTr("From"); font.weight: Font.DemiBold }
            Note { text: backend.folderSource; color: win.ink; maximumLineCount: 3; elide: Text.ElideMiddle }
            Note { text: qsTr("Into vault"); font.weight: Font.DemiBold }
            Note { text: backend.location; color: win.ink; maximumLineCount: 3; elide: Text.ElideMiddle }
            Note { text: qsTr("For post-quantum protection, select files in Workspace. Folder copies include hidden files except vault storage. Keys, links, nested vaults and special files stop the copy.") }
            Note { text: qsTr("Originals stay outside the vault. Nothing will be replaced."); font.weight: Font.DemiBold; color: win.ink }
            RowLayout {
                Item { Layout.fillWidth: true }
                Action { id: cancelCopy; text: qsTr("Cancel"); onClicked: folderDialog.close(); flat: true }
                Action {
                    objectName: "confirmFolder"
                    text: qsTr("Encrypt folder copy")
                    highlighted: true
                    enabled: backend.canBrowse && !!backend.folderSource
                    onClicked: { win.showDrive(); backend.confirmFolder(); folderDialog.close() }
                }
            }
        }
    }
    Sheet {
        id: forgetDialog
        objectName: "forgetDialog"
        property string folderPath: ""
        property string folderId: ""
        property bool failed: false
        onClosed: { folderPath = ""; folderId = "" }
        contentItem: ColumnLayout {
            LayoutMirroring.enabled: win.rtl
            LayoutMirroring.childrenInherit: true
            spacing: 12
            Note { text: qsTr("Remove from list?"); font.pixelSize: 21; font.weight: Font.DemiBold; color: win.ink }
            Note { text: forgetDialog.folderPath; maximumLineCount: 4; elide: Text.ElideMiddle }
            Note { text: qsTr("Only the saved location is removed. The vault and files stay on disk.") }
            Note { visible: forgetDialog.failed; color: win.danger; text: qsTr("Could not remove this location.") }
            RowLayout {
                Item { Layout.fillWidth: true }
                Action { text: qsTr("Cancel"); onClicked: forgetDialog.close(); flat: true }
                Action {
                    objectName: "confirmForget"
                    text: qsTr("Remove from list")
                    onClicked: {
                        if (backend.forgetFolder(forgetDialog.folderId)) forgetDialog.close()
                        else forgetDialog.failed = true
                    }
                }
            }
        }
    }
    Sheet {
        id: driveDialog
        objectName: "driveDialog"
        property string targetId: ""
        property string targetPath: ""
        property string targetStatus: ""
        property string targetRevision: ""
        property bool forgetting: false
        // Keep the review tied to the drive that was selected when the user
        // clicked. A reconnect or new marker needs a fresh confirmation.
        readonly property bool current: !!targetId && !!win.selectedDrive
            && targetId === backend.selectedId && targetPath === win.selectedDrive.path
            && targetStatus === win.driveStatus && targetRevision === backend.driveRevision
        function review(forget: bool) {
            if (win.modalOpen || !win.choosing || !win.selectedDrive
                || !(forget ? backend.canForgetDrive : backend.canPairDrive)) return
            targetId = backend.selectedId
            targetPath = win.selectedDrive.path
            targetStatus = win.driveStatus
            targetRevision = backend.driveRevision
            forgetting = forget
            open()
        }
        onOpened: cancelDrive.forceActiveFocus(Qt.TabFocusReason)
        onClosed: { targetPath = ""; targetId = ""; targetStatus = ""; targetRevision = "" }
        height: Math.min(implicitHeight, win.height - 32)
        contentItem: ColumnLayout {
            LayoutMirroring.enabled: win.rtl
            LayoutMirroring.childrenInherit: true
            spacing: 14
            RowLayout {
                Glyph { name: "drive"; ink: win.ink; pixels: 22 }
                Note {
                    text: driveDialog.forgetting ? qsTr("Forget this drive?") : qsTr("Pair this drive?")
                    font.pixelSize: 21
                    font.weight: Font.DemiBold
                    color: win.ink
                }
            }
            ScrollView {
                id: driveReview
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                Layout.preferredHeight: drivePath.implicitHeight
                contentWidth: availableWidth
                clip: true
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                onVisibleChanged: if (visible) (contentItem as Flickable).contentY = 0
                Note {
                    id: drivePath
                    objectName: "driveTarget"
                    width: driveReview.availableWidth - 18
                    text: driveDialog.targetPath
                    font.family: win.mono
                    font.pixelSize: 13
                    color: win.ink
                }
            }
            Note {
                text: driveDialog.forgetting
                    ? qsTr("This PC will forget the pairing. Your files, vault and the .prokyon-drive ID stay on the drive.")
                    : driveDialog.targetStatus === "unfamiliar"
                    ? qsTr("Prokyon will remember the existing .prokyon-drive ID on this PC. Nothing will be written to the drive.")
                    : qsTr("Prokyon will save a random ID in a hidden .prokyon-drive file and remember this drive on this PC.")
            }
            Note {
                visible: !driveDialog.forgetting
                text: qsTr("The ID can be copied. It can’t unlock a vault. Pairing won’t format the drive or encrypt your files.")
            }
            Note {
                visible: driveDialog.opened && !backend.driveWorking && (backend.driveChecking || !driveDialog.current)
                text: backend.driveChecking ? qsTr("Checking drive…")
                    : qsTr("The drive changed. Close this window and check the drive again.")
                color: win.gold
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                Action {
                    id: cancelDrive
                    objectName: "cancelDrive"
                    text: qsTr("Cancel")
                    flat: true
                    onClicked: driveDialog.close()
                }
                Action {
                    objectName: "confirmDrive"
                    text: driveDialog.forgetting ? qsTr("Forget drive") : qsTr("Pair drive")
                    enabled: driveDialog.current && win.choosing
                        && (driveDialog.forgetting ? backend.canForgetDrive : backend.canPairDrive)
                    highlighted: true
                    onClicked: {
                        if (!enabled) return
                        if (driveDialog.forgetting)
                            backend.forgetDrive(driveDialog.targetId, driveDialog.targetRevision)
                        else
                            backend.pairDrive(driveDialog.targetId, driveDialog.targetStatus, driveDialog.targetRevision)
                        driveDialog.close()
                    }
                }
            }
        }
    }
    Sheet {
        id: copyDialog
        objectName: "copyDialog"
        property bool restoring: false
        property string backup
        contentItem: ColumnLayout {
            LayoutMirroring.enabled: win.rtl
            LayoutMirroring.childrenInherit: true
            spacing: 12
            Note { text: copyDialog.restoring ? qsTr("Restore the latest backup into a new desktop vault?") : qsTr("Copy the locked desktop vault to a new encrypted backup on this drive?") }
            Note { text: copyDialog.restoring ? copyDialog.backup : backend.label }
            Note { text: qsTr("No files will be replaced. Links or special files stop the entire copy.") }
            RowLayout {
                Item { Layout.fillWidth: true }
                Action { text: qsTr("Cancel"); onClicked: copyDialog.close(); flat: true }
                Action { text: qsTr("Continue"); highlighted: true; onClicked: { backend.transfer(copyDialog.restoring, copyDialog.backup); copyDialog.close() } }
            }
        }
    }
    Sheet {
        id: sendDialog
        objectName: "sendDialog"
        contentItem: ColumnLayout {
            LayoutMirroring.enabled: win.rtl
            LayoutMirroring.childrenInherit: true
            spacing: 12
            Label { text: qsTr("Send an encrypted job?"); font.bold: true; font.pixelSize: 20; wrapMode: Text.Wrap; Layout.fillWidth: true }
            Note { text: host.text.trim() + (panel.gpu ? " / GPU" : " / CPU"); color: win.gold }
            Note { text: win.job.file }
            Note { text: qsTr("The worker receives encrypted numbers and the model size. Stopping cannot recall data already sent.") }
            RowLayout {
                Item { Layout.fillWidth: true }
                Action { text: qsTr("Cancel"); onClicked: sendDialog.close() }
                Action {
                    text: qsTr("Send encrypted job")
                    highlighted: true
                    onClicked: {
                        sendDialog.close()
                        win.job.run(panel.gpu, true, host.text)
                    }
                }
            }
        }
    }
    Sheet {
        id: help
        Shortcut { sequence: "F1"; enabled: help.visible; onActivated: help.close() }
        objectName: "help"
        height: Math.min(win.height - 32, helpBody.implicitHeight + helpTitle.implicitHeight + helpFooter.implicitHeight + 68)
        contentItem: ColumnLayout {
            spacing: 10
            LayoutMirroring.enabled: win.rtl
            LayoutMirroring.childrenInherit: true
            Label { id: helpTitle; text: qsTr("Help and keys"); font.pixelSize: 21; font.weight: Font.DemiBold }
            ScrollView {
                id: helpScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                contentWidth: availableWidth
                clip: true
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ColumnLayout {
                    id: helpBody
                    width: helpScroll.availableWidth - 14
                    spacing: 4
                    Note {
                        visible: win.computing
                        text: qsTr("For Ninefold, choose Selection, open a .prokyon job and turn on recovery. This protects the current calculation in memory.")
                    }
                    Note { text: qsTr("A vault hides file names and contents when locked. Unlock it to read or edit your files.") }
                    Note { text: qsTr("Double lock adds a separate .age passphrase to vault encryption. In Workspace, choose Unlock file to read text privately or export a readable copy.") }
                    Note {
                        visible: backend.singleFile.pqAvailable
                        text: qsTr("Each .pqk has separate file and recovery keys. Originals stay readable. If prompted, touch your USB key or verify on either enrolled key. Keep the recovery key offline. Recovery needs only that key and its passphrase.")
                    }
                    Note { text: qsTr("Compute uses FHE to calculate with encrypted numbers. Leave it off if you only want to store files.") }
                    Note { text: qsTr("Open one vault at a time. Use copies until you have tested unlock and recovery. Lock before ejecting a drive.") }
                    Note { text: desktop.trayAvailable ? qsTr("Click the tray icon to show this window. Middle-click to lock.") : qsTr("Tray unavailable. Keep the window open while using the vault.") }
                    Repeater {
                        model: [
                            ["Ctrl+1", qsTr("Workspace")], ["Ctrl+N", qsTr("New file")],
                            ["Ctrl+Shift+N", qsTr("New folder")], ["Ctrl+S", qsTr("Save in vault")],
                            ["Space", qsTr("Highlighted action")], ["Ctrl+L", qsTr("Lock vault")],
                            ["Ctrl+Shift+L", qsTr("Emergency lockdown")],
                            ["Ctrl+E", qsTr("Encrypt a copy")], ["Ctrl+O", qsTr("Open in file manager")], ["Ctrl+R", qsTr("Refresh view")],
                            ["Ctrl+B", qsTr("Toggle sidebar")], ["Ctrl+,", qsTr("Settings")],
                            ["Ctrl+P", qsTr("Pause or resume a post-quantum file")],
                            ["Ctrl+I", qsTr("Switch Drive and Compute")], ["F1", qsTr("Toggle help")], ["Ctrl+Q / W", qsTr("Lock and quit")]
                        ]
                        delegate: RowLayout {
                            required property var modelData
                            Label { Layout.preferredWidth: 80; color: win.accent; font.bold: true; text: modelData[0] }
                            Note { text: modelData[1] }
                        }
                    }
                }
            }
            RowLayout {
                id: helpFooter
                Action { text: qsTr("Close"); onClicked: help.close() }
            }
        }
    }
}
