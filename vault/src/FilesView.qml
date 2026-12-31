import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: view
    required property var shell
    readonly property var browser: backend.files
    readonly property var singleFile: backend.singleFile
    readonly property bool canPickFile: singleFile.available && !singleFile.busy && !browser.busy && shell.canNavigate
    readonly property bool compact: width < 540 || height < 560
    readonly property bool showFolder: browser.hasFolder && (!browser.inVault || backend.canBrowse)
    readonly property bool inside: showFolder && browser.inVault
    readonly property bool outsidePreview: showFolder && !browser.inVault
    signal receivePackage(int index)
    signal accessRequested()
    // Main opens the answer dialog. Nothing from the listing is passed along.
    signal answerRequested()
    readonly property string insideNote: qsTr("The open vault shows file names. To unlock a .pqk file, you also need a matching key and passphrase.")
    readonly property string pqUnavailable: qsTr("Post-quantum protection is unavailable. To make a classic .age copy, choose a different lock level for the file.")
    readonly property string outsideNote: qsTr("Outside means outside this vault. Other protection may apply.")
    readonly property string unknownNote: qsTr("The location could not be confirmed.")
    property string sortColumn: "name"
    property bool sortDescending: false
    // Pending choices, keyed by each listed file's identity stamp.
    property var levels: ({})
    property string plan: ""
    property bool stale: false
    property bool finding: false
    function endSearch() {
        finding = false
        // Drop the edit history too, even if the last keystroke emptied
        // the field. Undo in a different folder must start fresh.
        search.text = " "
        search.text = ""
    }
    function beginSearch() {
        finding = true
        search.forceActiveFocus(Qt.ShortcutFocusReason)
        search.selectAll()
    }
    onVisibleChanged: if (!visible && finding) endSearch()
    Shortcut {
        sequence: "Ctrl+F"
        enabled: view.visible && view.showFolder && view.shell.canNavigate
        onActivated: view.beginSearch()
    }
    Layout.minimumWidth: 0
    spacing: compact ? 7 : 17

    // Translate the labels in place. Replacing a ComboBox model resets its index.
    ListModel {
        id: levelNames
        ListElement { level: 1; label: qsTr("Classic (.age)") }
        ListElement { level: 2; label: qsTr("Double lock") }
        ListElement { level: 3; label: qsTr("With recovery") }
        ListElement { level: 4; label: qsTr("Post-quantum") }
    }
    ListModel {
        id: vaultLevelNames
        ListElement { level: 2; label: qsTr("Double lock") }
        ListElement { level: 4; label: qsTr("Post-quantum") }
    }

    // A refresh keeps choices; a changed file gets a new stamp and loses its
    // choice. Navigation, clear and failure drop them all. Opening the folder
    // picker alone keeps them, so cancelling preserves the choices.
    Connections {
        target: view.browser
        ignoreUnknownSignals: true
        function onDiscarded() {
            if (view.finding) view.endSearch()
            view.levels = ({})
            view.stale = false
        }
        function onChanged() { view.plan = "" }
    }

    function sortBy(column: string) {
        sortDescending = sortColumn === column && !sortDescending
        sortColumn = column
        list.positionViewAtBeginning()
    }

    function levelFor(file: var): int {
        if (!file.eligible) return -1
        // The suffix chooses an action only. It says nothing about protection.
        if (file.name.endsWith(".age")) return 0
        if (/\.(pqkey|identity|prokyon-key)$/.test(file.name)) return -1
        if (file.name.endsWith(".pqk")) return singleFile.pqAvailable ? 0 : -1
        // Keep the default visible even if unavailable. Only an explicit choice
        // can switch an ordinary file to a classic .age copy.
        return levels[file.stamp] || 4
    }

    // Where a level would put things. The dialog that follows still confirms it.
    function planFor(name: string, level: int, inVault: bool): string {
        const shown = name.length > 32 ? name.slice(0, 18) + "\u2026" + name.slice(-12) : name
        if (name.endsWith(".share.age")) return qsTr("Open this package with the recipient’s private identity and passphrase.")
        if (level === 4 && !singleFile.pqAvailable) return pqUnavailable
        const text = level === 4
            ? qsTr("Keep the readable original and create a .pqk copy here. Pick another folder for the two key files.")
            : level === 0 && name.endsWith(".pqk")
            ? qsTr("Select either matching .pqkey file and enter its passphrase to save a readable copy.")
            : level === 0
            ? (inVault ? qsTr("The name suggests an encrypted file. Unlock saves a readable copy in a folder you choose. The .age file stays in the vault.")
                       : qsTr("The name suggests an encrypted file. Unlock saves a readable copy in this folder. The .age file stays."))
            : level === 1 ? qsTr("Save a classic .age copy here. You decide whether to keep the readable original.")
            : level === 2 ? (inVault ? qsTr("Save a classic .age copy beside the original in this vault. You decide whether to keep the original.")
                                     : qsTr("Save a classic .age copy in the open vault. You decide whether to keep the original outside."))
            : qsTr("Save a classic .age copy in the vault. The readable original stays outside. Ninefold backs up the entire vault.")
        return "\u2068" + shown + "\u2069: " + text
    }

    function act(file: var, level: int) {
        // Never apply a choice to a file that changed after it was listed.
        if (browser.unchanged && !browser.unchanged(file.sourceIndex)) {
            stale = true
            browser.refresh()
            return
        }
        stale = false
        if (file.name.endsWith(".share.age")) receivePackage(file.sourceIndex)
        else singleFile.applyLevel(file.sourceIndex, level)
    }

    function orderedRows(rows: var): var {
        const direction = sortDescending ? -1 : 1
        const column = sortColumn
        const entries = rows.map((file, sourceIndex) => {
            const known = file.status === "inside" || file.status === "outside"
            const eligible = known && !file.folder && file.size >= 0
            const entry = {name: file.name, folder: file.folder, size: file.size, status: file.status,
                           stamp: file.stamp || "", sourceIndex, eligible, key: 0}
            if (column === "size") entry.key = eligible ? file.size : -1
            if (column === "protection") entry.key = file.status === "inside" ? 2 : known ? 1 : 0
            if (column === "level") entry.key = levelFor(entry)
            return entry
        })
        // FileBrowser already orders folders first, then names by locale.
        // Its index breaks ties and remains the only index passed back to it.
        const query = search.text.toLocaleLowerCase()
        const matching = query ? entries.filter(entry => entry.name.toLocaleLowerCase().includes(query)) : entries
        return matching.sort((a, b) => direction * (a.key - b.key || a.sourceIndex - b.sourceIndex))
    }

    function setLevel(file: var, level: int) {
        const sourceIndex = file.sourceIndex
        if (!list.visible || level === levelFor(file)) return
        const offset = list.contentY - list.originY
        const next = Object.assign({}, levels)
        next[file.stamp] = level
        levels = next
        stale = false
        plan = planFor(file.name, level, file.status === "inside")
        if (sortColumn !== "level") return

        // The new order replaces the delegates. Keep this file visible and
        // focused before the next key event, without retaining the old picker.
        const position = list.model.findIndex(file => file.sourceIndex === sourceIndex)
        if (position < 0) return
        list.currentIndex = position
        list.contentY = list.originY + offset
        list.positionViewAtIndex(position, ListView.Contain)
        const item = list.currentItem
        if (item && item.sourceIndex === sourceIndex) item.focusLevel()
    }

    function fileGlyph(name: string): string {
        const dot = name.lastIndexOf(".")
        if (dot < 0) return "document"
        const extension = name.slice(dot + 1).toLowerCase()
        if (["pqkey","identity","prokyon-key"].includes(extension)) return "key"
        if (/^(xls|xlsx|xlsm|ods|csv|tsv|numbers)$/.test(extension)) return "spreadsheet"
        if (/^(jpg|jpeg|png|gif|heic|heif|avif|svg|webp|bmp|tif|tiff|dng|raw)$/.test(extension)) return "photo"
        if (/^(zip|7z|tar|gz|rar|bz2|xz|zst)$/.test(extension)) return "archive"
        if (/^(mp3|m4a|wav|aac|flac|ogg|opus|aiff)$/.test(extension)) return "audio"
        if (/^(mp4|mov|avi|mkv|webm|m4v)$/.test(extension)) return "video"
        if (/^(key|ppt|pptx|odp)$/.test(extension)) return "slides"
        if (/^(py|js|mjs|ts|tsx|go|rs|cpp|c|h|hpp|java|css|qml|html|xml|json|sh|yml|yaml)$/.test(extension)) return "code"
        return extension === "pdf" ? "pdf" : "document"
    }

    function displaySize(bytes: real): string {
        const units = ["B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB"]
        let unit = 0
        while (bytes >= 1024 && unit < units.length - 1) {
            bytes /= 1024
            ++unit
        }
        return bytes.toLocaleString(Qt.locale(), "f", unit ? 1 : 0) + " " + units[unit]
    }

    component Note: Label {
        Layout.fillWidth: true
        color: view.shell.quiet
        font.pixelSize: view.compact ? 13 : 14
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        lineHeight: 1.15
    }

    component Source: AbstractButton {
        id: source
        required property string glyph
        required property bool primary
        property bool textOnly: false
        readonly property color ink: !enabled ? view.shell.quiet
                                     : primary ? view.shell.buttonInk : view.shell.ink
        implicitHeight: view.compact ? 36 : 42
        implicitWidth: caption.implicitWidth + (view.compact ? 22 : 30)
        padding: 0
        Layout.fillWidth: view.compact
        Layout.minimumWidth: 0
        focusPolicy: Qt.TabFocus
        hoverEnabled: true
        Accessible.name: text
        background: Rectangle {
            color: source.primary && source.enabled ? view.shell.accent : view.shell.surface
            radius: 10
            border.width: source.visualFocus ? 2 : 1
            border.color: source.visualFocus ? view.shell.ink :
                          source.primary && source.enabled ? view.shell.accent : view.shell.outline
            Rectangle {
                anchors.fill: parent
                radius: parent.radius
                color: source.ink
                opacity: source.down ? 0.16 : source.hovered && source.enabled ? 0.08 : 0
            }
        }
        contentItem: Item {
            RowLayout {
                id: caption
                anchors.centerIn: parent
                width: Math.min(implicitWidth, parent.width - 12)
                spacing: 8
                Glyph { visible: !source.textOnly; name: source.glyph; pixels: 17; ink: source.ink }
                Label {
                    Layout.fillWidth: true
                    text: source.text
                    font.weight: Font.DemiBold
                    font.pixelSize: source.textOnly ? 12 : 14
                    color: source.ink
                    elide: Text.ElideRight
                }
            }
        }
    }

    component Badge: Rectangle {
        id: badge
        required property string location
        property bool dense: false
        readonly property bool inside: location === "inside"
        readonly property bool outside: location === "outside"
        readonly property color tint: inside ? view.shell.success : outside ? view.shell.gold : view.shell.quiet
        readonly property string caption: inside ? qsTr("In vault") : outside ? qsTr("Outside vault") : qsTr("Unverified")
        implicitWidth: badgeContent.implicitWidth + (dense ? 12 : 20)
        implicitHeight: Math.max(28, badgeContent.implicitHeight + 7)
        radius: height / 2
        color: Qt.alpha(tint, view.shell.dark ? 0.14 : 0.09)
        RowLayout {
            id: badgeContent
            anchors.centerIn: parent
            spacing: 6
            Glyph { visible: !badge.dense; name: badge.inside ? "vault" : badge.outside ? "screen" : "help"; pixels: 15; ink: badge.tint }
            Label { text: badge.caption; color: badge.tint; font.pixelSize: badge.dense ? 11 : 12; font.weight: Font.DemiBold }
        }
    }

    component SortHeader: AbstractButton {
        id: header
        required property string column
        readonly property bool selected: view.sortColumn === column
        readonly property color ink: selected ? view.shell.success : hovered ? view.shell.ink : view.shell.quiet
        implicitHeight: 30
        padding: 0
        focusPolicy: Qt.TabFocus
        hoverEnabled: true
        Accessible.name: !selected ? text : view.sortDescending
                         ? qsTr("%1, sorted descending").arg(text) : qsTr("%1, sorted ascending").arg(text)
        onClicked: view.sortBy(column)
        Keys.onReturnPressed: view.sortBy(column)
        Keys.onEnterPressed: view.sortBy(column)
        background: Rectangle {
            radius: 7
            color: Qt.alpha(header.ink, header.down ? 0.13 : header.hovered ? 0.08 : 0)
            border.color: header.visualFocus ? header.ink : "transparent"
        }
        contentItem: RowLayout {
            spacing: 3
            Item { visible: header.column !== "name"; Layout.fillWidth: true }
            Label {
                text: header.text
                color: header.ink
                Layout.minimumWidth: 0
                font.pixelSize: list.narrow ? 11 : 12
                font.weight: header.selected ? Font.Bold : Font.DemiBold
                fontSizeMode: Text.HorizontalFit
                minimumPixelSize: 10
            }
            Glyph {
                name: header.selected ? "chevron" : "sort"
                pixels: 14
                ink: header.ink
                weight: 2
                rotation: !header.selected ? 0 : view.sortDescending ? 90 : -90
            }
            Item { visible: header.column !== "size"; Layout.fillWidth: true }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: view.compact ? 7 : 10
        Label {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            text: qsTr("File locations")
            font.pixelSize: view.compact ? 21 : 25
            font.weight: Font.DemiBold
            elide: Text.ElideRight
        }
        Label {
            visible: !view.singleFile.available
            text: qsTr("Read-only")
            color: view.shell.quiet
            font.pixelSize: 13
        }
        Source {
            objectName: "filesLockFile"
            text: qsTr("Lock file")
            glyph: "lock"
            primary: !view.inside
            Layout.fillWidth: false
            Layout.minimumWidth: implicitWidth
            enabled: view.canPickFile && view.singleFile.pqAvailable
            onClicked: view.singleFile.choose(true)
        }
        Source {
            objectName: "filesUnlockFile"
            text: qsTr("Unlock file")
            glyph: "unlock"
            primary: false
            Layout.fillWidth: false
            Layout.minimumWidth: implicitWidth
            enabled: view.canPickFile
            onClicked: view.singleFile.choose(false)
        }
    }
    ScrollView {
        id: notice
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.preferredHeight: Math.min(fileNote.implicitHeight, view.compact ? 48 : 88)
        visible: fileNote.text.length > 0
        contentWidth: availableWidth
        clip: true
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ScrollBar.vertical.policy: fileNote.implicitHeight > notice.height ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
        Note {
            id: fileNote
            objectName: "filesFileNote"
            width: notice.availableWidth - 14
            text: view.singleFile.note
            color: view.singleFile.failed ? view.shell.danger : view.shell.quiet
        }
    }
    GridLayout {
        Layout.fillWidth: true
        columns: view.compact ? 2 : 5
        columnSpacing: view.compact ? 7 : 10
        rowSpacing: 7
        Source {
            objectName: "browseVault"
            text: qsTr("Browse vault")
            glyph: "vault"
            primary: false
            enabled: backend.canBrowse && !view.browser.busy && !view.singleFile.busy
            onClicked: view.browser.showVault()
        }
        Source {
            objectName: "browseOutside"
            text: qsTr("Preview folder")
            glyph: "folder"
            primary: false
            enabled: !view.browser.busy && !view.singleFile.busy
            onClicked: view.browser.chooseFolder()
        }
        Source {
            objectName: "filesShareAnswer"
            text: qsTr("Share an answer")
            glyph: "edit"
            primary: false
            enabled: !view.singleFile.busy
            onClicked: view.answerRequested()
            Keys.onReturnPressed: if (enabled) clicked()
            Keys.onEnterPressed: if (enabled) clicked()
        }
        Item { visible: !view.compact; Layout.fillWidth: true }
        Source {
            objectName: "filesLock"
            visible: backend.mounted
            enabled: !backend.busy
            Layout.minimumWidth: implicitWidth
            text: qsTr("Lock vault")
            glyph: "lock"
            primary: !view.outsidePreview
            ToolTip.visible: hovered
            ToolTip.delay: 450
            ToolTip.text: qsTr("Lock vault") + "  Ctrl+L"
            onClicked: backend.autoLock()
        }
    }
    RowLayout {
        Layout.fillWidth: true
        visible: view.showFolder || view.browser.busy || view.browser.failed
        spacing: 8
        IconButton {
            objectName: "fileUp"
            visible: view.showFolder
            glyph: "back"
            reflect: view.shell.rtl
            text: qsTr("Up one folder")
            ink: view.shell.quiet
            enabled: view.browser.canGoUp && !view.browser.busy && !view.singleFile.busy
            onClicked: view.browser.up()
        }
        Label {
            Layout.fillWidth: true
            textFormat: Text.PlainText
            visible: !view.finding
            text: view.showFolder ? view.browser.folder : ""
            font.pixelSize: 16
            font.weight: Font.DemiBold
            elide: Text.ElideMiddle
        }
        TextField {
            id: search
            objectName: "fileSearch"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            visible: view.finding
            maximumLength: 255
            placeholderText: qsTr("Filter listed names")
            Accessible.name: placeholderText
            inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhSensitiveData
            onTextChanged: { if (list) list.positionViewAtBeginning(); view.plan = "" }
        }
        IconButton {
            objectName: "toggleFileSearch"
            visible: view.showFolder
            text: view.finding ? qsTr("Close filter") : qsTr("Filter listed names") + "  Ctrl+F"
            glyph: view.finding ? "close" : "search"
            ink: view.shell.quiet
            onClicked: view.finding ? view.endSearch() : view.beginSearch()
        }
        IconButton {
            objectName: "fileRefresh"
            visible: view.showFolder
            text: qsTr("Refresh")
            glyph: "refresh"
            ink: view.shell.quiet
            enabled: !view.browser.busy && !view.singleFile.busy
            onClicked: view.browser.refresh()
        }
        IconButton {
            objectName: "fileClear"
            visible: !view.finding
            enabled: !view.singleFile.busy
            glyph: "close"
            ink: view.shell.quiet
            text: qsTr("Clear")
            onClicked: view.browser.clear()
        }
    }
    Rectangle {
        id: pqIntro
        visible: view.singleFile.available && !view.showFolder && !view.browser.busy && !view.browser.failed
        Layout.fillWidth: true
        implicitHeight: pqOptions.implicitHeight + (view.compact ? 22 : 32)
        color: view.shell.surface
        border.color: view.shell.outline
        radius: 13
        RowLayout {
            id: pqOptions
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.margins: view.compact ? 12 : 16
            spacing: 16
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 5
                Note {
                    font.weight: Font.DemiBold
                    color: view.shell.ink
                    text: view.singleFile.pqAvailable ? qsTr("Post-quantum by default") : qsTr("Post-quantum unavailable")
                }
                Note {
                    id: pqHint
                    text: view.singleFile.pqAvailable
                        ? qsTr("Lock file creates a .pqk copy with ML-KEM-1024, ML-DSA-87 and SLH-DSA. The original stays readable. Choose a separate folder for the two keys.")
                        : view.pqUnavailable
                }
            }
            Source {
                objectName: "filesPostQuantum"
                visible: view.singleFile.pqAvailable
                text: qsTr("Post-quantum lock")
                glyph: "key"
                primary: false
                Layout.fillWidth: false
                Layout.minimumWidth: implicitWidth
                Accessible.description: pqHint.text
                enabled: view.canPickFile
                onClicked: view.singleFile.choosePostQuantum()
            }
        }
    }
    // Lock vault affects the mounted vault, never the folder being previewed.
    Rectangle {
        visible: !view.browser.busy && !view.browser.failed
        Layout.fillWidth: true
        implicitHeight: guidance.implicitHeight + (view.compact ? 22 : 32)
        radius: 13
        color: view.outsidePreview ? Qt.alpha(view.shell.gold, 0.065) : view.shell.surface
        border.color: view.outsidePreview ? Qt.alpha(view.shell.gold, 0.28) : view.shell.outline
        GridLayout {
            id: guidance
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.margins: view.compact ? 12 : 16
            columns: view.compact || view.outsidePreview ? 1 : 2
            columnSpacing: 16
            rowSpacing: 9
            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 5
                Note {
                    objectName: "filesExplanation"
                    font.weight: Font.DemiBold
                    color: view.outsidePreview ? view.shell.gold : view.shell.ink
                    text: view.inside ? qsTr("This vault is unlocked.")
                        : view.outsidePreview ? qsTr("Previewing this folder does not encrypt it.")
                        : qsTr("How to protect a folder")
                }
                Note {
                    objectName: "filesNextStep"
                    text: backend.busy || backend.messageIsError ? backend.message
                        : view.inside ? qsTr("Close open files, then choose Lock vault or press Ctrl+L. This locks the whole vault.")
                        : view.outsidePreview && backend.canBrowse ? qsTr("Copy this folder into the open vault, check the copy, then lock the vault. The original stays outside.")
                        : view.outsidePreview ? qsTr("Use this folder for a vault, or open the selected vault to copy this folder into it.")
                        : backend.canBrowse ? qsTr("Preview a folder to encrypt a copy, or open the vault in your file manager.")
                        : backend.exists ? qsTr("Unlock the vault, then copy the folder into it. Only the copy in the vault is protected.")
                        : qsTr("Create a vault, unlock it, then copy the folder into it. The original stays outside.")
                    color: backend.messageIsError ? view.shell.danger : view.shell.quiet
                }
            }
            GridLayout {
                visible: !view.inside && !backend.busy && (!backend.mounted || backend.canBrowse)
                Layout.fillWidth: view.compact || view.outsidePreview
                columns: view.outsidePreview && useFolder.implicitWidth + access.implicitWidth + 10 <= guidance.width ? 2 : 1
                columnSpacing: 10
                Source {
                    id: useFolder
                    objectName: "filesFolderAction"
                    visible: view.outsidePreview
                    enabled: view.shell.canNavigate && !view.singleFile.busy && (backend.canBrowse || view.shell.choosing)
                    text: backend.canBrowse ? qsTr("Encrypt folder copy") : qsTr("Use as vault folder")
                    glyph: backend.canBrowse ? "lock" : "plus"
                    primary: true
                    onClicked: {
                        if (backend.canBrowse) backend.reviewFolder(true)
                        else backend.usePreviewFolder()
                    }
                }
                Source {
                    id: access
                    objectName: "filesVaultAction"
                    enabled: view.shell.canNavigate && !view.singleFile.busy
                    Layout.minimumWidth: implicitWidth
                    primary: !view.outsidePreview
                    text: backend.canBrowse ? qsTr("Open vault folder")
                        : !backend.ready ? qsTr("Show in Drive")
                        : backend.exists ? qsTr("Unlock vault") : qsTr("Create vault")
                    glyph: backend.canBrowse ? "folder" : !backend.ready ? "drive" : backend.exists ? "unlock" : "plus"
                    onClicked: {
                        if (backend.canBrowse) backend.browse()
                        else if (backend.ready) view.accessRequested()
                        else view.shell.showDrive()
                    }
                }
            }
        }
    }
    Rectangle {
        visible: !view.showFolder && !view.browser.busy && !view.browser.failed && (!pqIntro.visible || !view.compact)
        Layout.fillWidth: true
        implicitHeight: legend.implicitHeight + (view.compact ? 18 : 28)
        color: view.shell.surface
        border.color: view.shell.outline
        radius: 16
        GridLayout {
            id: legend
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.margins: 16
            columns: 2
            columnSpacing: 14
            rowSpacing: view.compact ? 7 : 20
            Badge { location: "inside" }
            Note { text: view.insideNote }
            Badge { location: "outside" }
            Note { text: view.outsideNote }
            Badge { location: "unknown" }
            Note { text: view.unknownNote }
        }
    }
    ColumnLayout {
        Layout.fillHeight: true
        Layout.fillWidth: true
        Layout.minimumHeight: 0
        spacing: 4
        Note {
            Layout.fillHeight: true
            verticalAlignment: Text.AlignVCenter
            horizontalAlignment: Text.AlignHCenter
            visible: view.browser.busy || view.browser.failed || (view.showFolder && list.count === 0)
            text: view.browser.busy ? qsTr("Reading folder…")
                : view.browser.failed ? qsTr("Could not read this folder. Choose it again.")
                : search.text.length ? qsTr("No matching names in this list.") : qsTr("No visible files in this folder.")
            color: view.browser.failed ? view.shell.danger : view.shell.quiet
        }
        Item {
            visible: list.visible && list.count > 0
            Layout.fillWidth: true
            implicitHeight: 30
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: list.inset
                anchors.rightMargin: list.inset + list.scrollGap
                spacing: list.gap
                SortHeader {
                    objectName: "fileSortName"
                    column: "name"
                    text: qsTr("Name")
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                }
                SortHeader {
                    objectName: "fileSortSize"
                    column: "size"
                    text: qsTr("Size")
                    Layout.preferredWidth: list.sizeWidth
                }
                SortHeader {
                    objectName: "fileSortProtection"
                    column: "protection"
                    text: qsTr("Protection")
                    Layout.preferredWidth: list.protectionWidth
                }
                SortHeader {
                    objectName: "fileSortLevel"
                    column: "level"
                    text: qsTr("Lock level")
                    Layout.preferredWidth: list.levelWidth
                }
                Item { Layout.preferredWidth: list.actionWidth }
            }
        }
        ListView {
            id: list
            objectName: "fileList"
            readonly property bool narrow: width < 560
            readonly property bool textActions: width < 680
            readonly property int inset: narrow ? 6 : 9
            readonly property int gap: narrow ? 5 : 8
            readonly property int scrollGap: scroll.visible ? scroll.width + 5 : 0
            readonly property int sizeWidth: narrow ? 70 : 78
            readonly property int protectionWidth: narrow ? 100 : 140
            readonly property int levelWidth: narrow ? 112 : 140
            readonly property int actionWidth: textActions ? 60 : 100
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            clip: true
            // Software-rendered paths can paint past the viewport while scrolling.
            layer.enabled: GraphicsInfo.api === GraphicsInfo.Software && contentHeight > height
            spacing: 4
            visible: view.showFolder && !view.browser.busy && !view.browser.failed
            model: visible ? view.orderedRows(view.browser.rows) : []
            ScrollBar.vertical: ScrollBar { id: scroll; policy: ScrollBar.AsNeeded }
            delegate: Item {
                id: row
                required property int index
                required property var modelData
                readonly property int sourceIndex: modelData.sourceIndex
                readonly property bool navigable: modelData.folder && (badge.inside || badge.outside)
                readonly property int level: view.levelFor(modelData)
                readonly property bool opens: level === 0
                readonly property bool chooseLevel: level > 0
                readonly property string planText: level >= 0 ? view.planFor(modelData.name, level, badge.inside) : ""
                function showPlan(control: Item) {
                    view.stale = false
                    view.plan = planText
                    // Keyboard focus only: a click must not move the row under the pointer.
                    if (control.visualFocus) list.positionViewAtIndex(index, ListView.Contain)
                }
                function focusLevel() { picker.forceActiveFocus(Qt.TabFocusReason) }
                width: list.width
                height: list.narrow ? 42 : 44
                AbstractButton {
                    id: entry
                    objectName: "fileEntry"
                    anchors.fill: parent
                    anchors.rightMargin: list.scrollGap
                    enabled: row.navigable && !view.singleFile.busy && row.index >= 0
                    hoverEnabled: enabled
                    focusPolicy: enabled ? Qt.TabFocus : Qt.NoFocus
                    Accessible.name: row.modelData.name + ", " + (row.modelData.folder ? qsTr("Folder")
                                     : row.modelData.eligible ? view.displaySize(row.modelData.size) : qsTr("Unverified"))
                                     + ", " + badge.caption
                    Accessible.role: row.navigable ? Accessible.Button : Accessible.StaticText
                    onClicked: view.browser.enter(row.sourceIndex)
                    Keys.onReturnPressed: if (enabled) view.browser.enter(row.sourceIndex)
                    background: Rectangle {
                        radius: 11
                        color: Qt.alpha(badge.tint, entry.down ? 0.17 : entry.hovered ? 0.12 : view.shell.dark ? 0.08 : 0.055)
                        border.color: entry.visualFocus ? badge.tint : "transparent"
                    }
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: list.inset
                    anchors.rightMargin: list.inset + list.scrollGap
                    spacing: list.gap
                    Glyph {
                        name: row.modelData.folder ? "folder" : view.fileGlyph(row.modelData.name)
                        ink: badge.tint
                        pixels: list.narrow ? 18 : 21
                    }
                    Item {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.fillHeight: true
                        Label {
                            id: nameLabel
                            objectName: "fileName"
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.rightMargin: sizeLabel.visible && !list.narrow ? sizeLabel.implicitWidth + list.gap : 0
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.verticalCenterOffset: sizeLabel.visible && list.narrow ? -sizeLabel.implicitHeight / 2 : 0
                            text: row.modelData.name
                            textFormat: Text.PlainText
                            elide: Text.ElideMiddle
                            font.pixelSize: list.narrow ? 13 : 14
                            font.weight: row.modelData.folder ? Font.DemiBold : Font.Medium
                            color: view.shell.ink
                        }
                        Label {
                            id: sizeLabel
                            objectName: "fileSize"
                            visible: row.modelData.eligible
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.verticalCenterOffset: list.narrow ? nameLabel.implicitHeight / 2 : 0
                            text: visible ? view.displaySize(row.modelData.size) : ""
                            color: view.shell.quiet
                            font.pixelSize: list.narrow ? 11 : 12
                        }
                    }
                    Item {
                        Layout.preferredWidth: list.protectionWidth
                        Layout.fillHeight: true
                        Badge {
                            id: badge
                            objectName: "fileBadge"
                            anchors.centerIn: parent
                            dense: list.narrow
                            location: row.modelData.status
                        }
                    }
                    Item {
                        Layout.preferredWidth: list.levelWidth
                        Layout.preferredHeight: 32
                        Label {
                            visible: row.modelData.eligible && row.level < 0
                            anchors.centerIn: parent
                            text: /\.(pqkey|identity|prokyon-key)$/.test(row.modelData.name) ? qsTr("Key file")
                                : qsTr("Unavailable")
                            font.pixelSize: list.narrow ? 11 : 12
                            color: view.shell.quiet
                        }
                        ComboBox {
                            id: picker
                            objectName: row.chooseLevel ? "fileLevel" : ""
                            anchors.fill: parent
                            visible: row.chooseLevel
                            enabled: visible && view.canPickFile && row.index >= 0
                            Accessible.name: qsTr("Lock level") + ", " + row.modelData.name
                            Accessible.description: row.planText
                            onActiveFocusChanged: if (activeFocus) row.showPlan(picker)
                            model: badge.inside ? vaultLevelNames : levelNames
                            popup.width: Math.max(148, picker.width)
                            textRole: "label"
                            valueRole: "level"
                            currentIndex: badge.inside ? (row.level === 4 ? 1 : 0) : row.level - 1
                            onActivated: choice => view.setLevel(row.modelData, valueAt(choice))
                            font.pixelSize: list.narrow ? 11 : 12
                            padding: list.narrow ? 5 : 7
                            spacing: 3
                            indicator: Glyph {
                                name: "chevron"
                                rotation: 90
                                pixels: 14
                                x: picker.mirrored ? picker.padding : picker.width - width - picker.padding
                                anchors.verticalCenter: parent.verticalCenter
                                ink: view.shell.quiet
                            }
                            contentItem: Label {
                                text: picker.displayText
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                                font: picker.font
                                fontSizeMode: Text.HorizontalFit
                                minimumPixelSize: 10
                                color: picker.enabled ? view.shell.ink : view.shell.quiet
                            }
                            background: Rectangle {
                                radius: 8
                                color: picker.hovered || picker.down ? view.shell.surface : view.shell.canvas
                                border.color: picker.visualFocus ? view.shell.accent : view.shell.outline
                            }
                        }
                    }
                    Item {
                        Layout.preferredWidth: list.actionWidth
                        Layout.preferredHeight: 34
                        Glyph {
                            visible: row.navigable
                            anchors.centerIn: parent
                            name: "chevron"
                            ink: badge.tint
                            pixels: 15
                            rotation: view.shell.rtl ? 180 : 0
                        }
                        Source {
                            objectName: row.level >= 0 ? "previewFileAction" : ""
                            anchors.fill: parent
                            visible: row.level >= 0
                            enabled: visible && view.canPickFile && row.index >= 0
                                     && (row.level !== 4 || view.singleFile.pqAvailable)
                            primary: false
                            textOnly: list.textActions
                            glyph: row.opens ? "unlock" : "lock"
                            text: row.modelData.name.endsWith(".share.age") ? qsTr("Receive") : row.opens ? qsTr("Unlock") : qsTr("Lock")
                            Accessible.name: text + " " + row.modelData.name
                            Accessible.description: row.planText
                            onActiveFocusChanged: if (activeFocus) row.showPlan(this)
                            onClicked: view.act(row.modelData, row.level)
                            Keys.onReturnPressed: if (enabled) clicked()
                            Keys.onEnterPressed: if (enabled) clicked()
                        }
                    }
                }
            }
        }
        Note {
            id: levelNote
            objectName: "filesPlan"
            visible: view.singleFile.available && list.visible && list.count > 0
            text: view.stale ? qsTr("That file changed. Check it, then choose again.")
                : view.plan ? view.plan
                : view.singleFile.pqAvailable ? qsTr("Lock defaults to a .pqk copy with ML-KEM-1024, ML-DSA-87 and SLH-DSA. Badges show location.")
                : view.pqUnavailable
            color: view.stale ? view.shell.gold : view.shell.quiet
            font.pixelSize: 12
            // A fixed height, so the focused row never moves as the text changes.
            Layout.minimumHeight: 50
            Layout.preferredHeight: 50
            Layout.maximumHeight: 50
            fontSizeMode: Text.Fit
            minimumPixelSize: 9
        }
    }
    Note {
        objectName: "filesHidden"
        readonly property int count: view.browser.hiddenCount || 0
        visible: view.showFolder && count > 0 && !view.browser.busy && !view.browser.failed
        text: (view.browser.hiddenPartial ? qsTr("Items not listed here: at least %1.").arg(count)
                                          : qsTr("Items not listed here: %1.").arg(count))
              + (view.outsidePreview ? " " + qsTr("Hidden files are part of a folder copy.") : "")
        font.pixelSize: 12
    }
    Note {
        visible: view.showFolder && view.browser.truncated && !view.browser.busy && !view.browser.failed
        text: qsTr("Only part of this folder is shown.")
        color: view.shell.gold
    }
}
