import QtQuick
import QtQuick.Controls

Switch {
    id: control
    required property var shell
    implicitWidth: 48
    implicitHeight: 40
    padding: 0
    focusPolicy: Qt.TabFocus
    opacity: enabled ? 1 : 0.48
    indicator: Rectangle {
        anchors.centerIn: parent
        width: 36
        height: 21
        radius: height / 2
        color: control.checked ? control.shell.accent : control.shell.dark ? "#555555" : "#a8b5ae"
        border.color: control.visualFocus ? control.shell.ink : "transparent"
        Behavior on color {
            enabled: theme.motion
            ColorAnimation { duration: 130 }
        }
        Rectangle {
            x: 2 + control.visualPosition * (parent.width - width - 4)
            anchors.verticalCenter: parent.verticalCenter
            width: 17
            height: 17
            radius: width / 2
            color: control.checked ? control.shell.buttonInk : "white"
            Behavior on x {
                enabled: theme.motion && !control.pressed
                NumberAnimation { duration: 145; easing.type: Easing.OutCubic }
            }
        }
    }
}
