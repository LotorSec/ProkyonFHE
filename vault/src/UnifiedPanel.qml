import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: panel
    objectName: "unifiedPanel"
    required property var shell
    required property var session
    readonly property bool hasDocument: session.phase !== "empty"
    readonly property bool fileTotal: session.fileName.length > 0
    readonly property bool compact: width < 520
    readonly property bool idle: !session.busy
    readonly property bool ready: session.phase === "ready"
    Layout.minimumWidth: 0
    spacing: compact ? 12 : 16

    component Note: Label {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
        color: panel.shell.quiet
        font.pixelSize: panel.compact ? 13 : 14
        lineHeight: 1.12
    }
    component Heading: Note {
        font.weight: Font.DemiBold
        font.pixelSize: 16
        color: panel.shell.ink
    }
    component Action: AbstractButton {
        id: control
        property bool primary: false
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Layout.minimumWidth: 0
        implicitHeight: Math.max(40, contentItem.implicitHeight + 14)
        focusPolicy: Qt.TabFocus
        horizontalPadding: 10
        hoverEnabled: true
        enabled: panel.idle
        Accessible.name: text
        background: Rectangle {
            radius: 10
            color: control.primary && control.enabled ? panel.shell.accent
                : control.hovered && control.enabled ? panel.shell.accentFill : panel.shell.canvas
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
            color: !control.enabled ? panel.shell.quiet
                : control.primary ? panel.shell.buttonInk : panel.shell.ink
        }
    }
    component Metric: ColumnLayout {
        required property string label
        required property string value
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Layout.minimumWidth: 0
        spacing: 4
        Note { text: parent.label; font.pixelSize: 12 }
        Heading { text: parent.value; font.pixelSize: panel.compact ? 14 : 16 }
    }
    component Calculation: Action {
        required property string operation
        objectName: "unifiedOp-" + operation
        primary: panel.session.operation === operation
        Accessible.role: Accessible.RadioButton
        Accessible.checked: primary
        onClicked: panel.session.operation = operation
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 10
        Glyph { name: "document"; ink: panel.shell.accent; pixels: 25 }
        Heading { text: qsTr("Local preview"); font.pixelSize: panel.compact ? 19 : 23 }
    }
    Note {
        text: panel.session.lockdown ? qsTr("Compute is unavailable during lockdown.")
            : panel.session.privateMode
                ? qsTr("Leaving this page or locking clears the temporary copy, keys and answer.")
                : qsTr("Try a generated example or choose Private Compute to total a local JSON file.")
    }
    RowLayout {
        visible: !panel.session.lockdown
        Layout.fillWidth: true
        spacing: 8
        Action {
            objectName: "unifiedStandard"
            text: qsTr("Standard")
            primary: !panel.session.privateMode
            Accessible.role: Accessible.PageTab
            Accessible.selected: primary
            enabled: panel.session.privateMode || panel.idle
            onClicked: panel.session.privateMode = false
        }
        Action {
            objectName: "unifiedPrivate"
            text: qsTr("Private Compute")
            primary: panel.session.privateMode
            Accessible.role: Accessible.PageTab
            Accessible.selected: primary
            onClicked: panel.session.privateMode = true
        }
    }
    Rectangle {
        visible: !panel.session.lockdown
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        implicitHeight: body.implicitHeight + 2 * body.anchors.margins
        radius: 16
        color: panel.shell.surface
        border.color: panel.shell.outline
        ColumnLayout {
            id: body
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.margins: panel.compact ? 14 : 18
            spacing: 12
            Heading {
                text: panel.fileTotal ? panel.session.fileName
                    : panel.hasDocument ? qsTr("Generation %1").arg(panel.session.generation)
                    : panel.session.privateMode ? qsTr("Total a file of integers") : qsTr("Start with an example")
            }
            Note {
                visible: !panel.hasDocument && panel.session.privateMode
                text: qsTr("Choose a .json array of 8–4,096 integers from 0 to 65,535, up to 512 KiB. Prokyon reads the plaintext once and encrypts a temporary copy. The original stays unchanged.")
            }
            Action {
                objectName: "unifiedChooseFile"
                visible: !panel.hasDocument && panel.session.privateMode
                text: qsTr("Choose file for encrypted sum")
                primary: true
                onClicked: panel.session.chooseFile()
            }
            Note {
                visible: !panel.hasDocument && !panel.session.privateMode
                text: qsTr("Encrypt a table of numbers and split it into nine pieces. Five are needed to recover the document.")
            }
            Action {
                objectName: "unifiedCreate"
                visible: !panel.hasDocument
                text: qsTr("Create encrypted example")
                primary: !panel.session.privateMode
                onClicked: panel.session.request("create")
            }
            RowLayout {
                visible: panel.hasDocument && !panel.fileTotal
                Layout.fillWidth: true
                Metric {
                    label: qsTr("Original bytes")
                    value: Number(panel.session.bytes).toLocaleString(Qt.locale(), 'f', 0)
                }
                Metric {
                    label: qsTr("Stored bytes")
                    value: Number(panel.session.stored).toLocaleString(Qt.locale(), 'f', 0)
                }
                Metric {
                    label: qsTr("Compression")
                    value: panel.session.codec
                }
            }
            Note {
                visible: panel.hasDocument && !panel.fileTotal
                text: qsTr("%1 pieces · Five required for recovery").arg(panel.session.pieces)
            }
            RowLayout {
                visible: panel.hasDocument && !panel.session.privateMode
                Layout.fillWidth: true
                spacing: 8
                Action {
                    objectName: "unifiedVerify"
                    text: qsTr("Verify document")
                    enabled: panel.idle && panel.ready
                    onClicked: panel.session.request("verify")
                }
                Action {
                    objectName: "unifiedRecover"
                    text: qsTr("Recover from five")
                    enabled: panel.idle && panel.ready
                    onClicked: panel.session.request("recover")
                }
            }
            Note {
                objectName: "unifiedStatus"
                visible: text.length > 0
                color: panel.idle && !panel.hasDocument ? panel.shell.danger : panel.shell.ink
                text: panel.session.busy ? qsTr("Working locally…") : panel.session.note
            }
        }
    }
    ColumnLayout {
        visible: panel.session.privateMode && panel.hasDocument
        Layout.fillWidth: true
        spacing: 10
        Heading { text: panel.fileTotal ? qsTr("Encrypted sum · Local CPU") : qsTr("Encrypted calculation") }
        GridLayout {
            visible: panel.ready && !panel.session.releaseUsed
            Layout.fillWidth: true
            columns: panel.compact ? 2 : 4
            rowSpacing: 8
            columnSpacing: 8
            Calculation { operation: "sum"; text: qsTr("Sum") }
            Calculation { operation: "count"; text: qsTr("Count flags") }
            Calculation { operation: "weighted"; text: qsTr("Weighted sum") }
            Calculation { operation: "average"; text: qsTr("Average") }
        }
        Note {
            objectName: "unifiedFormula"
            visible: panel.ready && !panel.session.releaseUsed
            text: panel.session.formula
            color: panel.shell.ink
        }
        Note {
            text: panel.fileTotal
                ? qsTr("Sum every integer in this copy. Approval runs the calculation. A separate release shows the verified total here once. The request and answer expire within five minutes.")
                : panel.session.releaseUsed
                ? qsTr("This example has used its one release. Clearing the answer keeps that limit in place.")
                : qsTr("Review the calculation before approving it. You can release one answer on this device. The request and answer expire within five minutes. Returning to Standard cancels the request.")
        }
        Action {
            visible: panel.ready && !panel.session.releaseUsed
            objectName: "unifiedPreview"
            text: qsTr("Review calculation")
            primary: true
            onClicked: panel.session.request("preview")
        }
        Note {
            objectName: "unifiedScope"
            text: panel.session.preview
            visible: text.length > 0
            color: panel.shell.ink
        }
        Action {
            objectName: "unifiedApprove"
            visible: panel.session.phase === "pending"
            text: qsTr("Approve calculation")
            primary: true
            onClicked: panel.session.request("approve")
        }
        Note {
            visible: panel.session.phase === "approved"
            text: qsTr("The answer is withheld. Release it here or revoke this request.")
        }
        Heading {
            objectName: "unifiedResult"
            text: panel.session.result.length ? qsTr("Released result · %1").arg(panel.session.result) : ""
            visible: text.length > 0
        }
        RowLayout {
            visible: panel.hasDocument && !panel.ready
            Layout.fillWidth: true
            spacing: 8
            Action {
                objectName: "unifiedRevoke"
                text: panel.session.phase === "released" ? qsTr("Clear result") : qsTr("Revoke request")
                onClicked: panel.session.request("revoke")
            }
            Action {
                objectName: "unifiedRelease"
                visible: panel.session.phase === "approved"
                text: qsTr("Release on this device")
                primary: true
                onClicked: panel.session.request("release")
            }
        }
    }
    Action {
        objectName: "unifiedReset"
        visible: (panel.hasDocument && !panel.fileTotal) || panel.session.busy
        enabled: true
        text: panel.session.busy ? qsTr("Cancel session") : qsTr("Discard example")
        onClicked: panel.session.close()
    }
}
