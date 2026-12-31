import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: panel
    objectName: "shieldPanel"
    required property var shell
    readonly property var session: typeof shield !== "undefined" ? shield : null
    readonly property bool available: !!session && session.available
    readonly property bool fromLockedFile: !!session && session.fromLockedFile
    readonly property bool counting: !!session && session.program === "/usr/bin/wc"
    readonly property bool ready: available && !session.busy
    function openFor(browser: var, index: int) {
        open()
        if (available) session.selectRow(browser, index)
    }
    function formatResult(value: string): string {
        if (!counting || !value) return value
        const counts = value.trim().split(/\s+/)
        if (counts.length !== 4) return value
        return qsTr("Lines %1   ·   Words %2   ·   Bytes %3").arg(counts[0]).arg(counts[1]).arg(counts[2])
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(600, (parent ? parent.width : 600) - 40)
    height: Math.min(available ? 590 : 250, (parent ? parent.height : 590) - 40)
    padding: 22
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    exit: Transition {}
    Overlay.modal: Rectangle { color: "#75000000" }
    background: Rectangle {
        color: panel.shell.canvas
        border.color: panel.shell.outline
        radius: 16
    }
    onAboutToShow: {
        duration.currentIndex = 0
        scroll.contentY = 0
    }
    onAboutToHide: {
        if (duration.popup.visible) duration.popup.close()
        if (session) session.stop()
    }
    Component.onDestruction: if (session) session.stop()
    Connections {
        target: panel.shell
        function onVisibleChanged() { if (!panel.shell.visible) panel.close() }
    }
    Connections {
        target: typeof backend !== "undefined" ? backend : null
        ignoreUnknownSignals: true
        function onClearFields() { panel.close() }
        function onAccessEnding() { panel.close() }
    }
    Shortcut {
        sequence: "Ctrl+L"
        context: Qt.ApplicationShortcut
        enabled: panel.visible && typeof backend !== "undefined"
        onActivated: backend.autoLock()
    }
    Shortcut { sequence: "Ctrl+Q"; enabled: panel.visible; onActivated: panel.shell.close() }
    Shortcut { sequence: "Ctrl+W"; enabled: panel.visible; onActivated: panel.shell.close() }

    component Note: Label {
        Layout.minimumWidth: 0
        Layout.fillWidth: true
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        color: panel.shell.quiet
        font.pixelSize: 14
        lineHeight: 1.1
    }
    component Heading: Note {
        color: panel.shell.ink
        font.weight: Font.DemiBold
    }
    component Action: AbstractButton {
        id: action
        property bool primary: false
        hoverEnabled: true
        focusPolicy: Qt.TabFocus
        horizontalPadding: 14
        implicitWidth: contentItem.implicitWidth + 28
        implicitHeight: Math.max(38, contentItem.implicitHeight + 12)
        Accessible.name: text
        background: Rectangle {
            radius: 9
            color: action.primary && action.enabled ? panel.shell.accent : panel.shell.surface
            border.width: action.visualFocus ? 2 : 1
            border.color: action.visualFocus ? panel.shell.ink : panel.shell.outline
            Rectangle {
                anchors.fill: parent
                radius: parent.radius
                color: action.primary ? panel.shell.buttonInk : panel.shell.ink
                opacity: action.down ? 0.15 : action.hovered && action.enabled ? 0.08 : 0
            }
        }
        contentItem: Label {
            text: action.text
            textFormat: Text.PlainText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: !action.enabled ? panel.shell.quiet : action.primary ? panel.shell.buttonInk : panel.shell.ink
            font.pixelSize: 14
            font.weight: Font.DemiBold
        }
    }
    contentItem: ColumnLayout {
        LayoutMirroring.enabled: panel.shell.rtl
        LayoutMirroring.childrenInherit: true
        spacing: 13
        RowLayout {
            spacing: 10
            Glyph { name: "lock"; ink: panel.shell.accent }
            Heading {
                text: qsTr("Prokyon Shield")
                font.pixelSize: 20
                Accessible.role: Accessible.Heading
            }
            IconButton {
                objectName: "closeShield"
                glyph: "close"
                ink: panel.shell.ink
                text: qsTr("Close and end access")
                onClicked: panel.close()
            }
        }
        Note {
            text: panel.session?.lockdown ? qsTr("Shield is disabled during lockdown.")
                : panel.available
                ? qsTr("Local tools, including AI tools, need your approval for each file. Each run gets one read-only copy. Other apps keep their existing access.")
                : qsTr("Shield requires Bubblewrap and a build with libseccomp. No tools can run here.")
        }
        Flickable {
            id: scroll
            Layout.fillHeight: true
            Layout.fillWidth: true
            contentWidth: width
            contentHeight: body.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            ColumnLayout {
                id: body
                width: scroll.width - 12
                spacing: 10
                visible: panel.available
                RowLayout {
                    spacing: 12
                    ColumnLayout {
                        Layout.fillWidth: true
                        Heading {
                            text: panel.fromLockedFile ? qsTr("Unlocked") + " · " + qsTr("Read-only") : qsTr("File")
                        }
                        Note {
                            objectName: "shieldDocument"
                            text: panel.session?.document || qsTr("One local file, up to 64 MiB")
                        }
                    }
                    Action {
                        objectName: "chooseShieldFile"
                        visible: !panel.fromLockedFile
                        enabled: visible && panel.ready
                        text: qsTr("Choose file")
                        onClicked: panel.session.pick(false)
                    }
                }
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: panel.shell.outline }
                RowLayout {
                    spacing: 12
                    ColumnLayout {
                        Layout.fillWidth: true
                        Heading { text: panel.counting ? qsTr("Word count") : qsTr("Local tool") }
                        Note {
                            objectName: "shieldProgram"
                            text: panel.session?.program || ""
                        }
                    }
                    Action {
                        objectName: "chooseShieldTool"
                        enabled: panel.ready
                        text: qsTr("Choose tool")
                        onClicked: panel.session.pick(true)
                    }
                }
                Note {
                    text: panel.counting
                        ? qsTr("Shows lines, words and bytes. Choose a native command-line tool for a different task.")
                        : qsTr("Use a tool you trust. It receives /input/document as its only argument and can print the file contents here.")
                }
                Action {
                    visible: !panel.counting
                    enabled: panel.ready
                    text: qsTr("Use word count")
                    onClicked: panel.session.wordCount()
                }
                RowLayout {
                    Heading { text: qsTr("Time limit") }
                    ComboBox {
                        id: duration
                        objectName: "shieldTimeLimit"
                        enabled: panel.ready
                        Accessible.name: qsTr("Time limit")
                        model: [qsTr("30 seconds"), qsTr("2 minutes"), qsTr("5 minutes")]
                    }
                }
                Note {
                    text: qsTr("No network, personal folders or clipboard. Access ends when the tool exits, time runs out, you close this panel or you lock Prokyon.")
                }
                Heading {
                    visible: output.visible
                    text: qsTr("Tool output")
                }
                Note {
                    id: output
                    objectName: "shieldOutput"
                    text: panel.formatResult(panel.session?.result || "")
                    visible: text.length > 0
                    font.family: panel.shell.mono
                    color: panel.shell.ink
                    onTextChanged: if (visible) Qt.callLater(function() {
                        scroll.contentY = Math.max(0, Math.min(output.y - 30, scroll.contentHeight - scroll.height))
                    })
                }
            }
        }
        Note {
            objectName: "shieldStatus"
            text: panel.session?.status || ""
            visible: text.length > 0
            color: panel.session?.error ? panel.shell.danger : panel.shell.ink
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            Action {
                text: qsTr("Close")
                onClicked: panel.close()
            }
            Action {
                objectName: "stopShield"
                visible: panel.available && (panel.session.busy || panel.session.document.length > 0 || !panel.counting)
                text: panel.session?.active ? qsTr("Stop") : qsTr("Clear")
                onClicked: panel.session.stop()
            }
            Action {
                objectName: "runShield"
                visible: panel.available && !panel.session.active && !panel.session.result
                enabled: panel.ready && panel.session.canGrant
                primary: true
                text: qsTr("Allow once")
                onClicked: panel.session.grant([30, 120, 300][duration.currentIndex])
            }
        }
    }
}
