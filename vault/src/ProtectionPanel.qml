import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: panel
    objectName: "protectionPanel"
    required property var shell
    readonly property var protection: backend.protection
    readonly property bool guideOpen: recoveryGuide.visible
    readonly property bool moved: protection.previousLocations.length > 0
    property bool historyAction: false
    function closeGuide() { recoveryGuide.close() }
    onVisibleChanged: if (!visible) { closeGuide(); historyAction = false }
    RecoveryGuide { id: recoveryGuide; shell: panel.shell }
    readonly property bool compact: width < 540
    readonly property bool idle: !backend.busy && !protection.busy
    readonly property bool canRecover: idle && backend.known && !backend.mounted
    readonly property bool hasPolicy: backend.exists && backend.known && protection.policyKnown
        && (!backend.mounted || backend.canBrowse)
    readonly property bool canSave: canRecover && hasPolicy && !moved
    // Rescan only when the selected vault or mounted destinations change.
    // Protection.changed also drives backend.changed, so compare identities.
    readonly property string historySource: visible ? JSON.stringify([
        backend.selectedId, backend.location, shell.vault.key, backend.drives.map(d => d.id)
    ]) : ""
    function scanHistory() {
        if (visible && idle) protection.refresh()
    }
    onHistorySourceChanged: if (visible) Qt.callLater(scanHistory)
    readonly property var targets: backend.drives.filter(d => d.writable && d.id !== backend.selectedId
                                                        && !backend.location.startsWith(d.path + "/"))
    Layout.minimumWidth: 0
    spacing: compact ? 12 : 16

    onIdleChanged: if (visible && idle) Qt.callLater(() => {
        if (!protection.listing) scanHistory()
    })

    component Note: Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        lineHeight: 1.12
        color: panel.shell.quiet
        font.pixelSize: panel.compact ? 13 : 14
    }
    component Heading: Note {
        color: panel.shell.ink
        font.pixelSize: 16
        font.weight: Font.DemiBold
    }
    component Fact: ColumnLayout {
        id: fact
        required property string caption
        required property string value
        required property string keyName
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Layout.minimumWidth: 0
        spacing: 4
        Note { text: fact.caption; font.pixelSize: 12 }
        Heading {
            objectName: fact.keyName
            text: fact.value
            font.pixelSize: panel.compact ? 13 : 15
        }
    }
    component Divider: Rectangle {
        Layout.fillWidth: true
        implicitHeight: 1
        color: panel.shell.outline
    }
    component Card: Rectangle {
        default property alias contents: body.data
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        implicitHeight: body.implicitHeight + 2 * body.anchors.margins
        radius: 16
        color: panel.shell.surface
        border.color: panel.shell.outline
        ColumnLayout {
            id: body
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.margins: panel.compact ? 13 : 18
            spacing: panel.compact ? 11 : 14
        }
    }
    component Action: AbstractButton {
        id: action
        property bool primary: false
        implicitHeight: Math.max(panel.compact ? 36 : 40, contentItem.implicitHeight + 12)
        implicitWidth: contentItem.implicitWidth + 28
        Layout.minimumWidth: 0
        horizontalPadding: 14
        focusPolicy: Qt.TabFocus
        hoverEnabled: true
        Accessible.name: text
        background: Rectangle {
            color: action.primary && action.enabled ? panel.shell.accent : panel.shell.canvas
            radius: 10
            border.width: action.visualFocus ? 2 : 1
            border.color: action.visualFocus ? panel.shell.ink
                : action.primary && action.enabled ? panel.shell.accent : panel.shell.outline
            Rectangle {
                anchors.fill: parent
                radius: parent.radius
                color: action.primary ? panel.shell.buttonInk : panel.shell.ink
                opacity: action.down ? 0.16 : action.hovered && action.enabled ? 0.08 : 0
            }
        }
        contentItem: Label {
            text: action.text
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font.pixelSize: 14
            font.weight: Font.DemiBold
            color: !action.enabled ? panel.shell.quiet : action.primary ? panel.shell.buttonInk : panel.shell.ink
        }
    }
    // Limit the number of controls in the outer scrolling page, including for long histories.
    component Pager: RowLayout {
        id: pager
        required property var entries
        property int page: 0
        readonly property int pages: Math.ceil(entries.length / 4)
        readonly property var rows: entries.slice(page * 4, page * 4 + 4)
        onEntriesChanged: page = 0
        visible: pages > 1
        Layout.alignment: Qt.AlignHCenter
        IconButton {
            glyph: "back"
            reflect: panel.shell.rtl
            ink: panel.shell.quiet
            text: qsTr("Previous page")
            enabled: pager.page > 0
            onClicked: --pager.page
        }
        Label {
            text: qsTr("%1 of %2").arg(pager.page + 1).arg(pager.pages)
            color: panel.shell.quiet
        }
        IconButton {
            glyph: "back"
            reflect: !panel.shell.rtl
            ink: panel.shell.quiet
            text: qsTr("Next page")
            enabled: pager.page + 1 < pager.pages
            onClicked: ++pager.page
        }
    }

    GridLayout {
        Layout.fillWidth: true
        columns: panel.compact ? 1 : 2
        columnSpacing: 16
        rowSpacing: 10
        ColumnLayout {
            Layout.minimumWidth: 0
            Layout.fillWidth: true
            spacing: 4
            Heading {
                objectName: "protectionVault"
                horizontalAlignment: Text.AlignLeft
                text: backend.exists ? (panel.shell.vault.name || backend.label) : qsTr("Recover a vault")
                font.pixelSize: panel.compact ? 21 : 25
                wrapMode: Text.NoWrap
                elide: Text.ElideMiddle
            }
            Note {
                visible: backend.exists
                text: backend.location
                horizontalAlignment: Text.AlignLeft
                font.pixelSize: 13
                wrapMode: Text.NoWrap
                elide: Text.ElideMiddle
            }
            Note {
                visible: !backend.exists
                text: qsTr("Choose a vault in Drive to set up protection. You can restore a backup here even if the original is missing.")
            }
        }
        Action {
            objectName: "protectionSnapshot"
            visible: backend.exists
            Layout.fillWidth: panel.compact
            text: qsTr("Take snapshot")
            enabled: panel.canSave
            primary: true
            onClicked: panel.protection.snapshot()
        }
        Action {
            objectName: "protectionShowDrive"
            visible: !backend.exists
            Layout.fillWidth: panel.compact
            text: qsTr("Show in Drive")
            enabled: panel.idle
            onClicked: panel.shell.showDrive()
        }
    }

    Card {
        visible: panel.moved
        Heading { text: qsTr("Did you move this vault?") }
        Note {
            text: qsTr("Only transfer a plan if the original folder is gone. If the old drive is disconnected or this is a restored copy, keep the settings separate. No changes are made until you choose.")
        }
        Repeater {
            model: panel.protection.previousLocations
            delegate: ColumnLayout {
                required property string modelData
                Layout.fillWidth: true
                Note { text: modelData; color: panel.shell.ink }
                Note { text: panel.protection.planSummary(modelData) }
                Action {
                    objectName: "protectionReconnect"
                    text: qsTr("Move this plan here")
                    enabled: panel.canRecover
                    onClicked: panel.protection.reconnect(modelData)
                }
            }
        }
        Action {
            objectName: "protectionSeparate"
            enabled: panel.canRecover
            text: qsTr("Keep this copy separate")
            onClicked: panel.protection.keepSeparate()
        }
    }
    Card {
        visible: panel.protection.backupPending
        Heading { text: qsTr("Encrypted copy saved. Backup pending.") }
        Note { text: qsTr("Close open documents and lock the vault. Finish backup checks the original encrypted version again. If the vault changed, review it before taking a new snapshot. The readable original was kept.") }
        GridLayout {
            columns: panel.compact ? 1 : 2
            Action {
                objectName: "protectionFinish"
                enabled: panel.canSave
                primary: true
                text: qsTr("Finish backup")
                onClicked: panel.protection.finishBackup()
            }
            Action {
                enabled: panel.canSave
                text: qsTr("Dismiss reminder only")
                onClicked: panel.protection.dismissPending()
            }
        }
    }
    Card {
        objectName: "recoveryReadiness"
        visible: !!panel.protection.checkedVersion
        Heading { text: qsTr("Recovery test on this PC") }
        Note { text: qsTr("Version %1").arg(panel.protection.checkedVersion) }
        Note {
            objectName: "recoveryBackupResult"
            color: panel.shell.success
            text: qsTr("1. Signed backup restored at %1").arg(panel.protection.checkedAt)
        }
        Note {
            objectName: "recoveryUnlockResult"
            color: panel.protection.checkedUnlock ? panel.shell.success : panel.shell.ink
            text: panel.protection.checkedUnlock ? qsTr("2. Restored vault unlocked")
                : panel.protection.checkingRestore ? qsTr("2. Verifying the unlocked copy…")
                : qsTr("2. Restored vault unlock unconfirmed")
        }
        Note {
            objectName: "recoveryDocumentResult"
            color: panel.protection.checkedDocument ? panel.shell.success : panel.shell.ink
            text: panel.protection.checkedDocument ? qsTr("3. One document verified with its independent recovery key")
                : panel.protection.checkingRestore && panel.protection.checkedUnlock
                    ? qsTr("3. Checking the document against this backup…")
                    : qsTr("3. Document recovery unconfirmed")
        }
        Note {
            text: panel.protection.checkedDocument
                ? qsTr("Only the document you checked is covered. No readable copy was exported. These results last for this session.")
                : backend.mounted && !!panel.protection.restored
                    ? qsTr("Lock the original vault first, then open the restored copy.")
                : !backend.mounted
                    ? qsTr("Unlock the restored copy with the original vault passphrase. Leave its contents unchanged.")
                : !backend.singleFile.pqAvailable
                    ? qsTr("This installation cannot check .pqk recovery. Document recovery remains unconfirmed.")
                    : qsTr("In the workspace, select a .pqk and choose Check recovery. You need its separate .recovery.pqkey and matching passphrase. Without them this step stays unconfirmed. No readable copy is exported.")
        }
        Action {
            objectName: "recoveryContinue"
            visible: !panel.protection.checkedDocument && (!backend.mounted || backend.singleFile.pqAvailable)
            enabled: panel.canRecover || (!panel.protection.restored && backend.canBrowse)
            Layout.fillWidth: panel.compact
            text: panel.protection.restored ? qsTr("Open restored vault")
                : backend.mounted ? qsTr("Go to workspace") : qsTr("Show in Drive")
            onClicked: {
                if (panel.protection.restored && !panel.protection.openRestored()) return
                if (backend.mounted) panel.shell.showAuxiliary("workspace")
                else panel.shell.showDrive()
            }
        }
    }
    Card {
        id: assistant
        objectName: "recoveryAssistant"
        visible: panel.hasPolicy && !panel.moved && !panel.protection.backupPending
        readonly property var latest: panel.protection.history.find(v => v.selectedVault)
        readonly property bool tested: !!latest && panel.protection.checkedVersion === latest.id
        RowLayout {
            Glyph { name: "key"; ink: panel.shell.quiet }
            Heading { text: qsTr("Recovery assistant") }
            Action {
                objectName: "showRecoverySteps"
                text: details.visible ? qsTr("Hide steps") : qsTr("Show steps")
                onClicked: details.visible = !details.visible
            }
        }
        Note {
            text: panel.protection.listing ? qsTr("Reading backup history…")
                : assistant.tested ? qsTr("The recovery test above covers the latest listed version.")
                : assistant.latest ? qsTr("Latest listed version saved %1. Test it with your separate recovery file.").arg(assistant.latest.when)
                : qsTr("No backup listed for this vault. Lock it, save your recovery materials and take a snapshot.")
        }
        ColumnLayout {
            id: details
            visible: false
            Layout.fillWidth: true
            spacing: 10
            Note {
                text: panel.protection.ninefold
                    ? qsTr("1. Keep the private Ninefold recovery file offline and separate from the backup. Keep the vault passphrase. Each .pqk recovery check also needs its .recovery.pqkey and matching passphrase.")
                    : qsTr("1. Save a verification key separately for Standard backups. Keep your vault passphrase. Ninefold setup below creates a separate private recovery file.")
            }
            Action {
                visible: !panel.protection.ninefold
                text: qsTr("Save verification key")
                enabled: panel.canSave
                onClicked: panel.protection.exportVerification()
            }
            Note { text: qsTr("2. Take a snapshot. Keep a backup on a separate drive and disconnect it after verification.") }
            Action { text: qsTr("Take snapshot"); enabled: panel.canSave; onClicked: panel.protection.snapshot() }
            Note {
                text: qsTr("3. Choose the saved key for this version and a private destination. Unlock the new vault, then select a .pqk and use Check recovery with its independent recovery key. Your original stays in place.")
            }
            Action {
                objectName: "testLatestVersion"
                text: assistant.latest?.ninefold ? qsTr("Test latest Ninefold backup") : qsTr("Test latest Standard backup")
                enabled: panel.canSave && !!assistant.latest && !panel.protection.listing
                onClicked: panel.protection.checkRecovery(assistant.latest.id)
            }
        }
    }

    Card {
        objectName: "protectionSummary"
        visible: panel.hasPolicy && !panel.moved
        RowLayout {
            Layout.fillWidth: true
            spacing: panel.compact ? 9 : 16
            Fact {
                keyName: "protectionEncryption"
                caption: qsTr("File encryption")
                value: backend.vaultCipher || qsTr("Unknown")
            }
            Rectangle { implicitWidth: 1; Layout.fillHeight: true; color: panel.shell.outline }
            Fact {
                keyName: "protectionFormat"
                caption: qsTr("New snapshots")
                value: panel.protection.ninefold ? qsTr("Ninefold") : qsTr("Standard")
            }
            Rectangle { implicitWidth: 1; Layout.fillHeight: true; color: panel.shell.outline }
            Fact {
                keyName: "protectionDrive"
                caption: qsTr("Backup drive")
                value: panel.protection.enrolled ? qsTr("Approved") : qsTr("Not set up")
            }
        }
    }

    RowLayout {
        visible: backend.exists || backend.mounted || !backend.known
        spacing: 10
        Glyph { name: "clock"; ink: panel.shell.quiet; pixels: 17 }
        Note {
            text: !backend.known ? qsTr("Check the vault status in Drive before continuing.")
                : backend.mounted ? qsTr("Close open files and press Ctrl+L to lock the vault before backing up or restoring.")
                : qsTr("Locks after 15 minutes of vault inactivity. Open files can delay locking.")
        }
    }

    Note {
        objectName: "protectionNote"
        visible: text.length > 0
        text: panel.protection.note
        color: panel.protection.failed ? panel.shell.danger : panel.shell.ink
        font.weight: Font.Medium
    }

    Card {
        visible: panel.hasPolicy
        RowLayout {
            spacing: 12
            Glyph { name: "lock"; ink: panel.shell.quiet; Layout.alignment: Qt.AlignTop }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 4
                Heading { id: guardTitle; text: qsTr("Deletion guard") }
                Note {
                    text: qsTr("While locked, Linux read-only permissions block ordinary edits and deletions. The owner or an administrator can change them.")
                }
                Note {
                    objectName: "protectionGuardStatus"
                    color: !panel.protection.enabled ? panel.shell.quiet
                        : panel.protection.guarded ? panel.shell.success : panel.shell.gold
                    text: !panel.protection.enabled ? qsTr("Turning this on sets documents to owner-only access.")
                        : backend.mounted ? qsTr("Paused while unlocked. Turning off the guard leaves documents accessible only to the owner.")
                        : panel.protection.guarded ? qsTr("Active. Unlock with your passphrase to turn it off.")
                        : qsTr("Guard not confirmed. Unlock with your passphrase to turn it off.")
                }
            }
            SlideSwitch {
                objectName: "protectionGuard"
                shell: panel.shell
                Layout.alignment: Qt.AlignTop
                checked: panel.protection.enabled
                enabled: panel.protection.enabled ? panel.idle && backend.canBrowse : panel.canSave
                Accessible.name: guardTitle.text
                onClicked: {
                    checked = Qt.binding(() => panel.protection.enabled)
                    panel.protection.setGuard(!panel.protection.enabled)
                }
            }
        }
        Divider {}
        RowLayout {
            spacing: 12
            Glyph { name: "clock"; ink: panel.shell.quiet; Layout.alignment: Qt.AlignTop }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 4
                Heading { id: automaticTitle; text: qsTr("Automatic local snapshots") }
                Note {
                    text: qsTr("Prokyon saves versions on this computer when enabled, after locking and hourly while locked and running. It skips unchanged vaults and keeps old versions.")
                }
            }
            SlideSwitch {
                objectName: "protectionAutomatic"
                shell: panel.shell
                Layout.alignment: Qt.AlignTop
                checked: panel.protection.automatic
                enabled: panel.canSave
                Accessible.name: automaticTitle.text
                onClicked: {
                    checked = Qt.binding(() => panel.protection.automatic)
                    panel.protection.setAutomatic(!panel.protection.automatic)
                }
            }
        }
        Divider {}
        GridLayout {
            Layout.fillWidth: true
            columns: panel.compact ? 1 : 2
            columnSpacing: 16
            rowSpacing: 10
            RowLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 12
                Glyph { name: "key"; ink: panel.shell.quiet; Layout.alignment: Qt.AlignTop }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: 4
                    Heading { text: qsTr("Standard snapshots") }
                    Note { text: qsTr("Save the public verification key separately to restore Standard versions on another computer. You don’t need a key file to restore them here.") }
                }
            }
            Action {
                objectName: "protectionExport"
                Layout.fillWidth: panel.compact
                enabled: panel.canSave
                text: qsTr("Save verification key")
                onClicked: panel.protection.exportVerification()
            }
        }
        Divider {}
        GridLayout {
            Layout.fillWidth: true
            columns: panel.compact ? 1 : 2
            columnSpacing: 16
            rowSpacing: 10
            RowLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 12
                Glyph { name: "vault"; ink: panel.shell.quiet; Layout.alignment: Qt.AlignTop }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: 4
                    Heading { text: qsTr("Ninefold snapshots") }
                    Note { text: qsTr("Five of nine pieces can restore a copy with its signed record and private recovery file. This uses extra space. Losing the drive loses all nine pieces.") }
                    Note {
                        text: qsTr("Setup creates a private recovery file (.prokyon-key) with an unencrypted key. Keep it offline and separate. You still need your vault passphrase.")
                        font.weight: Font.DemiBold
                        color: panel.shell.ink
                    }
                }
            }
            Action {
                objectName: "protectionNinefold"
                visible: !panel.protection.ninefold
                Layout.fillWidth: panel.compact
                enabled: panel.canSave
                text: qsTr("Set up Ninefold")
                onClicked: panel.protection.chooseNinefold()
            }
            Action {
                objectName: "protectionStandard"
                visible: panel.protection.ninefold
                Layout.fillWidth: panel.compact
                enabled: panel.canSave && !panel.protection.backupPending
                text: qsTr("Use Standard")
                onClicked: panel.protection.standard()
            }
        }
    }

    Card {
        visible: panel.hasPolicy
        RowLayout {
            spacing: 12
            Glyph { name: "drive"; ink: panel.shell.quiet }
            Heading { text: qsTr("External backup") }
        }
        Note {
            text: qsTr("Eject and disconnect your backup drive after verification. Keep a separate offline copy.")
        }
        Note {
            objectName: "externalStatus"
            visible: text.length > 0
            text: panel.protection.externalStatus
        }
        Note {
            text: panel.protection.enrolled
                ? qsTr("This vault backs up when you connect the approved drive and when you lock the vault. Stopping keeps existing backups.")
                : panel.targets.length ? qsTr("Approve a drive to back up this vault when you connect the drive and when you lock the vault.")
                : qsTr("Connect a different writable drive to set up automatic backups for this vault.")
        }
        Action {
            objectName: "protectionForgetDrive"
            visible: panel.protection.enrolled
            enabled: panel.canSave
            text: qsTr("Stop drive backups")
            onClicked: panel.protection.forgetDrive()
        }
        Repeater {
            model: drives.rows
            delegate: RowLayout {
                id: drive
                required property var modelData
                Layout.fillWidth: true
                spacing: 12
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: 3
                    Heading { text: drive.modelData.label; elide: Text.ElideMiddle; wrapMode: Text.NoWrap }
                    Note { text: drive.modelData.path; elide: Text.ElideMiddle; wrapMode: Text.NoWrap }
                }
                Action {
                    objectName: "protectionEnroll"
                    enabled: panel.canSave && !panel.protection.backupPending
                    text: qsTr("Approve drive")
                    Accessible.name: text + " " + drive.modelData.label
                    onClicked: panel.protection.enroll(drive.modelData.id)
                }
            }
        }
        Pager { id: drives; entries: panel.protection.enrolled ? [] : panel.targets }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 10
        Heading {
            text: qsTr("Version history")
            font.pixelSize: 21
        }
        Action {
            objectName: "protectionGuide"
            text: qsTr("Recovery guide")
            onClicked: recoveryGuide.open()
        }
        IconButton {
            objectName: "protectionRefresh"
            text: qsTr("Refresh history")
            glyph: "refresh"
            ink: panel.shell.quiet
            enabled: panel.idle && !panel.protection.listing
            onClicked: panel.protection.refresh()
        }
    }

    Card {
        Note {
            text: qsTr("Restore creates a separate vault. Test recovery also requires your saved key and uses a clean local profile. Both create a real copy in the folder you choose. Unlock it and check a document before relying on it.")
        }
        Note {
            id: historyResult
            objectName: "historyResult"
            visible: panel.historyAction && text.length > 0
            text: panel.protection.note
            color: panel.protection.failed ? panel.shell.danger : panel.shell.ink
            font.weight: Font.Medium
        }
        GridLayout {
            visible: panel.protection.restored.length > 0
            columns: panel.compact ? 1 : 2
            columnSpacing: 16
            rowSpacing: 10
            Layout.fillWidth: true
            Note {
                objectName: "protectionRestored"
                text: panel.protection.restored
                color: panel.shell.success
            }
            Action {
                objectName: "protectionOpenRestored"
                text: qsTr("Open restored vault")
                Layout.fillWidth: panel.compact
                enabled: panel.canRecover
                primary: true
                onClicked: if (panel.protection.openRestored()) panel.shell.showDrive()
            }
        }
        Divider {}
        Note {
            visible: panel.protection.listing || !versions.entries.length
            text: panel.protection.listing ? qsTr("Checking version history…")
                : panel.protection.busy ? qsTr("Working…") : qsTr("No versions found. Reconnect your backup drive or import a version.")
        }
        Repeater {
            objectName: "protectionHistory"
            model: panel.protection.listing ? [] : versions.rows
            delegate: GridLayout {
                id: version
                columns: panel.compact ? 2 : 4
                required property var modelData
                Layout.fillWidth: true
                columnSpacing: 12
                rowSpacing: 8
                Glyph {
                    visible: !panel.compact
                    name: version.modelData.external ? "drive" : "screen"
                    ink: panel.shell.quiet
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.columnSpan: panel.compact ? 2 : 1
                    Layout.minimumWidth: 0
                    spacing: 3
                    Heading { text: version.modelData.when; font.pixelSize: 15 }
                    Note {
                        visible: panel.protection.checkedVersion === version.modelData.id
                        text: panel.protection.checkedDocument ? qsTr("Restored, unlocked and one document verified.")
                            : panel.protection.checkedUnlock ? qsTr("Restored and unlocked. Document recovery unconfirmed.")
                            : qsTr("Signed backup restored. Unlock unconfirmed.")
                    }
                    Note {
                        text: [version.modelData.external ? qsTr("External drive") : qsTr("This computer"),
                               version.modelData.ninefold ? qsTr("Ninefold") : qsTr("Standard"),
                               backend.exists ? "" : version.modelData.vault].filter(Boolean).join("  ·  ")
                    }
                }
                Action {
                    objectName: "protectionDrill"
                    enabled: panel.canRecover
                    text: qsTr("Test recovery")
                    Accessible.name: text + " " + version.modelData.when
                    onClicked: {
                        panel.historyAction = true
                        panel.protection.checkRecovery(version.modelData.id)
                    }
                }
                Action {
                    objectName: "protectionRecover"
                    enabled: panel.canRecover
                    text: qsTr("Restore")
                    Accessible.name: text + " " + version.modelData.when
                    onClicked: {
                        panel.historyAction = true
                        panel.protection.recover(version.modelData.id)
                    }
                }
            }
        }
        Pager { id: versions; entries: panel.protection.history }
        Divider {}
        GridLayout {
            Layout.fillWidth: true
            columns: panel.compact ? 1 : 2
            columnSpacing: 16
            rowSpacing: 10
            Note { text: qsTr("Choose the signed version folder, then the public verification key for Standard or the private recovery file for Ninefold. Restore to a new folder.") }
            Action {
                objectName: "protectionImport"
                text: qsTr("Import version")
                Layout.fillWidth: panel.compact
                enabled: panel.canRecover
                onClicked: panel.protection.importVersion()
            }
        }
    }
}
