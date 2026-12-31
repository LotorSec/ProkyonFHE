pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: panel
    objectName: "sharingPanel"
    required property var shell
    required property var session
    readonly property bool available: !!session && session.available
    readonly property bool idle: available && !session.busy
    readonly property bool done: available && session.done
    readonly property bool send: available && session.mode === "send"
    readonly property bool receive: available && session.mode === "receive"
    readonly property bool generate: available && session.mode === "generate"
    readonly property bool editable: idle && !done
    readonly property bool compact: width < 480

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(560, (parent ? parent.width : 600) - 32)
    height: Math.min(690, (parent ? parent.height : 730) - 36)
    modal: true
    focus: true
    padding: compact ? 14 : 20
    closePolicy: Popup.CloseOnEscape
    exit: Transition {}
    Overlay.modal: Rectangle { color: "#75000000" }
    background: Rectangle { color: panel.shell.canvas; border.color: panel.shell.outline; radius: 17 }

    function forget() {
        secret.reset()
        repeat.reset()
        verified.checked = false
    }
    function begin(mode) {
        forget()
        if (session) session.begin(mode)
        scroller.contentY = 0
    }
    function openFor(browser, index, receive = false) {
        panel.open()
        if (panel.available) panel.session.selectFile(browser, index, receive)
    }
    function submit() {
        if (generate && !identityChoice.ready) return
        if (session.submit(send && verified.checked ? session.fingerprint : "", secret.value, repeat.value))
            forget()
    }
    onAboutToShow: begin("send")
    onClosed: {
        forget()
        if (session) session.clear()
    }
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
    Shortcut { sequence: "Ctrl+L"; enabled: panel.visible && typeof backend !== "undefined"; onActivated: { panel.close(); backend.autoLock() } }
    Shortcut { sequence: "Ctrl+Q"; enabled: panel.visible; onActivated: panel.shell.close() }
    Shortcut { sequence: "Ctrl+W"; enabled: panel.visible; onActivated: panel.shell.close() }

    // This notification outlives the sheet, including a lock that cleared
    // the selections just as publication completed.
    Popup {
        objectName: "sharingReport"
        parent: Overlay.overlay
        visible: panel.available && !!panel.session.report
            && panel.shell.visible && !panel.shell.modalOpen && !panel.visible
        width: Math.min(560, parent ? parent.width - 32 : 560)
        x: parent ? (parent.width - width) / 2 : 0
        y: parent ? Math.max(12, parent.height - height - 56) : 0
        padding: 14
        closePolicy: Popup.NoAutoClose
        background: Rectangle { color: panel.shell.surface; border.color: panel.shell.outline; radius: 12 }
        contentItem: RowLayout {
            Note {
                text: panel.available ? panel.session.report : ""
                color: panel.shell.ink
                wrapMode: Text.Wrap
            }
            IconButton {
                objectName: "dismissSharingReport"
                text: qsTr("Dismiss")
                glyph: "close"
                ink: panel.shell.quiet
                onClicked: panel.session.dismissReport()
            }
        }
    }

    component Note: Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        font.pixelSize: 14
        lineHeight: 1.12
        color: panel.shell.quiet
    }
    component Action: AbstractButton {
        id: control
        property bool primary: false
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.preferredWidth: 1
        implicitHeight: Math.max(40, contentItem.implicitHeight + 14)
        horizontalPadding: 9
        focusPolicy: Qt.TabFocus
        hoverEnabled: true
        enabled: panel.editable
        Accessible.name: text
        background: Rectangle {
            radius: 9
            color: control.primary && control.enabled ? panel.shell.accent
                : control.hovered && control.enabled ? panel.shell.accentFill : panel.shell.surface
            border.width: control.visualFocus ? 2 : 1
            border.color: control.visualFocus ? panel.shell.ink : panel.shell.outline
            opacity: control.down ? 0.8 : 1
        }
        contentItem: Label {
            text: control.text
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font.pixelSize: 14
            font.weight: Font.DemiBold
            color: !control.enabled ? panel.shell.quiet : control.primary ? panel.shell.buttonInk : panel.shell.ink
        }
    }
    component Mode: Action {
        required property string value
        objectName: "sharing-" + value
        primary: panel.available && panel.session.mode === value
        enabled: panel.idle
        Accessible.role: Accessible.PageTab
        Accessible.selected: primary
        onClicked: panel.begin(value)
    }
    component Secret: ColumnLayout {
        id: field
        required property string label
        property alias value: password.text
        property alias editor: password
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        spacing: 4
        function reset() {
            password.text = " "
            password.text = ""
        }
        Note { text: field.label; color: panel.shell.ink }
        TextField {
            id: password
            objectName: field.objectName + "Field"
            Accessible.name: field.label
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            implicitHeight: 42
            maximumLength: 255
            font.pixelSize: 15
            color: panel.shell.ink
            echoMode: TextInput.Password
            passwordMaskDelay: 0
            passwordCharacter: "•"
            selectByMouse: false
            inputMethodHints: Qt.ImhSensitiveData | Qt.ImhHiddenText | Qt.ImhNoPredictiveText
            rightPadding: 48
            leftPadding: 10
            LayoutMirroring.enabled: false
            enabled: panel.editable
            Keys.onPressed: event => {
                if (event.matches(StandardKey.Copy) || event.matches(StandardKey.Cut))
                    event.accepted = true
            }
            background: Rectangle {
                color: panel.shell.surface
                border.color: password.activeFocus ? panel.shell.accent : panel.shell.outline
                radius: 9
            }
            IconButton {
                id: peek
                anchors.right: parent.right
                anchors.rightMargin: 5
                anchors.verticalCenter: parent.verticalCenter
                ink: panel.shell.quiet
                text: qsTr("Hold to show passphrase")
                glyph: pressed ? "eyeOff" : "eye"
            }
        }
        Note {
            visible: peek.pressed && panel.shell.active && password.length > 0
            text: visible ? password.text : ""
            font.family: panel.shell.mono
            wrapMode: Text.WrapAnywhere
            Accessible.ignored: true
        }
    }

    contentItem: ColumnLayout {
        spacing: 12
        LayoutMirroring.enabled: panel.shell.rtl
        LayoutMirroring.childrenInherit: true
        Accessible.role: Accessible.Dialog
        Accessible.name: title.text
        RowLayout {
            Layout.fillWidth: true
            Note {
                id: title
                text: qsTr("Encrypted sharing")
                color: panel.shell.ink
                font.pixelSize: 21
                font.weight: Font.DemiBold
            }
            IconButton {
                objectName: "sharingClose"
                text: panel.available && !panel.idle ? qsTr("Cancel") : qsTr("Close")
                glyph: "close"
                ink: panel.shell.quiet
                onClicked: panel.close()
            }
        }
        RowLayout {
            visible: panel.available
            Layout.fillWidth: true
            spacing: 6
            Mode { value: "send"; text: qsTr("Send") }
            Mode { value: "receive"; text: qsTr("Receive") }
            Mode { value: "generate"; text: qsTr("Create keys") }
        }
        Note {
            visible: !panel.available
            text: qsTr("Sharing requires the verified age helper included in the Linux desktop build.")
        }
        Flickable {
            id: scroller
            visible: panel.available
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: form.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { }
            ColumnLayout {
                id: form
                width: scroller.width - 10
                spacing: 10
                Note {
                    visible: !panel.done
                    text: panel.send ? qsTr("Create a package for one person. Ask for their public key file first. Prokyon keeps the original and sends nothing over the network.")
                        : panel.receive ? qsTr("Use your encrypted identity and passphrase to save a readable copy. Verify the sender separately before opening it.")
                        : qsTr("Create a receiving identity with ML-KEM-768 and X25519. Send only the public text file. Keep your private identity and passphrase separate.")
                }
                Action {
                    objectName: "sharingSource"
                    visible: !panel.generate && !panel.done
                    text: panel.send ? (panel.session.source.length ? qsTr("Choose another local file") : qsTr("Choose local file")) : qsTr("Choose encrypted package")
                    onClicked: panel.session.chooseSource()
                }
                Note {
                    visible: text.length !== 0
                    text: panel.available ? panel.session.source : ""
                    color: panel.shell.ink
                    wrapMode: Text.WrapAnywhere
                }
                Action {
                    objectName: "sharingKey"
                    visible: !panel.generate && !panel.done
                    text: panel.send ? qsTr("Choose recipient’s public key") : qsTr("Choose my private identity")
                    onClicked: {
                        verified.checked = false
                        secret.reset()
                        panel.session.chooseKey()
                    }
                }
                Note {
                    visible: !panel.done && text.length !== 0
                    text: panel.available ? panel.session.keyPath : ""
                    color: panel.shell.ink
                    wrapMode: Text.WrapAnywhere
                }
                Note {
                    visible: panel.send && panel.session.fingerprint.length > 0 && !panel.done
                    text: panel.available && panel.session.hybrid ? qsTr("Hybrid · ML-KEM-768 + X25519")
                        : qsTr("Classic X25519 · No post-quantum key exchange")
                    color: panel.available && panel.session.hybrid ? panel.shell.ink : panel.shell.danger
                }
                Note {
                    visible: panel.available && panel.session.fingerprint.length > 0
                    text: panel.available ? qsTr("Public key fingerprint (SHA-256)") + "\n" + panel.session.fingerprint : ""
                    wrapMode: Text.WrapAnywhere
                    font.family: panel.shell.mono
                    font.pixelSize: 13
                    color: panel.shell.ink
                }
                CheckBox {
                    id: verified
                    objectName: "sharingVerified"
                    visible: panel.send && !panel.done && panel.session.fingerprint.length > 0
                    enabled: panel.editable
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: qsTr("I confirmed this fingerprint with the recipient through a separate trusted channel.")
                    contentItem: Label {
                        text: verified.text
                        color: panel.shell.ink
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        leftPadding: verified.indicator.width + 9
                        verticalAlignment: Text.AlignVCenter
                        font.pixelSize: 14
                    }
                }
                Action {
                    objectName: "sharingDestination"
                    visible: !panel.done
                    text: panel.generate ? qsTr("Choose a private folder for both keys") : qsTr("Choose destination folder")
                    onClicked: panel.session.chooseDestination()
                }
                Note {
                    visible: panel.available && panel.session.output.length > 0
                    text: panel.available ? panel.session.output + (panel.generate ? "\n+ Prokyon-public.txt" : "") : ""
                    wrapMode: Text.WrapAnywhere
                    color: panel.shell.ink
                }
                PassphraseChoice {
                    id: identityChoice
                    objectName: "sharingPassphrase"
                    shell: panel.shell
                    field: secret.editor
                    confirmation: repeat.editor
                    creating: panel.generate && !panel.done
                    enabled: panel.editable
                }
                Secret {
                    id: secret
                    objectName: "sharingPassword"
                    visible: !panel.send && !panel.done
                    label: panel.generate ? qsTr("New passphrase · 15 characters minimum") : qsTr("Private identity passphrase")
                }
                Secret {
                    id: repeat
                    objectName: "sharingRepeat"
                    visible: panel.generate && !panel.done
                    label: qsTr("Repeat passphrase")
                }
            }
        }
        Note {
            objectName: "sharingNote"
            visible: text.length > 0
            text: panel.available ? panel.session.note : ""
            color: panel.available && panel.session.failed ? panel.shell.danger
                : panel.done ? panel.shell.success : panel.shell.ink
        }
        Action {
            visible: panel.available
            objectName: "sharingSubmit"
            primary: true
            enabled: panel.done || (panel.available && panel.session.ready && (panel.send ? verified.checked
                     : secret.value.length > 0 && (!panel.generate || identityChoice.ready)))
            text: panel.done ? qsTr("Done") : panel.send ? qsTr("Create encrypted copy")
                : panel.receive ? qsTr("Save readable copy") : qsTr("Create key pair")
            onClicked: panel.done ? panel.close() : panel.submit()
        }
    }
}
