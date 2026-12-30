import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: terminal
    required property var feed
    required property bool busy
    required property var shell
    required property int corners
    required property bool fullscreen
    signal leaveFullscreen()
    // Short windows start with the tray folded. Resizing alone never writes a
    // preference, and the user can still open the full feed or expand it here.
    readonly property bool shortWindow: Window.height < 650
    property bool expandedInShortWindow: false
    readonly property bool collapsed: !fullscreen && (theme.activityCollapsed || (shortWindow && !expandedInShortWindow))
    function setExpanded(expanded: bool) {
        expandedInShortWindow = shortWindow && expanded
        theme.activityCollapsed = !expanded
    }
    onShortWindowChanged: expandedInShortWindow = false
    readonly property bool allowMotion: theme.motion
    readonly property bool active: busy || feed.writing
    readonly property color accent: shell.accent
    readonly property color ice: shell.dark ? shell.ink : "#192921"
    readonly property color muted: shell.dark ? shell.quiet : "#526259"
    implicitHeight: collapsed ? 48 : (shortWindow ? 145 : 194)
    Behavior on implicitHeight {
        enabled: terminal.allowMotion && !terminal.fullscreen
        NumberAnimation { duration: 190; easing.type: Easing.OutCubic }
    }
    clip: true
    radius: corners
    color: shell.dark ? "#171717" : "#f8faf9"
    border.color: active ? accent : shell.outline
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true

    component Mono: Label {
        font.family: Qt.fontFamilies().includes("iA Writer Mono S") ? "iA Writer Mono S" : "monospace"
        font.pixelSize: 13
        color: terminal.ice
        textFormat: Text.PlainText
    }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 1
        spacing: 0
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 46
            color: "transparent"
            radius: terminal.corners
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 15
                anchors.rightMargin: 10
                spacing: 9
                Glyph { name: "terminal"; pixels: 19; ink: terminal.accent; weight: 2.2 }
                Label {
                    Layout.fillWidth: true
                    color: terminal.ice
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                    text: qsTr("Live activity")
                    elide: Text.ElideRight
                }
                Rectangle {
                    implicitHeight: 7; implicitWidth: 7; radius: 4
                    color: terminal.active ? terminal.accent : terminal.muted
                }
                ToolButton {
                    id: clearButton
                    text: qsTr("Clear")
                    font.pixelSize: 12
                    font.capitalization: Font.MixedCase
                    palette.buttonText: terminal.muted
                    contentItem: Mono { text: clearButton.text; color: terminal.muted; verticalAlignment: Text.AlignVCenter }
                    onClicked: terminal.feed.clear()
                }
                IconButton {
                    id: foldButton
                    objectName: "toggleActivity"
                    glyph: terminal.fullscreen ? "close" : "chevron"
                    ink: terminal.muted
                    pixels: 16
                    rotation: terminal.fullscreen ? 0 : terminal.collapsed ? -90 : 90
                    Behavior on rotation {
                        enabled: terminal.allowMotion
                        NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
                    }
                    text: terminal.fullscreen ? qsTr("Back") : terminal.collapsed ? qsTr("Show activity") : qsTr("Hide activity")
                    onClicked: {
                        if (terminal.fullscreen) terminal.leaveFullscreen()
                        else terminal.setExpanded(terminal.collapsed)
                    }
                }
            }
        }
        Item {
            Layout.fillWidth: true
            implicitHeight: 1
            visible: !terminal.collapsed
            clip: true
            Rectangle { anchors.fill: parent; color: terminal.border.color }
            Rectangle {
                visible: terminal.active && terminal.allowMotion
                color: terminal.accent
                width: parent.width * 0.22
                height: parent.height
                NumberAnimation on x {
                    from: -terminal.width * 0.22
                    to: terminal.width
                    duration: 830
                    loops: Animation.Infinite
                    running: terminal.active && !terminal.collapsed && terminal.allowMotion
                }
            }
        }
        ListView {
            id: list
            objectName: "terminalRows"
            visible: !terminal.collapsed
            Layout.fillHeight: true
            Layout.fillWidth: true
            Layout.leftMargin: 15
            Layout.topMargin: 12
            Layout.rightMargin: 7
            spacing: 5
            clip: true
            model: terminal.feed.lines
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            onModelChanged: Qt.callLater(positionViewAtEnd)
            onHeightChanged: Qt.callLater(positionViewAtEnd)
            delegate: RowLayout {
                required property var modelData
                width: list.width - 12
                spacing: 12
                opacity: y - list.contentY < -1 && !list.moving ? 0 : 1
                Mono { visible: list.width > 420; text: modelData.clock; color: terminal.muted; font.pixelSize: 12 }
                Mono {
                    Layout.preferredWidth: 43
                    font.bold: true
                    text: modelData.tag
                    color: text === "ERR" ? terminal.shell.danger
                         : text === "OK" ? terminal.accent : text === "SYS" ? terminal.muted
                         : terminal.shell.dark ? terminal.ice : terminal.shell.gold
                }
                Mono { Layout.fillWidth: true; text: modelData.detail; wrapMode: Text.Wrap }
            }
        }
        RowLayout {
            visible: !terminal.collapsed
            Layout.fillWidth: true
            Layout.leftMargin: 15
            Layout.rightMargin: 15
            Layout.topMargin: 5
            Layout.bottomMargin: 11
            spacing: 8
            Mono { text: "prokyon"; font.bold: true; color: terminal.accent }
            Mono { text: ">"; color: terminal.muted }
            Mono {
                Layout.fillWidth: true
                color: terminal.muted
                text: terminal.busy ? qsTr("Working") : terminal.feed.writing ? qsTr("Write activity") : qsTr("Waiting for activity")
                elide: Text.ElideRight
            }
            Rectangle {
                id: cursor
                implicitHeight: 13; implicitWidth: 7
                color: terminal.accent
                opacity: terminal.active ? 1 : 0.6
                SequentialAnimation on opacity {
                    running: terminal.active && !terminal.collapsed && terminal.allowMotion
                    onRunningChanged: if (!running) cursor.opacity = Qt.binding(() => terminal.active ? 1 : 0.6)
                    loops: Animation.Infinite
                    NumberAnimation { from: 1; to: 0.25; duration: 325 }
                    NumberAnimation { from: 0.25; to: 1; duration: 325 }
                }
            }
        }
    }
}
