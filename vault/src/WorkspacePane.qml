import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: pane
    required property var shell
    required property var browser
    required property bool inside
    required property string vaultName
    required property var matches
    property var selected: []
    property var pendingSelection: []
    function rememberSelection() {
        pendingSelection = selected.map(i => browser.rows[i]?.stamp).filter(stamp => !!stamp)
    }
    function restoreSelection() {
        if (!pendingSelection.length || browser.busy || !listed) return
        const rows = browser.rows
        selected = pendingSelection.map(s => rows.findIndex(r => r.stamp === s)).filter(i => i >= 0)
        pendingSelection = []
    }
    property alias filter: search.text
    property bool grid: inside && !browser.canGoUp
    property string sortColumn: "name"
    property bool descending: false
    signal newItem(string type)
    signal protectFile(int index)
    signal protectSelection()
    signal editFile(int index)
    signal shieldFile(int index)
    signal shareFile(int index)
    signal transfer()
    signal pickLocal()
    signal createVault()
    signal chooseVault()
    signal unlockVault()
    signal openPrivate()
    signal manageFolders()

    readonly property string prefix: inside ? "vault" : "local"
    readonly property color blue: shell.dark ? "#90c6ff" : "#205f99"
    readonly property color wash: shell.dark ? "#20364b" : "#e8f3fc"
    readonly property bool compact: width < 415
    readonly property bool browse: !inside || backend.canBrowse
    readonly property bool listed: browse && browser.hasFolder && browser.inVault === inside && !browser.busy
    readonly property bool idle: !browser.busy && shell.canNavigate
    readonly property bool editable: inside && listed && idle
    readonly property bool showDate: width >= 385
    readonly property var entries: listed ? ordered(browser.rows) : []
    readonly property var selectable: entries.filter(entry => entry.regular).map(entry => entry.source)
    readonly property var lockable: entries.filter(e => e.regular && !/\.(age|pqk)$/.test(e.row.name)).map(e => e.source)
    readonly property real selectedBytes: entries.reduce((n, e) => selected.includes(e.source) ? n + e.row.size : n, 0)
    readonly property string oneFile: listed && selected.length === 1 ? (browser.rows[selected[0]]?.name || "") : ""
    readonly property bool needsUnlock: inside && entries.some(e => selected.includes(e.source) && /\.age$/.test(e.row.name))
    readonly property bool partial: listed && (browser.truncated || browser.hiddenCount > 0 || browser.hiddenPartial)
    readonly property bool uncertain: !inside && entries.some(e => e.row.status === "unknown")
    readonly property string pathText: !listed ? "" : !inside ? browser.breadcrumb
                                      : vaultName + (browser.canGoUp ? "  ›  " + browser.breadcrumb : "")
    color: inside && !shell.dark ? "#f8fbfe" : shell.canvas
    border.color: shell.outline
    clip: true

    // All actions use indices into the original snapshot, never positions in the sorted view.
    function isKey(name: string): bool {
        return (name.endsWith(".pqkey") || name.endsWith(".identity")) || name.endsWith(".prokyon-key")
    }
    function ordered(rows: var): var {
        const query = filter.toLocaleLowerCase()
        const column = sortColumn
        const direction = descending ? -1 : 1
        return rows.map((row, source) => ({
            row, source, regular: !row.folder && row.size >= 0 && !!row.stamp && !isKey(row.name)
                                  && row.status === (inside ? "inside" : "outside")
        })).filter(e => !query || e.row.name.toLocaleLowerCase().includes(query)).sort((a, b) => {
            if (a.row.folder !== b.row.folder) return a.row.folder ? -1 : 1
            const delta = column === "name" ? 0 : a.row[column] - b.row[column]
            return direction * (delta || a.source - b.source)
        })
    }
    function toggle(index: int) {
        selected = selected.includes(index) ? selected.filter(i => i !== index) : selected.concat([index])
    }
    // The list checkbox also selects encrypted copies for transfer. Ctrl+A
    // selects just the files we can lock in the focused list or grid.
    Keys.onPressed: event => {
        if (event.matches(StandardKey.SelectAll) && listed && idle && !search.activeFocus) {
            selected = lockable.slice()
            event.accepted = true
        }
    }
    function endSearch() {
        search.visible = false
        // Discard the undo stack as well as the text when leaving this folder.
        search.text = " "
        search.text = ""
    }
    function beginSearch() {
        if (!listed) return
        search.visible = true
        search.forceActiveFocus()
        search.selectAll()
    }
    onFilterChanged: { pendingSelection = []; selected = [] }
    onBrowserChanged: selected = []
    onVisibleChanged: if (!visible) { selected = []; endSearch(); createMenu.close() }
    onBrowseChanged: if (!browse) { selected = []; endSearch(); createMenu.close() }
    Connections {
        target: pane.browser
        function onChanged() { pane.selected = []; createMenu.close(); Qt.callLater(pane.restoreSelection) }
        function onDiscarded() { pane.pendingSelection = []; pane.endSearch() }
    }

    function bytes(value: real): string {
        if (value < 0) return "—"
        const units = ["B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB"]
        let index = 0
        while (value >= 1024 && index < units.length - 1) { value /= 1024; ++index }
        return value.toLocaleString(Qt.locale(), "f", index ? 1 : 0) + " " + units[index]
    }
    function modified(value: var): string {
        if (value === undefined || !isFinite(value)) return "—"
        const day = new Date(Number(value))
        const now = new Date()
        return day.toDateString() === now.toDateString() ? qsTr("Today")
             : Qt.formatDate(day, day.getFullYear() === now.getFullYear() ? "MMM d" : "yyyy-MM-dd")
    }
    function symbol(row: var): string {
        const name = row.name.toLowerCase()
        if (row.folder) {
            if (!grid) return "folder"
            if (["photos", "pictures"].includes(name) || row.name === qsTr("Photos") || row.name === qsTr("Pictures")) return "photo"
            if (name === "videos" || row.name === qsTr("Videos")) return "video"
            if (name === "music" || row.name === qsTr("Music")) return "audio"
            if (name === "scans" || row.name === qsTr("Scans")) return "screen"
            return name === "documents" || row.name === qsTr("Documents") ? "document" : "folder"
        }
        if (/\.(ods|xls|xlsx|csv|tsv)$/.test(name)) return "spreadsheet"
        if (/\.(jpg|jpeg|webp|png|svg|heic|tiff|gif|avif)$/.test(name)) return "photo"
        if (/\.(mov|webm|mkv|mp4|avi)$/.test(name)) return "video"
        if (/\.(mp3|m4a|flac|wav|ogg)$/.test(name)) return "audio"
        if (/\.(zip|7z|tar|gz|zst|rar)$/.test(name)) return "archive"
        if (isKey(name)) return "key"
        return name.endsWith(".pdf") ? "pdf" : "document"
    }
    function comparison(name: string): string {
        if (!matches || !Object.prototype.hasOwnProperty.call(matches, name)) return ""
        switch (matches[name]) {
        case "same": return qsTr("Match")
        case "different": return qsTr("Different")
        case "missing": return inside ? qsTr("Vault only") : qsTr("Local only")
        case "unknown": return qsTr("Unverified")
        default: return ""
        }
    }

    component Caption: Label {
        textFormat: Text.PlainText
        elide: Text.ElideRight
        color: pane.shell.quiet
        font.pixelSize: 13
        Layout.minimumWidth: 0
    }
    component ActionButton: AbstractButton {
        id: button
        property string glyph: ""
        property bool primary: false
        property bool arrow: false
        readonly property color ink: primary ? "white" : pane.shell.ink
        implicitHeight: 34
        implicitWidth: contentItem.implicitWidth + 16
        leftPadding: 8; rightPadding: 8
        Layout.minimumWidth: 0
        hoverEnabled: true
        opacity: enabled ? 1 : 0.53
        Accessible.name: text
        background: Rectangle {
            radius: 5
            color: button.primary ? (button.hovered ? "#174b7a" : "#205f99")
                 : button.hovered ? Qt.alpha(pane.blue, 0.1) : "transparent"
            border.color: button.visualFocus ? pane.blue : "transparent"
            border.width: 2
        }
        contentItem: RowLayout {
            spacing: 6
            Glyph { visible: !!button.glyph; name: button.glyph; ink: button.ink; pixels: 17 }
            Caption {
                Layout.fillWidth: true
                text: button.text; color: button.ink
                font.pixelSize: 14; font.weight: Font.Medium
                horizontalAlignment: Text.AlignHCenter
            }
            Glyph { visible: button.arrow; name: "chevron"; rotation: 90; ink: button.ink; pixels: 14 }
        }
    }
    component Tick: Rectangle {
        required property bool marked
        implicitHeight: 16; implicitWidth: 16; radius: 3
        color: marked ? "#205f99" : "transparent"
        border.color: marked ? color : pane.shell.quiet
        Glyph { anchors.centerIn: parent; visible: parent.marked; name: "check"; ink: "white"; pixels: 14; weight: 2.8 }
    }
    component SortButton: AbstractButton {
        id: sort
        required property string column
        objectName: pane.prefix + "Sort_" + column
        implicitHeight: 31
        hoverEnabled: true
        contentItem: Caption {
            text: sort.text + (pane.sortColumn === sort.column ? (pane.descending ? " ↓" : " ↑") : "")
            color: sort.hovered || sort.visualFocus ? pane.blue : pane.shell.quiet
            font.weight: Font.Medium
            horizontalAlignment: sort.column === "size" ? Text.AlignRight : Text.AlignLeft
            verticalAlignment: Text.AlignVCenter
        }
        onClicked: {
            pane.descending = pane.sortColumn === column && !pane.descending
            pane.sortColumn = column
            files.positionViewAtBeginning()
        }
    }

    ColumnLayout {
        anchors.fill: parent; anchors.margins: 1
        spacing: 0
        Rectangle {
            Layout.fillWidth: true; implicitHeight: 49
            color: pane.inside ? pane.wash : pane.shell.surface
            Rectangle { visible: pane.inside; width: parent.width; height: 3; color: pane.blue }
            RowLayout {
                anchors.fill: parent; anchors.leftMargin: 12; anchors.rightMargin: 12
                spacing: 7
                Glyph { name: pane.inside ? "vault" : "screen"; ink: pane.inside ? pane.blue : pane.shell.ink }
                AbstractButton {
                    id: heading
                    objectName: pane.prefix + "Heading"
                    Layout.fillWidth: true; Layout.minimumWidth: 0
                    implicitHeight: 40
                    text: !pane.inside ? qsTr("This computer") : !pane.vaultName ? qsTr("Vault")
                          : qsTr("%1 vault").arg(pane.vaultName)
                    enabled: pane.idle
                    hoverEnabled: true
                    Accessible.name: pane.inside ? qsTr("Choose vault") : qsTr("Choose local folder")
                    contentItem: RowLayout {
                        Caption {
                            text: heading.text; font.pixelSize: pane.compact ? 15 : 17; font.weight: Font.DemiBold
                            Layout.maximumWidth: Math.max(0, heading.availableWidth - (pane.inside ? 25 : 5))
                            color: heading.hovered || heading.visualFocus ? pane.blue : pane.shell.ink
                        }
                        Glyph { visible: pane.inside; name: "chevron"; rotation: 90; ink: pane.blue; pixels: 15 }
                        Item { Layout.fillWidth: true }
                    }
                    onClicked: pane.inside ? pane.chooseVault() : pane.pickLocal()
                }
                Glyph {
                    visible: pane.inside && ["locked", "open"].includes(backend.statusKey)
                    name: backend.mounted ? "unlock" : "lock"; ink: stateLabel.color; pixels: 16
                }
                Caption {
                    id: stateLabel
                    objectName: pane.prefix + "Status"
                    Layout.maximumWidth: pane.width * 0.42
                    color: pane.inside ? pane.shell.vaultTone(backend.statusKey) : pane.shell.quiet
                    text: pane.inside ? pane.shell.vaultText(backend.statusKey)
                        : pane.uncertain ? qsTr("Check file status") : qsTr("Outside this vault")
                }
            }
        }

        RowLayout {
            visible: pane.listed
            Layout.fillWidth: true; Layout.leftMargin: 5; Layout.rightMargin: 5
            spacing: 4
            IconButton {
                objectName: pane.prefix + "Up"; text: qsTr("Parent folder"); glyph: "chevron"; rotation: -90
                ink: pane.shell.ink; enabled: pane.browser.canGoUp && pane.idle
                onClicked: pane.browser.up()
            }
            Caption {
                visible: !search.visible; Layout.fillWidth: true
                text: pane.pathText; elide: Text.ElideLeft; color: pane.shell.ink
            }
            TextField {
                id: search
                objectName: pane.prefix + "Filter"
                visible: false; Layout.fillWidth: true; Layout.minimumWidth: 0; implicitHeight: 32
                color: pane.shell.ink; placeholderTextColor: pane.shell.quiet
                leftPadding: 8; rightPadding: 8; topPadding: 4; bottomPadding: 4
                background: Rectangle {
                    color: pane.shell.canvas; radius: 4; border.color: search.activeFocus ? pane.blue : pane.shell.outline
                }
                placeholderText: qsTr("Filter this folder")
                Keys.onEscapePressed: pane.endSearch()
            }
            IconButton {
                visible: pane.inside && !search.visible
                objectName: pane.prefix + "OpenFolder"
                glyph: "folder"; ink: pane.blue
                text: qsTr("Open in file manager")
                enabled: pane.editable
                onClicked: backend.desk.openFolder()
            }
            IconButton {
                objectName: pane.prefix + "Search"; text: search.visible ? qsTr("Close filter") : qsTr("Filter this folder")
                glyph: search.visible ? "close" : "search"; ink: pane.shell.ink
                onClicked: search.visible ? pane.endSearch() : pane.beginSearch()
            }
        }

        Rectangle {
            visible: pane.listed
            Layout.fillWidth: true; implicitHeight: 47
            color: pane.inside ? Qt.alpha(pane.blue, 0.04) : pane.shell.canvas
            Rectangle { width: parent.width; height: 1; color: pane.shell.outline }
            RowLayout {
                anchors.fill: parent; anchors.leftMargin: 6; anchors.rightMargin: 6
                spacing: 2
                ActionButton {
                    id: create
                    visible: pane.inside && (!pane.selected.length || (!!pane.oneFile && !pane.compact))
                    objectName: pane.prefix + "NewFile"; text: qsTr("New file")
                    glyph: "plus"; primary: true; arrow: true; enabled: pane.editable
                    onClicked: createMenu.popup(create, 0, create.height)
                }
                ActionButton {
                    objectName: pane.prefix + "NewFolder"
                    visible: pane.inside && !pane.selected.length; text: qsTr("New folder"); glyph: "folder"; enabled: pane.editable
                    onClicked: pane.newItem("folder")
                }
                ActionButton {
                    objectName: "vaultEdit"
                    visible: pane.inside && /\.(txt|md|markdown)$/i.test(pane.oneFile)
                    enabled: pane.editable && typeof vaultEditor !== "undefined"
                    glyph: "edit"; text: qsTr("Edit")
                    onClicked: pane.editFile(pane.selected[0])
                }
                ActionButton {
                    objectName: pane.prefix + "ProtectFile"
                    visible: !pane.inside || pane.selected.length > 0
                    // File extensions suggest an action, not a verified protection state.
                    readonly property bool multiple: pane.selected.length > 1
                    readonly property bool mixed: multiple && !pane.selected.every(i => pane.lockable.includes(i))
                    readonly property bool portable: pane.oneFile.endsWith(".pqk")
                    readonly property bool opening: pane.oneFile.endsWith(".age") || portable
                    readonly property bool pqMissing: (multiple || portable) && !backend.singleFile.pqAvailable
                    text: pqMissing ? qsTr("Post-quantum unavailable")
                        : mixed ? qsTr("Deselect .age and .pqk files")
                        : multiple ? qsTr("Post-quantum (%1)…").arg(pane.selected.length)
                        : pane.oneFile.endsWith(".share.age") ? qsTr("Receive…") : opening ? qsTr("Unlock file…")
                        : pane.inside ? qsTr("Lock file…") : qsTr("Lock in current folder…")
                    glyph: opening ? "unlock" : "lock"
                    enabled: pane.idle && backend.singleFile.available && !pqMissing && !mixed
                             && (multiple || (!!pane.oneFile && pane.selectable.includes(pane.selected[0])))
                    onClicked: multiple ? pane.protectSelection() : pane.protectFile(pane.selected[0])
                }
                Item { Layout.fillWidth: true }
                IconButton {
                    objectName: pane.prefix + "View"; visible: pane.inside
                    glyph: ""; ink: pane.blue
                    contentItem: Item {
                        Grid {
                            anchors.centerIn: parent; columns: pane.grid ? 1 : 2; spacing: 3
                            Repeater {
                                model: pane.grid ? 3 : 4
                                Rectangle {
                                    width: pane.grid ? 16 : 6; height: pane.grid ? 2 : 6
                                    color: pane.grid ? pane.blue : "transparent"; radius: 1; border.color: pane.blue
                                }
                            }
                        }
                    }
                    text: pane.grid ? qsTr("List view") : qsTr("Grid view")
                    onClicked: pane.grid = !pane.grid
                }
                IconButton {
                    objectName: pane.prefix + "Refresh"; text: qsTr("Refresh"); glyph: "refresh"
                    ink: pane.shell.ink; enabled: pane.idle
                    onClicked: pane.browser.refresh()
                }
            }
        }

        Rectangle {
            visible: pane.listed && !pane.grid
            Layout.fillWidth: true; implicitHeight: 32; color: pane.inside ? pane.wash : pane.shell.surface
            RowLayout {
                anchors.fill: parent; anchors.leftMargin: 6; anchors.rightMargin: 14
                spacing: 7
                AbstractButton {
                    id: all
                    objectName: pane.prefix + "SelectAll"
                    Layout.preferredWidth: 28; implicitHeight: 30
                    enabled: pane.idle && pane.selectable.length > 0
                    readonly property bool full: enabled && pane.selected.length === pane.selectable.length
                    text: full ? qsTr("Clear selection") : qsTr("Select all listed files")
                    ActionTip { text: all.text; visible: all.hovered }
                    Tick {
                        anchors.centerIn: parent; marked: all.full; opacity: all.enabled ? 1 : 0.4
                        border.color: all.visualFocus ? pane.blue : pane.shell.quiet
                        Rectangle {
                            visible: pane.selected.length && !all.full
                            anchors.centerIn: parent; width: 10; height: 2; color: pane.blue
                        }
                    }
                    onClicked: pane.selected = full ? [] : pane.selectable.slice()
                }
                SortButton { column: "name"; text: qsTr("Name"); Layout.fillWidth: true; Layout.minimumWidth: 0 }
                SortButton { visible: pane.showDate; column: "modified"; text: qsTr("Modified"); Layout.preferredWidth: 80 }
                SortButton { column: "size"; text: qsTr("Size"); Layout.preferredWidth: 80 }
            }
        }

        GridView {
            id: files
            objectName: pane.prefix + "Listing"
            visible: pane.listed && count > 0
            Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 0
            clip: true
            model: pane.entries
            boundsBehavior: Flickable.StopAtBounds
            cellWidth: pane.grid ? Math.floor(width / Math.max(2, Math.floor(width / 125))) : width
            cellHeight: pane.grid ? 104 : 42
            ScrollBar.vertical: ScrollBar {}
            TapHandler {
                acceptedButtons: Qt.RightButton; enabled: pane.editable
                onTapped: eventPoint => createMenu.popup(files, eventPoint.position)
            }
            delegate: AbstractButton {
                id: item
                required property var modelData
                readonly property var row: modelData.row
                readonly property bool chosen: pane.selected.includes(modelData.source)
                readonly property string note: row.status === "unknown" ? qsTr("Unverified") : row.folder ? ""
                                               : pane.isKey(row.name) ? qsTr("Keep keys separate")
                                               : pane.comparison(row.name)
                readonly property string iconName: pane.symbol(row)
                objectName: pane.prefix + "Row" + modelData.source
                width: files.cellWidth; height: files.cellHeight
                enabled: pane.idle && (row.folder || modelData.regular)
                hoverEnabled: true
                text: row.name
                Accessible.name: row.name + (note ? ", " + note : "")
                Accessible.checkable: modelData.regular
                Accessible.checked: chosen
                onClicked: row.folder ? pane.browser.enter(modelData.source) : pane.toggle(modelData.source)
                background: Rectangle {
                    anchors.fill: parent; anchors.margins: pane.grid ? 5 : 0
                    radius: pane.grid ? 5 : 0
                    color: item.chosen ? pane.wash : item.hovered ? Qt.alpha(pane.blue, 0.07) : "transparent"
                    border.color: item.visualFocus ? pane.blue : "transparent"
                }
                Tick {
                    visible: item.modelData.regular; marked: item.chosen
                    anchors.left: parent.left; anchors.leftMargin: 12
                    y: pane.grid ? 12 : 13
                }
                Item {
                    visible: item.y + y + height > files.contentY && item.y + y < files.contentY + files.height
                    width: pane.grid ? 54 : 19; height: pane.grid ? 38 : 19
                    anchors.horizontalCenter: pane.grid ? parent.horizontalCenter : undefined
                    anchors.left: pane.grid ? undefined : parent.left
                    anchors.leftMargin: 40; y: pane.grid ? 16 : 11
                    Rectangle {
                        visible: item.row.folder && pane.grid
                        width: 24; height: 10; radius: 3; color: pane.blue
                    }
                    Rectangle {
                        visible: item.row.folder && pane.grid
                        y: 5; width: parent.width; height: 34; radius: 4
                        color: pane.shell.dark ? "#29435c" : "#c9e3fb"; border.color: pane.blue
                    }
                    Glyph {
                        anchors.centerIn: parent; anchors.verticalCenterOffset: pane.grid && item.row.folder ? 3 : 0
                        name: item.iconName; pixels: !pane.grid ? 18 : item.row.folder ? 20 : 31
                        ink: item.row.folder ? (pane.inside ? pane.blue : pane.shell.gold)
                           : name === "pdf" ? pane.shell.danger : name === "spreadsheet" ? pane.shell.success
                           : name === "photo" ? (pane.shell.dark ? "#c6afff" : "#70569a") : pane.blue
                    }
                }
                Column {
                    anchors.left: parent.left; anchors.leftMargin: pane.grid ? 8 : 66
                    width: Math.max(0, item.width - (pane.grid ? 16 : pane.showDate ? 254 : 167))
                    y: pane.grid ? 60 : (item.height - height) / 2
                    Caption {
                        width: parent.width; text: item.row.name; elide: Text.ElideMiddle; color: pane.shell.ink
                        horizontalAlignment: pane.grid ? Text.AlignHCenter : Text.AlignLeft
                        font.pixelSize: 14
                    }
                    Caption {
                        visible: !!item.note
                        width: parent.width; text: item.note; font.pixelSize: 11
                        horizontalAlignment: pane.grid ? Text.AlignHCenter : Text.AlignLeft
                    }
                }
                Caption {
                    visible: !pane.grid && pane.showDate
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.right: parent.right; anchors.rightMargin: 99
                    width: 82; text: pane.modified(item.row.modified)
                    horizontalAlignment: Text.AlignLeft
                }
                Caption {
                    visible: !pane.grid
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.right: parent.right; anchors.rightMargin: 14
                    width: 80; text: pane.bytes(item.row.size); horizontalAlignment: Text.AlignRight
                }
            }
        }

        Item {
            Layout.fillHeight: true; Layout.fillWidth: true; Layout.minimumHeight: 0
            visible: !files.visible
            clip: true
            ColumnLayout {
                anchors.centerIn: parent; width: parent.width - 28; spacing: 9
                Glyph {
                    Layout.alignment: Qt.AlignHCenter
                    visible: parent.parent.height > 175
                    name: pane.inside && !pane.browse ? (backend.statusKey === "locked" ? "lock" : "vault") : "folder"
                    ink: pane.inside ? pane.blue : pane.shell.quiet; pixels: 36
                }
                Caption {
                    objectName: pane.prefix + "Notice"
                    Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap; maximumLineCount: 4
                    color: !pane.browse && backend.messageIsError ? pane.shell.danger : pane.shell.quiet
                    text: !pane.browse ? backend.message || (backend.exists
                            ? qsTr("Unlock to see the folders and files in this vault.")
                            : qsTr("Create a vault here, or choose another location."))
                        : pane.browser.busy ? qsTr("Reading folder…")
                        : pane.browser.failed ? qsTr("Couldn’t read this folder. Try again or choose another.")
                        : pane.listed ? (pane.filter ? qsTr("No matching items") : pane.partial ? qsTr("No visible items") : qsTr("This folder is empty"))
                        : pane.inside ? qsTr("Browse the unlocked vault.")
                        : pane.browser.inVault ? qsTr("Choose a folder outside this vault.") : qsTr("Choose a folder on this computer.")
                }
                ActionButton {
                    visible: !pane.listed && !pane.browser.busy && (!pane.inside || pane.browse || backend.ready)
                    Layout.alignment: Qt.AlignHCenter; Layout.maximumWidth: parent.width
                    objectName: !pane.inside ? "localPick" : pane.browse ? "vaultBrowse" : backend.exists ? "vaultUnlock" : "vaultCreate"
                    text: !pane.inside ? qsTr("Choose folder…") : pane.browse ? qsTr("Open vault folder")
                        : backend.exists ? qsTr("Unlock vault") : qsTr("Create vault…")
                    enabled: pane.idle; primary: true
                    onClicked: {
                        if (!pane.inside) pane.pickLocal()
                        else if (pane.browse) pane.browser.showVault()
                        else if (backend.exists) pane.unlockVault()
                        else pane.createVault()
                    }
                }
                ActionButton {
                    visible: pane.inside && !pane.browse && backend.exists && backend.ready && !!backend.privateView?.available
                    Layout.alignment: Qt.AlignHCenter; Layout.maximumWidth: parent.width
                    objectName: "vaultOpenPrivate"
                    text: qsTr("Open in Prokyon")
                    glyph: "eye"; primary: true; enabled: pane.idle
                    onClicked: pane.openPrivate()
                }
                ActionButton {
                    visible: pane.inside && !pane.browse && !backend.mounted && !backend.busy
                    objectName: pane.prefix + "Choose"; text: qsTr("Choose another vault…")
                    Layout.alignment: Qt.AlignHCenter
                    enabled: pane.idle; onClicked: pane.chooseVault()
                }
            }
            TapHandler {
                acceptedButtons: Qt.RightButton; enabled: pane.editable
                onTapped: eventPoint => createMenu.popup(parent, eventPoint.position)
            }
        }

        Rectangle { visible: pane.listed; Layout.fillWidth: true; implicitHeight: 1; color: pane.shell.outline }
        Rectangle {
            visible: pane.listed
            Layout.fillWidth: true; implicitHeight: 44; color: pane.color
            RowLayout {
                anchors.fill: parent; anchors.margins: 5; spacing: 4
                Caption {
                    Layout.leftMargin: 6; Layout.fillWidth: true
                    text: pane.selected.length ? qsTr("%1 selected").arg(pane.selected.length) +
                          (pane.compact ? "" : "  ·  " + pane.bytes(pane.selectedBytes))
                        : pane.partial ? qsTr("%1 shown · partial list").arg(pane.entries.length)
                        : pane.entries.length === 1 ? qsTr("1 item") : qsTr("%1 items").arg(pane.entries.length)
                }
                ActionButton {
                    visible: !pane.selected.length; enabled: pane.idle
                    objectName: pane.inside ? "vaultManageFolders" : "localChooseFolder"
                    text: pane.inside ? qsTr("Manage folders") : qsTr("Choose folder…")
                    glyph: pane.inside ? "settings" : "folder"
                    onClicked: pane.inside ? pane.manageFolders() : pane.pickLocal()
                }
                IconButton {
                    objectName: pane.prefix + "Shield"
                    visible: !!pane.oneFile; enabled: pane.idle
                    glyph: "shield"; text: qsTr("Open this file in Shield"); ink: pane.blue
                    onClicked: pane.shieldFile(pane.selected[0])
                }
                IconButton {
                    objectName: pane.prefix + "Share"
                    visible: !!pane.oneFile; enabled: pane.idle && backend.singleFile.available
                    glyph: "share"; text: qsTr("Share an encrypted copy"); ink: pane.blue
                    onClicked: pane.shareFile(pane.selected[0])
                }
                ActionButton {
                    objectName: pane.prefix + "Transfer"
                    visible: pane.selected.length > 0; Layout.maximumWidth: pane.width * 0.65
                    text: pane.needsUnlock ? qsTr("Unlock separately") : pane.inside && pane.oneFile.endsWith(".pqk") ? qsTr("Export .pqk…") : pane.inside ? qsTr("Export copy…")
                                          : qsTr("Send to %1…").arg(pane.vaultName)
                    primary: true
                    enabled: !pane.needsUnlock && pane.idle && (backend.canBrowse || (!pane.inside && backend.exists && backend.ready))
                    onClicked: pane.transfer()
                }
            }
        }
    }
    Menu {
        id: createMenu
        objectName: pane.prefix + "NewMenu"
        enabled: pane.editable
        width: Math.min(255, pane.width - 16)
        padding: 4
        background: Rectangle { color: pane.shell.canvas; border.color: pane.shell.outline; radius: 6 }
        component NewChoice: MenuItem {
            id: choice
            required property string type
            required property string glyph
            implicitHeight: 37
            background: Rectangle { color: choice.highlighted ? pane.wash : "transparent"; radius: 4 }
            contentItem: RowLayout {
                spacing: 10
                Glyph { name: choice.glyph; pixels: 17; ink: pane.blue }
                Caption { text: choice.text; Layout.fillWidth: true; color: pane.shell.ink; font.pixelSize: 14 }
                Caption { text: choice.type === "folder" ? "" : "." + choice.type }
            }
            onTriggered: if (pane.editable) pane.newItem(type)
        }
        NewChoice { objectName: pane.prefix + "NewTxt"; text: qsTr("Text file"); type: "txt"; glyph: "document" }
        NewChoice { objectName: pane.prefix + "NewMd"; text: qsTr("Markdown note"); type: "md"; glyph: "code" }
        MenuSeparator {}
        NewChoice { objectName: pane.prefix + "NewOdt"; text: qsTr("Document"); type: "odt"; glyph: "edit" }
        NewChoice { objectName: pane.prefix + "NewOds"; text: qsTr("Spreadsheet"); type: "ods"; glyph: "spreadsheet" }
        MenuSeparator {}
        NewChoice { objectName: pane.prefix + "MenuFolder"; text: qsTr("New folder…"); type: "folder"; glyph: "folder" }
    }
}
