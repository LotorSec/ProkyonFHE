import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: badge
    required property var shell
    required property string stateKey
    property string labelId: ""
    readonly property color tone: shell.vaultTone(stateKey)
    // Busy and locking are still mounted, so they keep the open glyph.
    readonly property bool unlocked: stateKey === "open" || stateKey === "busy" || stateKey === "locking"
    color: Qt.alpha(tone, shell.dark ? 0.155 : 0.085)
    radius: height / 2
    readonly property bool definite: !!labelId && (stateKey === "locked" || stateKey === "open")
    border.color: labelId ? Qt.alpha(tone, shell.dark ? 0.55 : 0.36) : "transparent"
    // Keep the halo behind the header only. Unknown states have a plain outline.
    Repeater {
        model: badge.definite ? 6 : 0
        delegate: Rectangle {
            required property int index
            anchors.fill: parent
            anchors.margins: -index - 1
            radius: height / 2
            color: "transparent"
            border.color: Qt.alpha(badge.tone, (badge.shell.dark ? 0.14 : 0.10) * (6 - index) / 6)
            z: -1
        }
    }
    implicitWidth: row.implicitWidth + 22
    implicitHeight: labelId ? 36 : 30
    RowLayout {
        id: row
        anchors.centerIn: parent
        spacing: 6
        Rectangle {
            visible: !!badge.labelId
            Layout.preferredWidth: 30
            Layout.preferredHeight: 30
            radius: 15
            border.color: Qt.alpha(badge.tone, 0.42)
            color: Qt.alpha(badge.shell.canvas, 0.72)
            Image {
                anchors.centerIn: parent
                width: 24
                height: 24
                objectName: badge.labelId ? "statusOrbit" : ""
                source: badge.shell.dark ? "image://brand/orbit-badge-dark" : "image://brand/orbit-badge-light"
                sourceSize: Qt.size(72, 72)
                smooth: true
                mipmap: true
                rotation: badge.shell.lockAngle
                Accessible.ignored: true
            }
        }
        Glyph {
            visible: !badge.labelId && (badge.stateKey === "locked" || badge.unlocked)
            name: badge.unlocked ? "unlock" : "lock"
            ink: badge.tone
            weight: 2.2
            pixels: 15
        }
        Rectangle {
            visible: !badge.labelId && badge.stateKey !== "locked" && !badge.unlocked
            implicitWidth: 7; implicitHeight: 7; radius: 4
            color: badge.tone
        }
        Label {
            objectName: badge.labelId
            text: badge.shell.vaultText(badge.stateKey)
            font.pixelSize: 12
            font.weight: Font.DemiBold
            color: badge.tone
        }
    }
}
