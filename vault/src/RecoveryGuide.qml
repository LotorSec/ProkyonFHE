import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The offline recovery guide. It is static text: it reads no vault, file or key details.
Popup {
    id: guide
    objectName: "recoveryGuide"
    required property var shell
    // The C++ PDF writer. Without it the guide is still readable on screen.
    property var exporter: typeof recoveryExport !== "undefined" ? recoveryExport : null
    property string status: ""
    property bool failed: false

    readonly property string heading: qsTr("Prokyon recovery guide")
    readonly property string intro: qsTr("Keep this with your offline recovery materials. Do not write passphrases, keys, file names or folder locations on it.")
    readonly property var sections: [
        {
            heading: qsTr("Gather"),
            steps: [
                qsTr("A Linux computer with Prokyon, using a Linux drive that keeps private file permissions."),
                qsTr("The backup: a complete version folder whose name starts with v1-. On a backup drive, look in Prokyon Recovery. Do not rename or edit its files."),
                qsTr("Your original vault passphrase. It cannot be reset."),
                qsTr("For any .age file inside the vault, its separate file passphrase."),
                qsTr("For Resilient files, export the .pqk intact and open it with a separately stored .pqkey and that key’s passphrase.")
            ]
        },
        {
            heading: qsTr("Know your backup format"),
            steps: [
                qsTr("Standard: use the public verification key, Verify-….prokyon-key, from a copy you trust."),
                qsTr("Ninefold: use the private recovery file, Recovery-….prokyon-key, saved for that version. It is not encrypted, so keep it apart from the backup. At least five of nine pieces must be intact.")
            ]
        },
        {
            heading: qsTr("Recover"),
            steps: [
                qsTr("Open Protection and choose Import version. If this computer already lists the version, you can choose Restore instead."),
                qsTr("For import, choose the version folder and matching .prokyon-key file. For Restore, only Ninefold needs a key file. Choose a private folder outside the backup."),
                qsTr("Choose Open restored vault and unlock it with the original passphrase."),
                qsTr("Open the documents you need and check their contents. Then lock the restored vault."),
                qsTr("If anything fails, keep the backup unchanged and try another version or copy.")
            ]
        },
        {
            heading: qsTr("Yearly drill record (fill in by hand)"),
            steps: [
                qsTr("Date: ________ · Prokyon version: ________ · Format: Standard / Ninefold"),
                qsTr("Computer: this one / another one · Documents opened and matched: yes / no")
            ]
        }
    ]
    readonly property string footer: qsTr("Written for Prokyon %1. Save a new copy when your recovery setup changes.").arg(Qt.application.version)

    function savePdf() {
        if (!exporter || exporter.busy) return
        status = ""
        failed = false
        exporter.exportPdf(qsTr("Choose a folder for the recovery guide"), heading, intro, sections, footer)
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(640, (parent ? parent.width : 640) - 48)
    height: Math.min(720, (parent ? parent.height : 720) - 40)
    padding: 22
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: "#75000000" }
    background: Rectangle { color: guide.shell.canvas; border.color: guide.shell.outline; radius: 17 }

    onAboutToShow: {
        status = ""
        failed = false
    }
    onOpened: {
        scroller.contentY = 0
        scroller.forceActiveFocus(Qt.TabFocusReason)
    }
    onClosed: if (exporter) exporter.cancel()

    Connections {
        target: guide.exporter
        ignoreUnknownSignals: true
        function onSaved(fileName) {
            guide.failed = false
            guide.status = qsTr("Saved %1 in the folder you chose. Open it in a PDF viewer to print it.").arg(fileName)
        }
        function onFailed() {
            guide.failed = true
            guide.status = qsTr("The guide could not be saved. Choose a folder you can write to and try again.")
        }
    }
    Connections {
        target: typeof backend !== "undefined" ? backend : null
        ignoreUnknownSignals: true
        function onClearFields() { guide.close() }
    }

    // The window's own shortcuts are off while a dialog is open.
    Shortcut { sequence: "Ctrl+L"; enabled: guide.visible && typeof backend !== "undefined"; onActivated: backend.autoLock() }
    Shortcut { sequence: "Ctrl+Q"; enabled: guide.visible; onActivated: guide.shell.close() }
    Shortcut { sequence: "Ctrl+W"; enabled: guide.visible; onActivated: guide.shell.close() }

    component Body: Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        lineHeight: 1.12
        color: guide.shell.ink
        font.pixelSize: 14
    }

    contentItem: ColumnLayout {
        spacing: 14
        LayoutMirroring.enabled: guide.shell.rtl
        LayoutMirroring.childrenInherit: true

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Glyph { name: "document"; ink: guide.shell.accent }
            Body {
                text: guide.heading
                font.pixelSize: 20
                font.weight: Font.DemiBold
                Accessible.role: Accessible.Heading
            }
            IconButton {
                objectName: "recoveryGuideClose"
                text: qsTr("Close")
                glyph: "close"
                ink: guide.shell.quiet
                onClicked: guide.close()
            }
        }

        Flickable {
            id: scroller
            objectName: "recoveryGuideText"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: page.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            activeFocusOnTab: true
            Accessible.role: Accessible.Pane
            Accessible.name: guide.heading
            ScrollBar.vertical: ScrollBar { id: bar }
            function scrollBy(amount) {
                contentY = Math.max(0, Math.min(contentHeight - height, contentY + amount))
            }
            Keys.onUpPressed: scrollBy(-40)
            Keys.onDownPressed: scrollBy(40)
            Keys.onPressed: event => {
                if (event.key === Qt.Key_PageUp) scrollBy(-height * 0.9)
                else if (event.key === Qt.Key_PageDown) scrollBy(height * 0.9)
                else return
                event.accepted = true
            }

            ColumnLayout {
                id: page
                width: scroller.width - 16
                x: guide.shell.rtl ? 16 : 0
                spacing: 10
                Body { text: guide.intro; color: guide.shell.quiet }
                Repeater {
                    model: guide.sections
                    delegate: ColumnLayout {
                        id: section
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 7
                        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: guide.shell.outline }
                        Body {
                            text: section.modelData.heading
                            font.pixelSize: 16
                            font.weight: Font.DemiBold
                            Accessible.role: Accessible.Heading
                        }
                        Repeater {
                            model: section.modelData.steps
                            delegate: RowLayout {
                                id: step
                                required property string modelData
                                required property int index
                                Layout.fillWidth: true
                                spacing: 8
                                Body {
                                    Layout.fillWidth: false
                                    Layout.preferredWidth: 18
                                    Layout.alignment: Qt.AlignTop
                                    text: step.index + 1 + "."
                                    color: guide.shell.quiet
                                    Accessible.ignored: true
                                }
                                Body { text: step.modelData }
                            }
                        }
                    }
                }
                Body { text: guide.footer; color: guide.shell.quiet; font.pixelSize: 12 }
            }
        }

        Body {
            objectName: "recoveryGuideStatus"
            visible: text.length > 0
            text: guide.status
            color: guide.failed ? guide.shell.danger : guide.shell.success
            Accessible.role: Accessible.AlertMessage
            Accessible.name: text
        }

        AbstractButton {
            id: save
            objectName: "recoveryGuideSave"
            visible: guide.exporter !== null
            enabled: visible && !guide.exporter.busy
            Layout.fillWidth: true
            implicitHeight: Math.max(40, contentItem.implicitHeight + 12)
            horizontalPadding: 14
            focusPolicy: Qt.TabFocus
            hoverEnabled: true
            text: qsTr("Save printable PDF")
            Accessible.name: text
            onClicked: guide.savePdf()
            Keys.onReturnPressed: clicked()
            background: Rectangle {
                radius: 10
                color: save.enabled ? guide.shell.accent : guide.shell.canvas
                border.width: save.visualFocus ? 2 : 1
                border.color: save.visualFocus ? guide.shell.ink : save.enabled ? guide.shell.accent : guide.shell.outline
                opacity: save.down ? 0.8 : save.hovered ? 0.9 : 1
            }
            contentItem: Label {
                text: save.text
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                font.pixelSize: 14
                font.weight: Font.DemiBold
                color: save.enabled ? guide.shell.buttonInk : guide.shell.quiet
            }
        }
    }
}
