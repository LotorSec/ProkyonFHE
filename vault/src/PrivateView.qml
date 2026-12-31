pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: panel
    objectName: "privateView"
    required property var shell
    readonly property var viewer: backend.privateView
    readonly property bool asking: viewer.prompting
    readonly property bool showing: !viewer.busy && !!viewer.fileName
    readonly property string vault: backend.currentVault.name || (backend.selectedId ? backend.label : qsTr("Personal"))

    function begin() {
        if (!visible && viewer.begin()) open()
    }
    function forget() {
        // Replace the whole value to also discard TextInput's undo history.
        password.text = " "
        password.text = ""
    }
    function submit() {
        if (!unlock.enabled) return
        viewer.unlock(password.text)
        forget()
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(asking ? 500 : 790, shell.width - 40)
    height: asking ? implicitHeight : Math.min(640, shell.height - 40)
    padding: 20
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    exit: Transition {}
    Overlay.modal: Rectangle { color: "#75000000" }
    background: Rectangle { radius: 14; color: panel.shell.canvas; border.color: panel.shell.outline }
    onOpened: password.forceActiveFocus()
    onAboutToHide: forget()
    onClosed: viewer.stop()
    Component.onDestruction: if (viewer) viewer.stop()

    Connections {
        target: panel.viewer
        function onChanged() {
            if (!panel.viewer.active) {
                panel.forget()
                if (panel.visible) panel.close()
            } else if (panel.visible && !panel.viewer.busy) {
                if (panel.asking) password.forceActiveFocus()
                else if (panel.showing) {
                    body.positionViewAtBeginning()
                    body.forceActiveFocus()
                } else files.forceActiveFocus()
            }
        }
    }
    Connections {
        target: panel.shell
        function onVisibleChanged() { if (!panel.shell.visible) panel.viewer.stop() }
    }
    Shortcut { sequence: "Ctrl+L"; context: Qt.ApplicationShortcut; enabled: panel.visible; onActivated: backend.autoLock() }
    Shortcut { sequence: "Ctrl+Q"; enabled: panel.visible; onActivated: panel.shell.close() }
    Shortcut { sequence: "Ctrl+W"; enabled: panel.visible; onActivated: panel.shell.close() }
    Shortcut { sequence: "Backspace"; enabled: panel.visible && back.visible && back.enabled; onActivated: panel.viewer.back() }

    component Copy: Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        textFormat: Text.PlainText
        color: panel.shell.ink
        font.pixelSize: 14
        elide: Text.ElideMiddle
    }
    component Hint: Copy {
        color: panel.shell.quiet
        elide: Text.ElideNone
        wrapMode: Text.Wrap
        lineHeight: 1.2
    }

    contentItem: ColumnLayout {
        spacing: 12
        LayoutMirroring.enabled: panel.shell.rtl
        LayoutMirroring.childrenInherit: true
        Accessible.role: Accessible.Dialog
        Accessible.name: qsTr("Private view")

        RowLayout {
            Layout.fillWidth: true
            Glyph { name: "eye"; ink: panel.shell.accent; pixels: 22 }
            Copy { text: qsTr("Private view"); font.pixelSize: 21; font.weight: Font.DemiBold }
            Copy {
                Layout.fillWidth: false
                text: qsTr("Read only")
                color: panel.shell.quiet
            }
            IconButton {
                objectName: "closePrivateView"
                glyph: "close"; ink: panel.shell.quiet; text: qsTr("Close private view")
                onClicked: panel.close()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            IconButton {
                id: back
                objectName: "privateViewBack"
                glyph: "back"; ink: panel.shell.ink; text: qsTr("Back")
                reflect: panel.shell.rtl
                visible: !panel.asking && (!!panel.viewer.folder || !!panel.viewer.fileName)
                enabled: !panel.viewer.busy
                onClicked: panel.viewer.back()
            }
            Copy {
                text: panel.viewer.fileName || (panel.vault + (panel.viewer.folder ? " / " + panel.viewer.folder : ""))
                font.weight: Font.DemiBold
                font.pixelSize: 16
            }
        }
        Hint {
            visible: panel.asking
            text: qsTr("Choose one text or Markdown note to read here. The vault stays unmounted. Private view closes after five minutes.")
        }
        TextField {
            id: password
            objectName: "privateViewPassword"
            Layout.fillWidth: true
            visible: panel.asking
            enabled: panel.asking && !panel.viewer.busy && panel.viewer.available && !backend.unlockWait
            placeholderText: qsTr("Vault passphrase")
            Accessible.name: placeholderText
            echoMode: TextInput.Password
            passwordMaskDelay: 0
            inputMethodHints: Qt.ImhHiddenText | Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
            maximumLength: 256
            onAccepted: panel.submit()
            background: Rectangle {
                implicitHeight: 46
                color: panel.shell.canvas; radius: 8
                border.width: password.activeFocus ? 2 : 1
                border.color: password.activeFocus ? panel.shell.accent : panel.shell.quiet
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !panel.asking
            color: panel.shell.surface
            radius: 8
            border.color: panel.shell.outline

            ListView {
                id: files
                objectName: "privateViewFiles"
                anchors.fill: parent
                anchors.margins: 6
                visible: !panel.showing && !panel.viewer.busy
                clip: true
                model: panel.viewer.entries
                ScrollBar.vertical: ScrollBar {}
                Keys.onReturnPressed: panel.viewer.choose(currentIndex)
                Keys.onEnterPressed: panel.viewer.choose(currentIndex)
                Keys.onSpacePressed: panel.viewer.choose(currentIndex)
                delegate: AbstractButton {
                    id: row
                    required property int index
                    required property var modelData
                    width: files.width - 12
                    height: 44
                    enabled: modelData.supported
                    hoverEnabled: true
                    focusPolicy: Qt.NoFocus
                    Accessible.name: modelData.name
                    onClicked: {
                        files.currentIndex = index
                        panel.viewer.choose(index)
                    }
                    background: Rectangle {
                        color: row.hovered || row.ListView.isCurrentItem ? panel.shell.accentFill : "transparent"
                        border.color: files.activeFocus && row.ListView.isCurrentItem ? panel.shell.accent : "transparent"
                        radius: 6
                    }
                    contentItem: RowLayout {
                        spacing: 10
                        Glyph {
                            Layout.leftMargin: 10
                            name: row.modelData.folder ? "folder" : "document"
                            ink: row.enabled ? panel.shell.accent : panel.shell.quiet
                        }
                        Copy { text: row.modelData.name; color: row.enabled ? panel.shell.ink : panel.shell.quiet }
                        Copy {
                            visible: !row.enabled
                            Layout.fillWidth: false
                            Layout.rightMargin: 10
                            color: panel.shell.quiet
                            text: qsTr("No preview")
                        }
                        Glyph { visible: row.enabled; name: "chevron"; ink: panel.shell.quiet; Layout.rightMargin: 10 }
                    }
                }
            }
            // Labels have no selection or clipboard behavior. Only visible
            // blocks of plain text are laid out, including for Markdown.
            ListView {
                id: body
                objectName: "privateViewNote"
                visible: panel.showing
                anchors.fill: parent
                anchors.margins: 14
                LayoutMirroring.enabled: false
                clip: true
                model: panel.viewer.blocks
                ScrollBar.vertical: ScrollBar {}
                // A single block can be taller than the viewport.
                function scrollBy(amount: real) {
                    contentY = Math.max(originY, Math.min(originY + contentHeight - height, contentY + amount))
                }
                Keys.onPressed: event => {
                    switch (event.key) {
                    case Qt.Key_Up: scrollBy(-36); break
                    case Qt.Key_Down: scrollBy(36); break
                    case Qt.Key_PageUp: scrollBy(-height + 36); break
                    case Qt.Key_PageDown: scrollBy(height - 36); break
                    case Qt.Key_Home: positionViewAtBeginning(); break
                    case Qt.Key_End: positionViewAtEnd(); break
                    default: return
                    }
                    event.accepted = true
                }
                delegate: Label {
                    required property string modelData
                    width: body.width - 12
                    text: modelData || " "
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                    font.family: panel.shell.mono
                    font.pixelSize: 15
                    color: panel.shell.ink
                }
            }
            Hint {
                anchors.centerIn: parent
                visible: panel.viewer.busy || (panel.showing ? !body.count : !files.count)
                text: panel.viewer.busy ? qsTr("Opening…") : panel.showing ? qsTr("Empty note") : qsTr("Empty folder")
            }
        }
        Hint {
            objectName: "privateViewError"
            visible: !!text
            color: panel.shell.danger
            text: panel.asking && backend.unlockWait ? qsTr("Try again in %1 s.").arg(backend.unlockWait) : panel.viewer.error
        }
        RowLayout {
            Layout.fillWidth: true
            Hint {
                visible: !panel.asking
                text: panel.showing ? qsTr("Plain text · Read only") : qsTr("UTF-8 .txt, .md or .markdown files up to 1 MiB")
            }
            Item { visible: panel.asking; Layout.fillWidth: true }
            Button {
                text: panel.asking ? qsTr("Cancel") : qsTr("Close private view")
                onClicked: panel.close()
            }
            Button {
                id: unlock
                objectName: "privateViewUnlock"
                visible: panel.asking
                highlighted: true
                text: panel.viewer.busy ? qsTr("Opening…") : qsTr("View files")
                enabled: password.enabled && password.length > 0
                onClicked: panel.submit()
            }
        }
    }
}
