import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: rail
    required property var shell
    readonly property bool compact: theme.sidebarCollapsed
    readonly property bool shortWindow: height < (shell.unifiedEnabled ? 686 : 630)
    readonly property bool free: !backend.busy && !shell.job.busy
    readonly property int expandedWidth: shell.width < 820 ? 210 : 246
    property int railWidth: compact ? 72 : expandedWidth
    // Drive the label fade and icon spacing from the same position as the
    // workspace. Reversing mid-slide simply continues from the current size.
    readonly property real fraction: Math.max(0, Math.min(1, (railWidth - 72) / (expandedWidth - 72)))
    readonly property real labelOpacity: Math.max(0, (fraction - 0.65) / 0.35)
    readonly property int inset: Math.round(12 + 2 * fraction)
    Behavior on railWidth {
        enabled: theme.motion
        NumberAnimation { duration: 205; easing.type: Easing.InOutCubic }
    }
    Layout.minimumWidth: railWidth
    Layout.maximumWidth: railWidth
    Layout.preferredWidth: railWidth
    Layout.fillHeight: true
    color: shell.dark ? "#191919" : "#f6f8f7"
    clip: true
    function fold() {
        if (consent.activeFocus) arrow.forceActiveFocus(Qt.TabFocusReason)
        theme.sidebarCollapsed = !rail.compact
    }
    function focusSettings() { settings.forceActiveFocus(Qt.TabFocusReason) }

    component Entry: AbstractButton {
        id: entry
        required property string glyph
        property bool current: false
        property bool marked: false
        property string hint: ""
        property string detail: ""
        property string statusKey: ""
        property string driveStatus: ""
        readonly property string driveLabel: rail.shell.driveText(driveStatus)
        readonly property string description: [text, driveLabel, detail].filter(Boolean).join("\n")
        readonly property color tone: statusKey ? rail.shell.vaultTone(statusKey) : rail.shell.accent
        property int endSpace: 0
        readonly property color tint: current ? tone : rail.shell.ink
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        readonly property int baseHeight: rail.shortWindow ? 38 : 44
        implicitHeight: detail ? Math.round(baseHeight + rail.fraction * ((driveLabel ? 76 : 58) - baseHeight)) : baseHeight
        padding: 0
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        Accessible.name: description
        readonly property bool blockedLocation: !!statusKey && !enabled && backend.mounted
        HoverHandler { id: entryHover; enabled: true }
        ToolTip.visible: (rail.compact && visualFocus) || ((hovered || entryHover.hovered)
            && (blockedLocation || rail.compact || nameLabel.truncated || pairingLabel.truncated || subtitle.truncated))
        ToolTip.delay: 450
        ToolTip.text: description + (blockedLocation ? "\n" + qsTr("Lock the open vault to switch.") : "")
        background: Rectangle {
            radius: 11
            color: entry.current ? rail.shell.accentFill
                  : Qt.alpha(rail.shell.ink, entry.down ? 0.10 : entry.hovered ? 0.055 : 0)
            border.color: entry.visualFocus ? rail.shell.accent : "transparent"
        }
        contentItem: Item {
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(14 - rail.fraction)
                anchors.rightMargin: rail.labelOpacity > 0 ? 13 + entry.endSpace : 0
                spacing: 12
                Glyph {
                    name: entry.glyph
                    opacity: entry.enabled || entry.statusKey ? 1 : 0.52
                    ink: entry.driveStatus === "paired" ? rail.shell.ink
                         : entry.statusKey || entry.current || entry.marked ? entry.tone : rail.shell.quiet
                    pixels: 20
                    Layout.alignment: Qt.AlignCenter
                }
                Item { visible: rail.labelOpacity <= 0; Layout.fillWidth: true }
                ColumnLayout {
                    opacity: rail.labelOpacity
                    visible: opacity > 0
                    Layout.fillWidth: true
                    spacing: 2
                    Label {
                        id: nameLabel
                        Layout.fillWidth: true
                        text: entry.text
                        horizontalAlignment: Text.AlignLeft
                        textFormat: Text.PlainText
                        font.pixelSize: 14
                        font.weight: entry.current || entry.marked ? Font.DemiBold : Font.Medium
                        opacity: entry.enabled ? 1 : 0.62
                        color: entry.tint
                        elide: Text.ElideMiddle
                    }
                    Label {
                        id: pairingLabel
                        visible: !!entry.driveLabel
                        Layout.fillWidth: true
                        text: entry.driveLabel
                        textFormat: Text.PlainText
                        font.pixelSize: 12
                        font.weight: entry.driveStatus === "paired" ? Font.DemiBold : Font.Normal
                        color: rail.shell.driveTone(entry.driveStatus)
                        elide: Text.ElideRight
                    }
                    Label {
                        id: subtitle
                        visible: entry.detail.length > 0
                        Layout.fillWidth: true
                        font.pixelSize: 12
                        text: entry.detail
                        textFormat: Text.PlainText
                        color: entry.statusKey ? entry.tone : rail.shell.quiet
                        elide: Text.ElideMiddle
                    }
                }
                Glyph {
                    opacity: rail.labelOpacity
                    visible: entry.marked && rail.expandedWidth > 210 && opacity > 0
                    name: "check"
                    weight: 2.3
                    pixels: 16
                    ink: entry.tone
                }
                Label {
                    opacity: rail.labelOpacity
                    visible: entry.hint.length > 0 && rail.expandedWidth > 210 && opacity > 0
                    font.pixelSize: 11
                    font.family: rail.shell.mono
                    color: rail.shell.quiet
                    text: entry.hint
                }
            }
            Rectangle {
                visible: entry.marked && (rail.expandedWidth <= 210 || rail.labelOpacity <= 0)
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 5
                width: 6; height: 6; radius: 3
                color: entry.tone
            }
        }
    }
    Rectangle { anchors.right: parent.right; width: 1; height: rail.height; color: rail.shell.outline }
    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: rail.inset
        anchors.rightMargin: rail.inset
        anchors.bottomMargin: rail.shortWindow ? 8 : 16
        spacing: rail.shortWindow ? 2 : 5
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: rail.shortWindow ? 62 : 78
            Layout.leftMargin: Math.round(rail.fraction * 6)
            Layout.rightMargin: Math.round((1 - rail.fraction) * 7)
            spacing: 10
            Item {
                opacity: rail.labelOpacity
                visible: opacity > 0
                Layout.preferredWidth: 39
                Layout.preferredHeight: 39
                clip: true
                Image {
                    objectName: "brand"
                    anchors.fill: parent
                    source: rail.shell.dark ? "image://brand/orbit-nav-dark" : "image://brand/orbit-nav-light"
                    sourceSize: Qt.size(78, 78)
                    smooth: true
                    mipmap: true
                    fillMode: Image.PreserveAspectFit
                    Accessible.name: "Prokyon"
                }
            }
            Label {
                opacity: rail.labelOpacity
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                elide: Text.ElideRight
                text: "Prokyon"
                font.weight: Font.DemiBold
                font.pixelSize: 21
                font.letterSpacing: -0.6
                color: rail.shell.ink
            }
            IconButton {
                id: arrow
                objectName: "sidebarToggle"
                Layout.alignment: Qt.AlignCenter
                glyph: "sidebar"
                pixels: 22
                ink: rail.shell.quiet
                reflect: rail.compact !== rail.shell.rtl
                text: rail.compact ? qsTr("Expand sidebar") : qsTr("Collapse sidebar")
                onClicked: rail.fold()
            }
        }
        Entry {
            objectName: "driveTab"
            glyph: "drive"
            text: qsTr("Drive")
            current: rail.shell.onDrive
            enabled: rail.free
            onClicked: rail.shell.showDrive()
        }
        Entry {
            objectName: "vaultsTab"
            glyph: "vault"
            text: qsTr("Vaults")
            current: rail.shell.auxiliary === "vaults"
            enabled: rail.free
            onClicked: rail.shell.showAuxiliary("vaults")
        }
        Entry {
            objectName: "filesTab"
            glyph: "folder"
            text: qsTr("Files")
            current: rail.shell.auxiliary === "files"
            enabled: rail.free
            onClicked: rail.shell.showAuxiliary("files")
        }
        Entry {
            objectName: "unifiedTab"
            visible: rail.shell.unifiedEnabled
            glyph: "document"
            text: qsTr("Compute preview")
            current: rail.shell.auxiliary === "unified"
            enabled: rail.free
            onClicked: rail.shell.showAuxiliary("unified")
        }
        Item {
            Layout.fillWidth: true
            implicitHeight: compute.implicitHeight
            Entry {
                id: compute
                anchors.fill: parent
                objectName: "computePanel"
                glyph: "compute"
                text: qsTr("Compute")
                current: rail.shell.computing && !rail.shell.auxiliary
                marked: rail.compact && rail.shell.job.allowed
                endSpace: 36
                enabled: rail.free
                onClicked: rail.shell.showCompute()
            }
            SlideSwitch {
                id: consent
                objectName: "computation"
                shell: rail.shell
                opacity: rail.labelOpacity
                visible: opacity > 0
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.rightMargin: 6
                implicitWidth: 44
                implicitHeight: compute.height
                enabled: !rail.compact && (!backend.busy || rail.shell.job.allowed)
                checked: rail.shell.job.allowed
                Accessible.name: qsTr("Compute")
                ToolTip.visible: hovered
                ToolTip.delay: 550
                ToolTip.text: checked ? qsTr("Clear and turn off") : qsTr("Enable Compute")
                onClicked: checked ? rail.shell.showCompute() : rail.shell.job.reset()
            }
        }
        Entry {
            objectName: "protectionTab"
            glyph: "lock"
            text: qsTr("Protection")
            enabled: rail.free
            current: rail.shell.auxiliary === "protection"
            onClicked: rail.shell.showAuxiliary("protection")
        }
        Entry {
            objectName: "activityTab"
            glyph: "pulse"
            text: qsTr("Activity")
            enabled: rail.free
            current: rail.shell.auxiliary === "activity"
            onClicked: rail.shell.showAuxiliary("activity")
        }
        Rectangle {
            Layout.topMargin: rail.shortWindow ? 5 : 15
            Layout.bottomMargin: rail.shortWindow ? 4 : 11
            Layout.fillWidth: true
            implicitHeight: 1
            color: rail.shell.outline
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Math.round(rail.fraction * 12)
            Layout.rightMargin: Math.round((1 - rail.fraction) * 7)
            Label {
                opacity: rail.labelOpacity
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                elide: Text.ElideRight
                text: qsTr("Locations")
                color: rail.shell.quiet
                font.pixelSize: 12
                font.weight: Font.DemiBold
            }
            IconButton {
                objectName: "addLocation"
                visible: rail.labelOpacity > 0 && rail.shell.choosing
                text: qsTr("Choose vault folder")
                glyph: "plus"
                pixels: 18
                ink: rail.shell.ink
                onClicked: rail.shell.chooseVaultFolder()
            }
            IconButton {
                objectName: "refreshDrives"
                Layout.alignment: Qt.AlignCenter
                text: qsTr("Refresh drives")
                glyph: "refresh"
                pixels: 16
                ink: rail.shell.quiet
                enabled: !backend.busy
                onClicked: backend.refresh()
            }
        }
        ListView {
            id: volumes
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 58
            clip: true
            model: backend.vaults
            spacing: 3
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            delegate: Entry {
                required property var modelData
                required property int index
                onVisualFocusChanged: if (visualFocus) volumes.positionViewAtIndex(index, ListView.Contain)
                width: volumes.width
                objectName: modelData.status === "offline" ? "offlineVault" : modelData.folder ? "folderVault" : modelData.id ? "externalDrive" : "homeDrive"
                driveStatus: modelData.driveStatus || ""
                glyph: modelData.status === "offline" ? "vault" : modelData.folder ? "folder"
                    : driveStatus === "paired" ? "key" : modelData.id ? "drive" : "screen"
                statusKey: modelData.selected ? backend.statusKey : modelData.status
                text: modelData.name || (!modelData.id && modelData.status !== "offline"
                    ? qsTr("This computer") : modelData.label || qsTr("Saved vault"))
                detail: rail.shell.vaultText(statusKey) + (modelData.group ? "  ·  " + modelData.group : "")
                marked: modelData.selected
                enabled: modelData.status === "offline" ? rail.free : rail.shell.choosing
                onClicked: {
                    if (modelData.status === "offline") rail.shell.showAuxiliary("vaults")
                    else backend.select(modelData.id)
                }
            }
            footer: Label {
                width: volumes.width
                opacity: rail.labelOpacity
                visible: !backend.drives.length && opacity > 0 && volumes.height >= y + implicitHeight
                topPadding: 10
                leftPadding: 13
                rightPadding: 13
                text: qsTr("Open a USB drive in your file manager to see it here.")
                wrapMode: Text.Wrap
                lineHeight: 1.2
                font.pixelSize: 12
                color: rail.shell.quiet
            }
        }
        Entry {
            id: settings
            objectName: "settingsTab"
            text: qsTr("Settings")
            glyph: "settings"
            hint: "Ctrl+,"
            current: rail.shell.auxiliary === "settings"
            enabled: rail.free
            onClicked: rail.shell.showAuxiliary("settings")
        }
        Entry {
            objectName: "helpTab"
            text: qsTr("Help and keys")
            glyph: "help"
            hint: "F1"
            onClicked: rail.shell.openHelp()
        }
    }
}
