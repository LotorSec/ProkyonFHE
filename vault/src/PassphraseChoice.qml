pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

RowLayout {
    id: choice
    required property var shell
    required property var field
    required property var confirmation
    required property bool creating
    readonly property var generator: typeof passphraseGenerator !== "undefined" ? passphraseGenerator : null
    property bool generated: false
    property bool failed: false
    readonly property bool mismatch: !!confirmation?.length && confirmation.text !== field?.text
    readonly property bool ready: !!field?.length && !!confirmation?.length && !mismatch
                                  && (!generated || saved.checked)
    readonly property bool common: visible && !!generator && !!field?.length && generator.common(field.text)
    visible: creating && !!generator && !!field && !!confirmation
    Layout.fillWidth: true
    Layout.minimumWidth: 0
    spacing: 10

    // Neither the generator nor this row retains another copy of the text.
    // Clearing the first field also starts each recovery prompt from scratch.
    onFieldChanged: {
        generated = false
        failed = false
    }
    onVisibleChanged: if (!visible) failed = false
    Connections {
        target: choice.field ?? null
        function onTextChanged() {
            saved.checked = false
            choice.failed = false
            if (!choice.field.length) choice.generated = false
        }
    }
    AbstractButton {
        id: generate
        objectName: choice.objectName + "Generate"
        visible: !choice.generated
        text: choice.field?.length ? qsTr("Generate instead") : qsTr("Generate passphrase")
        Accessible.name: text
        focusPolicy: Qt.TabFocus
        hoverEnabled: true
        implicitHeight: 36
        implicitWidth: contentItem.implicitWidth + 22
        background: Rectangle {
            radius: 8
            color: generate.hovered || generate.down ? choice.shell.accentFill : choice.shell.surface
            border.width: generate.visualFocus ? 2 : 1
            border.color: generate.visualFocus ? choice.shell.ink : choice.shell.outline
        }
        contentItem: Label {
            text: generate.text
            font.pixelSize: 13
            font.weight: Font.DemiBold
            color: choice.shell.accent
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        onClicked: {
            const value = choice.generator.generate()
            if (!value.length) {
                choice.failed = true
                return
            }
            // Dismiss any preview before replacing the text. Leave the
            // second field empty for confirmation from the saved copy.
            choice.field.text = ""
            choice.confirmation.text = ""
            choice.field.text = value
            choice.generated = true
            choice.field.forceActiveFocus()
        }
    }
    CheckBox {
        id: saved
        objectName: choice.objectName + "Saved"
        visible: choice.generated
        text: qsTr("I saved it separately")
        font.pixelSize: 13
        padding: 0
    }
    Label {
        objectName: choice.objectName + "Hint"
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
        font.pixelSize: 13
        color: choice.failed || choice.common || choice.mismatch ? choice.shell.danger : choice.shell.quiet
        text: choice.failed ? qsTr("Could not generate a passphrase. Try again or use a password manager.")
            : choice.mismatch ? qsTr("The passphrases do not match.")
            : choice.common ? qsTr("Easy to guess. Choose a different passphrase.")
            : choice.generated ? qsTr("Use the eye to read it. Repeat it from your saved copy.")
            : qsTr("You can paste from a password manager.")
    }
}
