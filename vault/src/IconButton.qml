import QtQuick
import QtQuick.Controls

AbstractButton {
    id: control
    required property string glyph
    required property color ink
    property bool reflect: false
    property int pixels: 19
    implicitWidth: 34
    implicitHeight: 34
    hoverEnabled: true
    focusPolicy: Qt.TabFocus
    Accessible.name: text
    ToolTip.visible: (hovered || visualFocus) && text.length > 0
    ToolTip.delay: 550
    ToolTip.text: text
    background: Rectangle {
        radius: 9
        color: Qt.alpha(control.ink, control.down ? 0.14 : control.hovered ? 0.08 : 0)
        border.color: control.visualFocus ? control.ink : "transparent"
    }
    contentItem: Glyph {
        name: control.glyph
        ink: control.ink
        pixels: control.pixels
        opacity: control.enabled ? 1 : 0.45
        transform: Scale { origin.x: control.availableWidth / 2; xScale: control.reflect ? -1 : 1 }
    }
}
