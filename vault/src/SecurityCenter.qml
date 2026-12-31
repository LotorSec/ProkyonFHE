pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: panel
    objectName: "securityCenter"
    required property var shell
    required property string vaultName
    signal showShield()
    signal showSharing()
    signal showWatch()

    readonly property var desk: backend.desk
    readonly property var backup: backend.protection
    readonly property var watcher: desk.inbox
    readonly property color blue: shell.dark ? "#90c6ff" : "#205f99"
    readonly property color line: shell.dark ? "#353940" : "#d9dfe6"
    readonly property color surface: shell.dark ? "#1a1c1f" : "#f5f6f8"
    readonly property bool localReady: visible && desk.local.hasFolder && !desk.local.busy && !desk.local.inVault
    readonly property bool vaultReady: visible && backend.canBrowse && desk.vault.hasFolder && !desk.vault.busy && desk.vault.inVault
    readonly property var outside: localReady ? desk.local.rows.filter(r => !!r.stamp && r.status === "outside") : []
    readonly property var inside: vaultReady ? desk.vault.rows.filter(r => !!r.stamp && r.status === "inside") : []
    readonly property bool compared: vaultReady && localReady && outside.some(r =>
        ["same", "different", "unknown", "missing"].includes(desk.matches[r.name]))
    readonly property var identical: compared ? outside.filter(r => desk.matches[r.name] === "same") : []
    readonly property var versions: visible && !backup.listing ? backup.history.filter(v => v.selectedVault) : []
    readonly property var drives: visible ? backend.vaults.filter(v => !!v.driveStatus) : []
    readonly property bool idle: !backend.busy && !backend.compute.busy
    property string nextPage: ""

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(720, (parent ? parent.width : 752) - 32)
    height: Math.min(740, (parent ? parent.height : 772) - 32)
    padding: width < 660 ? 16 : 22
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    exit: Transition {}
    background: Rectangle { color: panel.shell.canvas; radius: 12; border.color: panel.line }
    Overlay.modal: Rectangle { color: "#75000000" }

    function visit(destination: string) {
        nextPage = destination
        close()
    }
    function dismiss() {
        nextPage = ""
        close()
    }
    onAboutToShow: {
        nextPage = ""
        scroll.contentY = 0
        backup.refresh()
    }
    // Navigation requires the workspace to have released its modal focus.
    onClosed: {
        const destination = nextPage
        nextPage = ""
        if (!idle) return
        switch (destination) {
        case "shield": showShield(); break
        case "sharing": showSharing(); break
        case "watch": showWatch(); break
        case "drive": shell.showDrive(); break
        case "recovery": shell.showAuxiliary("protection"); break
        case "compare": desk.compare(); break
        }
    }
    Connections {
        target: backend
        function onClearFields() { panel.dismiss() }
        function onAccessEnding() { panel.dismiss() }
    }
    Shortcut {
        sequence: "Ctrl+L"; context: Qt.ApplicationShortcut
        enabled: panel.visible; onActivated: backend.autoLock()
    }

    component Copy: Label {
        color: panel.shell.ink
        font.pixelSize: 14
        textFormat: Text.PlainText
        Layout.minimumWidth: 0
        elide: Text.ElideRight
    }
    component Note: Copy {
        Layout.fillWidth: true
        color: panel.shell.quiet
        font.pixelSize: 13
        wrapMode: Text.Wrap
        elide: Text.ElideNone
    }
    component Rule: Rectangle {
        implicitHeight: 1; Layout.fillWidth: true; color: panel.line
    }
    component Action: AbstractButton {
        id: control
        property bool primary: false
        property string iconName: ""
        implicitWidth: contentItem.implicitWidth + 22
        implicitHeight: 36
        leftPadding: 11; rightPadding: 11
        opacity: enabled ? 1 : 0.48
        hoverEnabled: true
        Accessible.name: text
        background: Rectangle {
            radius: 6
            color: control.primary ? (control.hovered || control.down ? "#184e82" : "#205f99")
                 : control.hovered || control.down ? Qt.alpha(panel.blue, 0.1) : panel.shell.canvas
            border.color: control.visualFocus ? panel.blue : control.primary ? "transparent" : panel.line
            border.width: control.visualFocus ? 2 : 1
        }
        contentItem: RowLayout {
            spacing: 7
            Glyph {
                name: control.iconName; pixels: 16; visible: !!name
                ink: control.primary ? "white" : panel.blue
            }
            Copy {
                text: control.text; color: control.primary ? "white" : panel.blue
                font.pixelSize: 13; font.weight: Font.DemiBold
            }
        }
    }
    component Metric: ColumnLayout {
        id: metric
        required property string value
        required property string caption
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        spacing: 2
        Copy { text: metric.value; font.pixelSize: 23; font.weight: Font.DemiBold }
        Copy { text: metric.caption; color: panel.shell.quiet; font.pixelSize: 13; Layout.fillWidth: true }
    }
    component Detail: RowLayout {
        id: detail
        required property string title
        required property string hint
        required property string glyph
        property color tone: panel.shell.quiet
        Layout.fillWidth: true
        spacing: 12
        Glyph { name: detail.glyph; ink: panel.blue; pixels: 19; Layout.alignment: Qt.AlignTop }
        ColumnLayout {
            spacing: 3
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Copy { text: detail.title; Layout.fillWidth: true; font.weight: Font.DemiBold }
            Note { text: detail.hint; color: detail.tone; visible: !!text }
        }
    }

    contentItem: ColumnLayout {
        LayoutMirroring.enabled: panel.shell.rtl
        LayoutMirroring.childrenInherit: true
        spacing: 13
        RowLayout {
            spacing: 10
            Glyph { name: "shield"; pixels: 24; ink: panel.blue }
            Copy { text: qsTr("Security center"); font.pixelSize: 21; font.weight: Font.DemiBold }
            Copy { text: panel.vaultName; Layout.fillWidth: true; elide: Text.ElideMiddle; horizontalAlignment: Text.AlignRight }
            Rectangle { implicitWidth: 8; implicitHeight: 8; radius: 4; color: panel.shell.vaultTone(backend.statusKey) }
            Copy { text: panel.shell.vaultText(backend.statusKey); color: panel.shell.vaultTone(backend.statusKey) }
            IconButton { glyph: "close"; text: qsTr("Close"); ink: panel.shell.quiet; onClicked: panel.dismiss() }
        }
        Flickable {
            id: scroll
            Layout.fillWidth: true; Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: summary.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            ColumnLayout {
                id: summary
                width: scroll.width - 12
                spacing: 14
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: counts.implicitHeight + 26
                    color: panel.surface; radius: 8; border.color: panel.line
                    RowLayout {
                        id: counts
                        anchors.fill: parent; anchors.margins: 13; spacing: 15
                        Metric {
                            objectName: "securityInside"
                            caption: qsTr("In vault"); value: panel.vaultReady ? String(panel.inside.length) : "—"
                        }
                        Metric {
                            objectName: "securityOutside"
                            caption: qsTr("Outside vault"); value: panel.localReady ? String(panel.outside.length) : "—"
                        }
                        Metric {
                            objectName: "securityMatching"
                            caption: qsTr("Identical copies"); value: panel.compared ? String(panel.identical.length) : "—"
                        }
                    }
                }
                RowLayout {
                    spacing: 12
                    Note {
                        text: qsTr("Listed files in the two current folders only. Hidden, omitted and nested files are excluded.")
                            + " " + (!panel.vaultReady || !panel.localReady ? qsTr("Open both folders to compare.")
                                : panel.compared ? qsTr("Matches reflect the last comparison.")
                                : qsTr("Compare same-name files by content."))
                    }
                    Action {
                        objectName: "securityCompare"
                        text: qsTr("Compare folders"); iconName: "refresh"
                        enabled: panel.idle && panel.localReady && panel.vaultReady
                        onClicked: panel.visit("compare")
                    }
                }
                Note {
                    visible: panel.identical.length > 0
                    color: panel.shell.gold
                    text: qsTr("Matching copies outside the vault remain accessible after locking.")
                }
                Rule {}
                Detail {
                    glyph: "folder"; title: qsTr("Auto-protect")
                    hint: panel.watcher.active ? panel.watcher.ready
                        ? qsTr("Paused during review · %1 verified · %2 to check").arg(panel.watcher.verified).arg(panel.watcher.skipped)
                        : qsTr("Checking the starting folder…")
                        : qsTr("Off. Copy new files into the unlocked vault and keep the originals.")
                    Action {
                        objectName: "securityWatch"
                        text: panel.watcher.active ? qsTr("Manage") : qsTr("Set up")
                        enabled: panel.idle; onClicked: panel.visit("watch")
                    }
                }
                Detail {
                    glyph: "archive"; title: qsTr("Backups and recovery")
                    hint: !backend.exists ? qsTr("Select an existing vault to check its backups.")
                         : panel.backup.listing ? qsTr("Checking available backups…")
                         : qsTr("%1 available · %2 on external drives").arg(panel.versions.length)
                             .arg(panel.versions.filter(v => v.external).length)
                            + (panel.backup.checkedVersion ? "" : "\n" + qsTr("No recovery test confirmed here this session."))
                    Action {
                        objectName: "securityRecovery"
                        text: panel.backup.backupPending ? qsTr("Finish backup") : qsTr("Recovery assistant"); enabled: panel.idle
                        onClicked: panel.visit("recovery")
                    }
                }
                Note {
                    objectName: "securityRecoveryTest"
                    visible: !!panel.backup.checkedVersion
                    text: qsTr("Signed backup restored on this PC at %1.").arg(panel.backup.checkedAt)
                        + " " + (panel.backup.checkedUnlock ? qsTr("Restored vault unlocked.") : qsTr("Unlock unconfirmed."))
                        + " " + (panel.backup.checkedDocument
                            ? qsTr("One document verified with its independent recovery key.")
                            : qsTr("Document recovery unconfirmed."))
                        + "\n" + qsTr("Version %1").arg(panel.backup.checkedVersion)
                }
                Note {
                    visible: panel.backup.backupPending
                    color: panel.shell.gold
                    text: qsTr("Backup pending. Choose Finish backup in Protection.")
                }
                Note {
                    visible: backend.exists
                    text: !panel.backup.policyKnown ? qsTr("Backup settings unavailable.")
                        : [panel.backup.automatic ? qsTr("Automatic backups on") : qsTr("Automatic backups off"),
                           panel.backup.enrolled ? qsTr("Backup drive approved") : qsTr("No approved backup drive"),
                           !panel.backup.enabled ? qsTr("Write guard off") : backend.mounted ? qsTr("Write guard paused while open")
                             : panel.backup.guarded ? qsTr("Write guard active") : qsTr("Write guard unconfirmed")].join("  ·  ")
                }
                Note { text: panel.backup.externalStatus; visible: !!text }
                Rule {}
                Detail {
                    glyph: "drive"; title: qsTr("Drive recognition")
                    hint: panel.drives.length ? qsTr("Pairing identifies a drive. Only files inside the vault get vault protection.")
                                              : qsTr("No external drives listed.")
                    Action {
                        objectName: "securityDrives"
                        text: qsTr("Manage drives"); enabled: panel.idle
                        onClicked: panel.visit("drive")
                    }
                }
                Repeater {
                    model: panel.drives
                    delegate: RowLayout {
                        id: drive
                        required property var modelData
                        Layout.fillWidth: true; Layout.leftMargin: 31; spacing: 12
                        Copy { Layout.fillWidth: true; text: drive.modelData.name || drive.modelData.label || qsTr("External drive") }
                        Copy { text: panel.shell.driveText(drive.modelData.driveStatus); color: panel.shell.driveTone(drive.modelData.driveStatus) }
                        Copy { text: panel.shell.vaultText(drive.modelData.status); color: panel.shell.vaultTone(drive.modelData.status) }
                    }
                }
                Rule {}
                Detail {
                    glyph: "terminal"; title: qsTr("Terminal access")
                    hint: backend.terminalAccess.label ? qsTr("Approved · %1").arg(backend.terminalAccess.label)
                        : backend.terminalNotice || qsTr("No approved terminal.")
                    Action {
                        objectName: "securityRevoke"
                        visible: !!backend.terminalAccess.label
                        text: qsTr("Disconnect")
                        onClicked: backend.terminalAccess.revoke()
                    }
                }
                Detail {
                    glyph: "shield"; title: qsTr("Prokyon Shield")
                    hint: qsTr("Grant one tool temporary read access to one file.")
                    Action {
                        objectName: "securityShield"
                        text: qsTr("Open Shield"); enabled: panel.idle
                        onClicked: panel.visit("shield")
                    }
                }
                Detail {
                    glyph: "share"; title: qsTr("Encrypted sharing")
                    hint: qsTr("Create a package for a recipient or open one sent to you.")
                    Action {
                        objectName: "securitySharing"
                        text: qsTr("Open sharing"); enabled: panel.idle
                        onClicked: panel.visit("sharing")
                    }
                }
            }
        }
        Rule {}
        RowLayout {
            spacing: 12
            Note { text: qsTr("Ends temporary access, discards unsaved edits and blocks new requests until you resume.") }
            Copy { color: panel.shell.quiet; font.pixelSize: 13; text: "Ctrl+Shift+L" }
            Action {
                objectName: "securityLockAll"
                primary: true; iconName: "lock"; text: qsTr("Emergency lockdown")
                onClicked: backend.emergencyLock()
            }
        }
    }
}
