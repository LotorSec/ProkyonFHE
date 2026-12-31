pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Popup {
    id: panel
    objectName: "privateVaultEditor"
    required property var shell
    readonly property var controller: typeof vaultEditor !== "undefined" ? vaultEditor : null
    readonly property bool editing: !!controller && controller.ready
    readonly property bool pending: !!controller && controller.busy
    readonly property bool modified: !!controller && controller.dirty
    readonly property color edge: shell.dark ? "#353940" : "#d9dfe6"
    readonly property color surface: shell.dark ? "#1a1c1f" : "#f5f6f8"
    readonly property color accent: shell.dark ? "#90c6ff" : "#205f99"
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(790, parent.width - 32)
    height: Math.min(640, parent.height - 32)
    padding: height < 510 ? 10 : 20
    modal: true
    focus: true
    closePolicy: modified || pending ? Popup.NoAutoClose : Popup.CloseOnEscape
    // A lock must remove text from the view without waiting for an animation.
    exit: Transition {}
    Material.accent: accent
    background: Rectangle { color: panel.shell.canvas; radius: 10; border.color: panel.edge }

    function openRow(index: int) {
        if (!controller || visible) return
        open()
        controller.load(index, body.textDocument)
    }
    function save() {
        if (submit.enabled) controller.save(destination.text)
    }
    function blockClipboard(event: var): bool {
        return event.matches(StandardKey.Copy) || event.matches(StandardKey.Cut)
            || event.matches(StandardKey.Paste) || event.matches(StandardKey.SelectAll)
            || event.key === Qt.Key_Menu || event.key === Qt.Key_Copy || event.key === Qt.Key_Cut
            || (event.modifiers & Qt.ShiftModifier) && (
                event.key === Qt.Key_Home || event.key === Qt.Key_End || event.key === Qt.Key_Left
                || event.key === Qt.Key_Right || event.key === Qt.Key_Up || event.key === Qt.Key_Down
                || event.key === Qt.Key_PageUp || event.key === Qt.Key_PageDown
                || event.key === Qt.Key_F10)
    }
    onAboutToHide: {
        // A TextField.clear() can itself be undone. Replace the whole
        // contents to retire the previous filename's edit history.
        destination.text = " "
        destination.text = ""
        if (controller) controller.clear()
    }
    Component.onDestruction: if (controller) controller.clear()

    Connections {
        target: panel.controller
        function onLoaded(suggestion) {
            destination.text = suggestion
            body.cursorPosition = 0
            body.forceActiveFocus()
        }
        function onDismissed() { if (panel.visible) panel.close() }
    }
    Shortcut { sequence: "Ctrl+S"; enabled: panel.visible; onActivated: panel.save() }
    Shortcut {
        sequence: "Ctrl+L"; context: Qt.ApplicationShortcut
        enabled: panel.visible; onActivated: backend.autoLock()
    }

    component Copy: Label {
        textFormat: Text.PlainText
        color: panel.shell.ink
        font.pixelSize: 14
        Layout.minimumWidth: 0
        elide: Text.ElideMiddle
    }
    contentItem: ColumnLayout {
        LayoutMirroring.enabled: panel.shell.rtl
        LayoutMirroring.childrenInherit: true
        spacing: panel.height < 510 ? 4 : 10
        RowLayout {
            Layout.fillWidth: true
            Copy {
                text: panel.controller && panel.controller.source ? panel.controller.source : qsTr("Edit in vault")
                Layout.fillWidth: true; font.pixelSize: 19; font.weight: Font.DemiBold
            }
            Copy {
                text: panel.pending ? (panel.editing ? qsTr("Verifying…") : qsTr("Opening…"))
                                   : panel.modified ? qsTr("Unsaved changes")
                                   : panel.editing ? qsTr("In vault") : qsTr("Unavailable")
                color: panel.shell.quiet; font.pixelSize: 13
            }
        }
        ScrollView {
            Layout.fillHeight: true; Layout.fillWidth: true
            contentWidth: availableWidth
            clip: true
            background: Rectangle { color: panel.surface; border.color: body.activeFocus ? panel.accent : panel.edge; radius: 6 }
            TextArea {
                id: body
                objectName: "privateEditorBody"
                Accessible.name: qsTr("Edit plain text in vault")
                enabled: panel.editing && !panel.pending
                textFormat: TextEdit.PlainText
                wrapMode: TextEdit.Wrap
                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
                font.family: panel.shell.mono; font.pixelSize: 15
                color: panel.shell.ink
                leftPadding: 14; rightPadding: 14; topPadding: 14; bottomPadding: 14
                topInset: 0; bottomInset: 0
                background: null
                // Do not place mouse or keyboard selections on PRIMARY, or use
                // the clipboard as an implicit plaintext export destination.
                selectByMouse: false
                Keys.onShortcutOverride: event => { if (panel.blockClipboard(event)) event.accepted = true }
                Keys.onPressed: event => { if (panel.blockClipboard(event)) event.accepted = true }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.IBeamCursor
                    acceptedButtons: Qt.AllButtons
                    onPressed: mouse => {
                        if (mouse.button === Qt.LeftButton) {
                            body.forceActiveFocus()
                            body.cursorPosition = body.positionAt(mouse.x, mouse.y)
                        }
                    }
                }
            }
        }
        Copy {
            Layout.fillWidth: true; elide: Text.ElideNone; wrapMode: Text.Wrap
            font.pixelSize: 13; color: panel.shell.quiet
            visible: panel.editing
            text: qsTr("Saves a separate file up to 1 MiB. Clipboard shortcuts are off. Locking discards unsaved edits, and typing alone doesn’t reset the vault’s idle timer.")
        }
        RowLayout {
            visible: panel.editing; Layout.fillWidth: true
            Copy { text: qsTr("Save as") }
            TextField {
                id: destination
                objectName: "privateRevisionName"
                Layout.fillWidth: true
                enabled: !panel.pending
                Accessible.name: qsTr("Filename for this revision")
                maximumLength: 255
                selectByMouse: false
                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
                Keys.onShortcutOverride: event => { if (panel.blockClipboard(event)) event.accepted = true }
                Keys.onPressed: event => { if (panel.blockClipboard(event)) event.accepted = true }
                onAccepted: panel.save()
            }
        }
        Copy {
            Layout.fillWidth: true; visible: !!text
            color: panel.shell.danger; font.pixelSize: 13; elide: Text.ElideNone; wrapMode: Text.Wrap
            text: panel.controller ? panel.controller.error : ""
        }
        RowLayout {
            Button {
                text: panel.modified ? qsTr("Discard changes") : qsTr("Close")
                enabled: !panel.pending || !panel.editing
                flat: true
                onClicked: panel.close()
            }
            Item { Layout.fillWidth: true }
            Copy { text: "Ctrl+S"; color: panel.shell.quiet; visible: panel.width >= 480 }
            AbstractButton {
                id: submit
                objectName: "saveVaultRevision"
                text: panel.controller && panel.controller.conflict ? qsTr("Save separate copy") : qsTr("Save revision")
                enabled: panel.modified && !panel.pending && destination.text.length > 0
                implicitWidth: contentItem.implicitWidth + 24
                implicitHeight: 38
                opacity: enabled ? 1 : 0.5
                hoverEnabled: true
                contentItem: Copy {
                    text: submit.text; color: "white"; font.weight: Font.DemiBold
                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: 5
                    color: submit.down || submit.hovered ? "#184e82" : "#205f99"
                    border.color: submit.visualFocus ? panel.shell.ink : "transparent"
                    border.width: 2
                }
                onClicked: panel.save()
            }
        }
    }
}
