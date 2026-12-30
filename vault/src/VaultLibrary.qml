import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: library
    required property var shell
    signal editRequested(var record)
    spacing: 14
    readonly property var filtered: {
        const q = search.text.trim().toLocaleLowerCase()
        return backend.vaults.filter(v => !q || [v.name, v.group, v.label, v.folder || "",
            library.shell.driveText(v.driveStatus || "")].some(t => t.toLocaleLowerCase().includes(q)))
    }
    RowLayout {
        Layout.fillWidth: true
        Label {
            Layout.fillWidth: true
            text: qsTr("Your vaults")
            font.pixelSize: 25
            font.weight: Font.DemiBold
        }
        IconButton {
            glyph: "plus"
            ink: library.shell.ink
            text: qsTr("Choose vault folder")
            enabled: library.shell.choosing
            onClicked: library.shell.chooseVaultFolder()
        }
    }
    Label {
        Layout.fillWidth: true
        text: qsTr("Name, group or pin a vault after creating it. A locked vault is closed. An unlocked vault is readable.")
        color: library.shell.quiet
        wrapMode: Text.Wrap
        lineHeight: 1.15
    }
    TextField {
        id: search
        objectName: "vaultSearch"
        Layout.fillWidth: true
        placeholderText: qsTr("Find a vault, group or drive")
        Accessible.name: placeholderText
        maximumLength: 80
        selectByMouse: true
        inputMethodHints: Qt.ImhNoPredictiveText
        onVisibleChanged: if (!visible) clear()
    }
    ListView {
        id: list
        objectName: "vaultList"
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumHeight: 0
        model: library.filtered
        clip: true
        spacing: 10
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        Label {
            anchors.centerIn: parent
            visible: !list.count
            text: qsTr("No matching vaults")
            color: library.shell.quiet
        }
        delegate: Rectangle {
            id: card
            required property var modelData
            // The selected row follows the app badge, including busy and locking.
            readonly property string stateKey: modelData.selected ? backend.statusKey : modelData.status
            readonly property string driveStatus: modelData.driveStatus || ""
            readonly property color tone: library.shell.vaultTone(stateKey)
            readonly property bool offline: modelData.status === "offline"
            width: list.width - 10
            height: Math.max(86, body.implicitHeight + 28)
            color: library.shell.surface
            radius: 14
            border.color: modelData.selected ? Qt.alpha(tone, 0.52) : library.shell.outline
            RowLayout {
                id: body
                anchors.fill: parent
                anchors.margins: 14
                spacing: card.width < 510 ? 6 : 14
                Rectangle {
                    visible: card.width >= 490
                    implicitWidth: 42; implicitHeight: 42; radius: 12
                    color: Qt.alpha(card.driveStatus === "paired" ? library.shell.ink : card.tone, 0.1)
                    Glyph {
                        anchors.centerIn: parent
                        name: card.offline ? "vault" : card.modelData.folder ? "folder"
                              : card.driveStatus === "paired" ? "key" : card.modelData.id ? "drive" : "screen"
                        ink: card.driveStatus === "paired" ? library.shell.ink : card.tone
                        pixels: 22
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        Glyph { visible: card.modelData.pinned; name: "pin"; pixels: 15; ink: library.shell.gold }
                        Label {
                            Layout.fillWidth: true
                            text: card.modelData.name || card.modelData.label || qsTr("Saved vault")
                            textFormat: Text.PlainText
                            font.pixelSize: 16
                            font.weight: Font.DemiBold
                            elide: Text.ElideMiddle
                        }
                    }
                    Label {
                        objectName: "vaultDriveIdentity"
                        visible: !!card.driveStatus
                        Layout.fillWidth: true
                        text: library.shell.driveText(card.driveStatus)
                        font.pixelSize: 13
                        font.weight: card.driveStatus === "paired" ? Font.DemiBold : Font.Normal
                        color: library.shell.driveTone(card.driveStatus)
                        wrapMode: Text.Wrap
                    }
                    Label {
                        Layout.fillWidth: true
                        text: [card.modelData.group, card.modelData.folder || (card.offline ? qsTr("Reconnect to use") :
                               card.modelData.name ? card.modelData.label :
                               card.driveStatus ? "" : card.modelData.id ? qsTr("External drive") : qsTr("Home folder"))].filter(Boolean).join("  ·  ")
                        visible: !!text
                        textFormat: Text.PlainText
                        font.pixelSize: 13
                        color: library.shell.quiet
                        elide: Text.ElideMiddle
                    }
                }
                VaultStatus { shell: library.shell; stateKey: card.stateKey }
                IconButton {
                    objectName: "editVault"
                    glyph: "edit"
                    ink: library.shell.ink
                    text: qsTr("Edit label")
                    enabled: !!card.modelData.key && !backend.busy
                    onClicked: library.editRequested(card.modelData)
                }
                IconButton {
                    visible: !!card.modelData.remembered
                    enabled: library.shell.choosing
                    glyph: "close"
                    ink: library.shell.quiet
                    text: qsTr("Remove from list")
                    onClicked: library.shell.forgetVault(card.modelData)
                }
                IconButton {
                    glyph: "chevron"
                    reflect: library.shell.rtl
                    ink: library.shell.ink
                    text: qsTr("Show in Drive")
                    enabled: !card.offline && (card.modelData.selected || library.shell.choosing)
                    onClicked: {
                        if (card.modelData.selected) library.shell.showDrive()
                        else backend.select(card.modelData.id)
                    }
                }
            }
        }
    }
}
