import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// One typed date, one fixed question, one word the owner may copy.
Popup {
    id: dialog
    objectName: "answerDialog"
    required property var shell
    // Bumped while open, so the preview follows the local calendar past midnight.
    property int clock: 0
    property bool copied: false
    readonly property string answer: clock >= 0 ? answerPreview.answer(date.text) : ""
    readonly property bool passed: clock >= 0 && answerPreview.past(date.text)
    onAnswerChanged: copied = false

    function copyAnswer() {
        copied = answerPreview.copy(date.text, answer)
        if (!copied) ++clock
    }
    function forget() {
        // Assigning text, unlike clear(), also drops the undo history. An
        // unchanged value is ignored, so assign twice.
        date.text = " "
        date.text = ""
        copied = false
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(490, shell.width - 56)
    modal: true
    focus: true
    padding: 22
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: "#75000000" }
    background: Rectangle { color: dialog.shell.canvas; border.color: dialog.shell.outline; radius: 17 }

    onAboutToShow: { forget(); ++clock }
    onOpened: date.forceActiveFocus(Qt.TabFocusReason)
    onClosed: forget()

    Connections {
        target: dialog.shell
        function onVisibleChanged() { if (!dialog.shell.visible) dialog.close() }
    }
    Timer { interval: 30000; repeat: true; running: dialog.visible; onTriggered: ++dialog.clock }
    Shortcut { sequence: "Ctrl+L"; enabled: dialog.visible; onActivated: { dialog.close(); backend.autoLock() } }
    Shortcut { sequence: "Ctrl+Q"; enabled: dialog.visible; onActivated: dialog.shell.close() }
    Shortcut { sequence: "Ctrl+W"; enabled: dialog.visible; onActivated: dialog.shell.close() }

    component Note: Label {
        Layout.fillWidth: true
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        lineHeight: 1.22
        color: dialog.shell.quiet
        font.pixelSize: 14
    }

    contentItem: ColumnLayout {
        spacing: 14
        LayoutMirroring.enabled: dialog.shell.rtl
        LayoutMirroring.childrenInherit: true
        Accessible.role: Accessible.Dialog
        Accessible.name: title.text

        RowLayout {
            Layout.fillWidth: true
            Label {
                id: title
                Layout.fillWidth: true
                text: qsTr("Share one answer")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                font.pixelSize: 22
                font.weight: Font.DemiBold
            }
            IconButton {
                objectName: "answerClose"
                text: qsTr("Close")
                glyph: "close"
                ink: dialog.shell.quiet
                onClicked: dialog.close()
            }
        }
        Note { text: qsTr("Is renewal due within 30 days?"); color: dialog.shell.ink; font.pixelSize: 16; font.weight: Font.DemiBold }
        Note { id: hint; text: qsTr("Type the renewal date as year-month-day (YYYY-MM-DD). It is compared with today's date on this computer.") }
        TextField {
            id: date
            objectName: "answerDate"
            Layout.fillWidth: true
            maximumLength: 10
            inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhPreferNumbers
            LayoutMirroring.enabled: false
            horizontalAlignment: TextInput.AlignLeft
            Accessible.name: qsTr("Renewal date")
            Accessible.description: hint.text
            topPadding: 12
            bottomPadding: 12
            leftPadding: 16
            rightPadding: 16
            background: Rectangle {
                implicitHeight: 48
                radius: 9
                color: dialog.shell.canvas
                border.width: date.activeFocus ? 2 : 1
                border.color: date.activeFocus ? dialog.shell.accent : Qt.alpha(dialog.shell.quiet, 0.55)
            }
        }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: result.implicitHeight + 24
            radius: 12
            color: dialog.shell.surface
            border.color: dialog.shell.outline
            Label {
                id: result
                objectName: "answerResult"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: 12
                horizontalAlignment: Text.AlignHCenter
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                // The preview is exactly what gets copied, so it is not translated.
                text: dialog.answer ? dialog.answer
                    : dialog.passed ? qsTr("That date has passed, so there is no answer to copy.")
                    : date.text.length === 10 ? qsTr("That is not a valid date.")
                    : qsTr("No answer yet")
                color: dialog.answer ? dialog.shell.ink : dialog.shell.quiet
                font.pixelSize: dialog.answer ? 30 : 14
                font.weight: dialog.answer ? Font.DemiBold : Font.Normal
                onTextChanged: if (dialog.opened) Accessible.announce(result.text)
            }
        }
        Note { id: warning; text: qsTr("Copying puts only this word on the clipboard. Clipboard history may keep it, and answers to repeated questions can reveal more about the date.") }
        RowLayout {
            Layout.fillWidth: true
            Note {
                id: status
                objectName: "answerStatus"
                text: dialog.copied ? qsTr("Answer copied") : ""
                color: dialog.shell.ink
                onTextChanged: if (status.text) Accessible.announce(status.text)
            }
            Button {
                id: copy
                objectName: "answerCopy"
                text: qsTr("Copy answer")
                enabled: dialog.answer !== ""
                focusPolicy: Qt.TabFocus
                Accessible.name: text
                Accessible.description: warning.text
                horizontalPadding: 15
                onClicked: dialog.copyAnswer()
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                background: Rectangle {
                    implicitHeight: 42
                    implicitWidth: 64
                    radius: 10
                    color: copy.enabled ? dialog.shell.accent : dialog.shell.surface
                    border.width: copy.visualFocus ? 2 : 0
                    border.color: dialog.shell.ink
                    Rectangle {
                        anchors.fill: parent
                        radius: parent.radius
                        color: dialog.shell.buttonInk
                        opacity: copy.down ? 0.18 : copy.hovered && copy.enabled ? 0.08 : 0
                    }
                }
                contentItem: Label {
                    text: copy.text
                    textFormat: Text.PlainText
                    font.weight: Font.DemiBold
                    color: copy.enabled ? dialog.shell.buttonInk : dialog.shell.quiet
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }
    }
}
