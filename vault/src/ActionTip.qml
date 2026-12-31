import QtQuick
import QtQuick.Controls

// Keep captions legible in either theme, including user-named vaults.
ToolTip {
    id: tip
    delay: 550
    timeout: 4500
    contentItem: Text {
        text: tip.text
        textFormat: Text.PlainText
        font: tip.font
        color: "#ffffff"
        wrapMode: Text.Wrap
    }
    background: Rectangle { color: "#30343a"; radius: 5 }
}
