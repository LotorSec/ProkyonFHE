import SwiftUI

private enum Appearance: String, CaseIterable, Identifiable {
    case system = "System", light = "Light", dark = "Dark"
    var id: Self { self }
    var value: NSAppearance? {
        switch self {
        case .system: return nil
        case .light: return NSAppearance(named: .aqua)
        case .dark: return NSAppearance(named: .darkAqua)
        }
    }
}

private struct BrandMark: View {
    var body: some View {
        Image(nsImage: NSApp.applicationIconImage)
            .resizable().interpolation(.high).scaledToFit()
            .frame(width: 40, height: 40).accessibilityHidden(true)
    }
}

struct WorkspaceView: View {
    @ObservedObject var model: Workspace
    @AppStorage("appearance") private var appearance: Appearance = .system
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 11) {
                Button { model.sidebarHidden.toggle() } label: {
                    Image(systemName: "sidebar.left").font(.system(size: 17))
                }.buttonStyle(.plain)
                    .help(model.sidebarHidden ? "Show sidebar (⌘B)" : "Hide sidebar (⌘B)")
                    .accessibilityLabel(model.sidebarHidden ? "Show sidebar" : "Hide sidebar")
                BrandMark()
                Text("Prokyon").font(.title2.weight(.semibold))
                Spacer()
                if model.sidebarHidden {
                    Menu {
                        ForEach(model.vaults) { item in
                            Button(item.name) { model.requestLibraryAction(.unlock(item)) }
                        }
                        Divider()
                        Button("New vault…") { model.requestLibraryAction(.create) }
                        Button("Open existing…") { model.requestLibraryAction(.add) }
                        Button("Find vaults…") { model.requestLibraryAction(.find) }
                    } label: { Label("Vaults", systemImage: "lock.stack") }
                    .fixedSize().disabled(!model.available)
                }
                Picker("Appearance", selection: $appearance) {
                    ForEach(Appearance.allCases) { option in Text(option.rawValue).tag(option) }
                }
                .pickerStyle(.segmented).labelsHidden().frame(width: 187).help("Appearance")
                .onChange(of: appearance) { _, value in NSApp.appearance = value.value }
                Divider().frame(height: 20).padding(.horizontal, 5)
                Button { model.lock() } label: {
                    Label("Lock", systemImage: "lock.fill").frame(minWidth: 58)
                }
                .disabled(!model.lockable).help("Lock (⌘L) or panic lock (⇧⌘L) to discard unsaved changes")
            }
            .padding(.horizontal, 21).padding(.vertical, 13)
            Divider()
            if let notice = model.notice {
                HStack(alignment: .firstTextBaseline, spacing: 9) {
                    Image(systemName: notice.tone == .warning ? "exclamationmark.triangle.fill" :
                            (notice.tone == .success ? "checkmark.circle.fill" : "info.circle.fill"))
                        .foregroundStyle(notice.tone == .warning ? Color.orange :
                                        (notice.tone == .success ? .green : .blue))
                    Text(notice.text).fixedSize(horizontal: false, vertical: true)
                    Spacer()
                    Button { model.notice = nil } label: { Image(systemName: "xmark") }
                        .buttonStyle(.plain).foregroundStyle(.secondary).accessibilityLabel("Dismiss notice")
                }
                .padding(.horizontal, 20).padding(.vertical, 10)
                .background((notice.tone == .warning ? Color.orange : Color.blue).opacity(0.08))
                Divider()
            }
            if model.unlocked {
                HStack(spacing: 9) {
                    if let watch = model.protection {
                        let destination = ([model.currentName] + watch.destination).joined(separator: " / ")
                        Label(watch.ready ? "Auto-protect on" : "Scanning…", systemImage: "shield.fill")
                            .foregroundStyle(.green).fixedSize()
                        Text(verbatim: watch.folder.url.lastPathComponent + " → " + destination)
                            .lineLimit(1).truncationMode(.middle)
                            .help(watch.folder.url.path + " → " + destination)
                        Spacer()
                        if !watch.changed.isEmpty {
                            Text("\(watch.changed.count) changed since copy")
                                .foregroundStyle(.orange).fixedSize()
                                .help("Later edits stay on this Mac. Use a new name to save an updated copy.")
                        }
                        Text("\(watch.verified) verified · \(watch.skipped) skipped or unverified")
                            .foregroundStyle(watch.skipped > 0 ? Color.orange : .secondary).fixedSize()
                        Button("Stop") { model.stopProtection() }
                            .help("Stop after any file currently being copied")
                    } else {
                        Label("Auto-protect off", systemImage: "shield")
                        Text(model.localFolder == nil ? "Choose a folder on this Mac to get started." :
                             "Copy new files into this vault folder until lock. Originals stay on this Mac.")
                            .foregroundStyle(.secondary).lineLimit(1)
                        Spacer()
                        Button("Set up…") { model.showPanel(.protect) }
                            .disabled(!model.available || model.localFolder == nil || model.scanning)
                    }
                }.font(.callout).padding(.horizontal, 20).frame(height: 36)
                Divider()
            }
            HStack(spacing: 0) {
                if !model.sidebarHidden {
                    VaultSidebar(model: model)
                        .frame(width: 223)
                        .transition(.move(edge: .leading).combined(with: .opacity))
                    Divider()
                }
                HSplitView {
                    MacPane(model: model).frame(minWidth: 341, idealWidth: 460, maxWidth: .infinity)
                    VaultPane(model: model).frame(minWidth: 398, idealWidth: 528, maxWidth: .infinity)
                }
                .layoutPriority(1)
            }
            .clipped()
            .animation(reduceMotion ? nil : .easeInOut(duration: 0.19), value: model.sidebarHidden)
            Divider()
            HStack(spacing: 8) {
                Button { model.showPanel(.help) } label: {
                    Label("Vault help & shortcuts", systemImage: "questionmark.circle")
                }.buttonStyle(.plain).disabled(!model.available)
                Spacer()
                if model.unlocked, let activity = model.activity {
                    ProgressView().controlSize(.small)
                    Text(activity).lineLimit(1)
                } else {
                    Label("Auto-lock · \(model.idleMinutes) min", systemImage: "timer")
                }
            }
            .font(.callout).foregroundStyle(.secondary).padding(.horizontal, 19).frame(height: 35)
        }
        .background(Color(nsColor: .windowBackgroundColor))
        .onAppear { NSApp.appearance = appearance.value }
        .tint(.accentColor)
        .sheet(item: $model.dialog) { item in
            VaultDialog(model: model, kind: item).interactiveDismissDisabled()
        }
    }
}

private struct PaneTitle<Controls: View>: View {
    let title: String
    let symbol: String
    @ViewBuilder var controls: () -> Controls
    var body: some View {
        HStack(spacing: 9) {
            Image(systemName: symbol).font(.system(size: 17, weight: .medium)).foregroundStyle(.blue)
            Text(title).font(.system(size: 16, weight: .semibold)).lineLimit(1)
            Spacer()
            controls()
        }
        .padding(.horizontal, 18).frame(height: 54)
    }
}

private struct EmptyState<Actions: View>: View {
    let icon: String
    let title: String
    let message: String
    @ViewBuilder var actions: () -> Actions

    var body: some View {
        VStack(spacing: 12) {
            Image(systemName: icon).font(.system(size: 34, weight: .regular))
                .foregroundStyle(.blue).frame(width: 66, height: 60)
                .background(.blue.opacity(0.09), in: RoundedRectangle(cornerRadius: 15))
                .accessibilityHidden(true)
            Text(title).font(.title3.weight(.semibold))
            Text(message).foregroundStyle(.secondary).multilineTextAlignment(.center)
                .fixedSize(horizontal: false, vertical: true).frame(maxWidth: 305)
            actions().controlSize(.large).padding(.top, 5)
        }
        .padding(16).frame(maxWidth: .infinity, maxHeight: .infinity)
    }
}

private struct FolderBar<Content: View>: View {
    @ViewBuilder var content: () -> Content
    var body: some View {
        HStack(spacing: 7) { content() }
            .font(.callout).foregroundStyle(.secondary)
            .padding(.horizontal, 18).frame(maxWidth: .infinity, alignment: .leading).frame(height: 35)
            .background(Color.primary.opacity(0.035))
        Divider()
    }
}

struct FileRow: View {
    let entry: Entry
    private var symbol: String {
        if entry.folder { return "folder.fill" }
        switch (entry.name as NSString).pathExtension.lowercased() {
        case "txt", "md", "markdown", "rtf", "doc", "docx": return "doc.text"
        case "pdf": return "doc.richtext"
        case "png", "jpg", "jpeg", "gif", "tiff", "heic", "webp": return "photo"
        case "mp4", "mov", "m4v": return "film"
        case "aac", "mp3", "wav", "m4a": return "waveform"
        case "zip", "gz", "tar": return "doc.zipper"
        default: return "doc"
        }
    }

    var body: some View {
        HStack(spacing: 10) {
            Image(systemName: symbol).font(.system(size: 15)).frame(width: 20)
                .foregroundStyle(entry.folder ? Color.blue : .secondary)
            Text(entry.name).lineLimit(1).truncationMode(.middle)
            Spacer()
            if entry.folder {
                Image(systemName: "chevron.right").font(.caption.weight(.semibold)).foregroundStyle(.secondary)
            } else {
                Text(ByteCountFormatter.string(fromByteCount: entry.size, countStyle: .file))
                    .font(.callout.monospacedDigit()).foregroundStyle(.secondary)
            }
        }
        .frame(height: 30).contentShape(Rectangle())
    }
}

private struct MacPane: View {
    @ObservedObject var model: Workspace
    @State private var query = ""
    @State private var order = FileOrder.name

    var body: some View {
        let visible = order.rows(model.localFiles.map(\.entry), matching: query)
        VStack(spacing: 0) {
            PaneTitle(title: "This Mac", symbol: "desktopcomputer") {
                if model.localFolder != nil {
                    Button("Choose folder…") { model.choose(.local) }.disabled(!model.available)
                    Button { model.refreshLocal() } label: { Image(systemName: "arrow.clockwise") }
                        .disabled(!model.available || model.scanning).help("Refresh local files")
                }
            }
            Divider()
            FolderBar {
                Image(systemName: "folder")
                Text(model.localFolder?.url.path ?? "No folder chosen").lineLimit(1).truncationMode(.middle)
            }
            if model.localFolder != nil {
                FileTools(query: $query, order: $order, selection: $model.localSelection)
                    .disabled(!model.available || model.scanning)
            }
            Group {
                if model.scanning {
                    ProgressView("Reading files…").controlSize(.small)
                } else if model.localFolder == nil {
                    EmptyState(icon: "folder.badge.plus", title: "Choose a folder",
                               message: "Browse regular files in one folder. Hidden files and symbolic links stay out of the list.") {
                        Button("Choose folder…") { model.choose(.local) }.disabled(!model.available)
                    }
                } else if model.localFiles.isEmpty {
                    EmptyState(icon: "folder", title: "No files to send",
                               message: "Choose visible regular files with names up to 175 UTF-8 bytes. Links and reserved names are excluded.") {}
                } else if visible.isEmpty {
                    EmptyState(icon: "magnifyingglass", title: "No matching files",
                               message: "Try another name or clear the filter.") {
                        Button("Clear filter") { query = "" }
                    }
                } else {
                    List(visible, selection: $model.localSelection) { entry in
                        HStack {
                            FileRow(entry: entry)
                            if let watch = model.protection, watch.folder == model.localFolder,
                               watch.changed.contains(entry.id) {
                                Label("Changed since copy", systemImage: "exclamationmark.triangle")
                                    .labelStyle(.iconOnly).foregroundStyle(.orange)
                                    .help("Changed since copy. The original vault copy is unchanged.")
                            }
                        }.tag(entry.id)
                    }
                    .listStyle(.inset).disabled(model.busy)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(Color(nsColor: .textBackgroundColor))
            Divider()
            HStack {
                Text(model.localSelection.isEmpty ? (visible.count == 1 ? "1 file" : "\(visible.count) files") :
                     "\(model.localSelection.count) selected")
                    .lineLimit(1).foregroundStyle(.secondary)
                Spacer()
                Button { model.reviewSend() } label: { Label("Send & verify…", systemImage: "arrow.right.circle.fill") }
                    .controlSize(.large).buttonStyle(.borderedProminent).disabled(!model.canSend)
                    .disabled(!model.localSelection.allSatisfy { FileOrder.matches($0, query) })
                    .help("Review selected files before copying them into the open vault")
            }.padding(.horizontal, 18).frame(height: 60)
        }
        .onChange(of: model.localFolder) { _, _ in query = "" }
    }
}

private struct VaultPane: View {
    @ObservedObject var model: Workspace
    @State private var query = ""
    @State private var order = FileOrder.name

    var body: some View {
        let visible = order.rows(model.entries, matching: query)
        VStack(spacing: 0) {
            PaneTitle(title: "Vault", symbol: model.unlocked ? "lock.open" : "lock") {
                if model.unlocked {
                    Button("New folder…") { model.compose(.folder) }
                        .disabled(!model.available).help("Create a folder here")
                    Menu {
                        Button("New folder…") { model.compose(.folder) }
                        Button("New note…") { model.compose(.note) }
                        Divider()
                        Button("Choose folders…") { model.compose(.starters) }
                    } label: { Label("New", systemImage: "plus") }
                        .fixedSize().disabled(!model.available)
                    Button { model.navigate(to: model.directory) } label: { Image(systemName: "arrow.clockwise") }
                        .disabled(!model.available).help("Refresh vault")
                } else if model.phase == .locked {
                    Text("Locked").font(.callout.weight(.medium)).foregroundStyle(.secondary)
                }
            }
            Divider()
            FolderBar {
                if model.unlocked {
                    Button { model.navigate(to: Array(model.directory.dropLast())) } label: {
                        Image(systemName: "chevron.left").fontWeight(.semibold)
                    }
                    .buttonStyle(.plain).disabled(model.directory.isEmpty || !model.available).help("Parent folder")
                    Button { model.navigate(to: []) } label: {
                        Label(model.currentName, systemImage: "house")
                            .lineLimit(1).truncationMode(.middle)
                    }
                    .buttonStyle(.plain).disabled(!model.available).help("Vault root")
                    if !model.directory.isEmpty {
                        Image(systemName: "chevron.right").font(.caption)
                        Text(model.directory.joined(separator: "  /  ")).lineLimit(1).truncationMode(.head)
                    }
                } else {
                    Text(model.phase == .closing ? "Ending session…" : (model.selectedVault?.name ?? "My vaults"))
                        .lineLimit(1).truncationMode(.middle)
                }
            }
            if model.unlocked {
                FileTools(query: $query, order: $order, selection: $model.vaultSelection)
                    .disabled(!model.available)
            }
            content(visible).frame(maxWidth: .infinity, maxHeight: .infinity)
                .background(Color(nsColor: .textBackgroundColor))
            Divider()
            HStack {
                if model.unlocked {
                    Text(model.vaultSelection.isEmpty ? (visible.count == 1 ? "1 item" : "\(visible.count) items") :
                         "\(model.vaultSelection.count) selected")
                        .lineLimit(1).foregroundStyle(.secondary)
                    Spacer()
                    Button { model.editNote() } label: { Label("Edit", systemImage: "square.and.pencil") }
                        .disabled(!model.available || model.editableNote == nil)
                        .disabled(!model.vaultSelection.allSatisfy { FileOrder.matches($0, query) })
                        .help("Edit one UTF-8 .txt, .md or .markdown file up to 1 MiB in the vault")
                    Button { model.choose(.export) } label: { Label("Export readable copies…", systemImage: "square.and.arrow.up") }
                        .controlSize(.large).disabled(!model.canExport)
                        .disabled(!model.vaultSelection.allSatisfy { FileOrder.matches($0, query) })
                } else {
                    Text("Readable exports require confirmation.").foregroundStyle(.secondary)
                    Spacer()
                }
            }.padding(.horizontal, 18).frame(height: 60)
        }
        .onChange(of: model.directory) { _, _ in query = "" }
        .onChange(of: model.unlocked) { _, _ in query = "" }
    }

    @ViewBuilder private func content(_ visible: [Entry]) -> some View {
        switch model.phase {
        case .locked:
            if let item = model.selectedVault {
                EmptyState(icon: "lock.fill", title: item.name,
                           message: model.unavailable.contains(item.id) ? "Reconnect the drive or find the vault’s new location." :
                            "This vault is locked. Unlock it to browse your files.") {
                    VStack(spacing: 12) {
                        Button("Unlock") { model.unlockSaved(item) }
                            .buttonStyle(.borderedProminent)
                        if model.retrySeconds > 0 {
                            Text("Next unlock in \(model.retrySeconds)s").font(.callout).foregroundStyle(.secondary)
                        }
                        Button("Find vaults…") { model.requestLibraryAction(.find) }.buttonStyle(.link)
                    }.disabled(!model.available)
                }
            } else if let url = model.previousLocation {
                EmptyState(icon: "lock.fill", title: url.lastPathComponent,
                           message: "Found a vault in the last folder you chose. Unlock to add it to My vaults.") {
                    HStack {
                        Button("Find another…") { model.requestLibraryAction(.find) }
                        Button("Unlock") { model.openCandidate(url) }.buttonStyle(.borderedProminent)
                    }.disabled(!model.available)
                }
            } else {
                EmptyState(icon: "lock.shield", title: "Your vaults",
                           message: "Create a vault or find one you already have. Saved vaults appear in the sidebar.") {
                    HStack(spacing: 10) {
                        Button("Find vaults…") { model.requestLibraryAction(.find) }
                        Button("New vault…") { model.requestLibraryAction(.create) }.buttonStyle(.borderedProminent)
                    }.disabled(!model.available)
                }
            }
        case .creating, .opening, .closing:
            ProgressView(model.activity ?? "Closing vault…").controlSize(.small)
        case .unlocked:
            if model.entries.isEmpty {
                EmptyState(icon: "folder", title: "This folder is empty",
                           message: "Send files from This Mac or use New to create a note or folder.") {
                    if model.directory.isEmpty {
                        Button("Choose folders…") { model.compose(.starters) }.disabled(!model.available)
                    }
                }
            } else if visible.isEmpty {
                EmptyState(icon: "magnifyingglass", title: "No matching items",
                           message: "Try another name or clear the filter.") {
                    Button("Clear filter") { query = "" }
                }
            } else {
                List(selection: $model.vaultSelection) {
                    ForEach(visible) { entry in
                        if entry.folder {
                            Button { model.navigate(to: model.directory + [entry.name]) } label: { FileRow(entry: entry) }
                                .buttonStyle(.plain).selectionDisabled()
                        } else {
                            FileRow(entry: entry).tag(entry.id)
                        }
                    }
                }
                .listStyle(.inset).disabled(model.busy)
            }
        }
    }
}

private enum FileOrder: String, CaseIterable {
    case name = "Name, A to Z"
    case reverseName = "Name, Z to A"
    case smallest = "Size, smallest first"
    case largest = "Size, largest first"

    var label: String { self == .name || self == .reverseName ? "Name" : "Size" }
    var arrow: String { self == .name || self == .smallest ? "arrow.up" : "arrow.down" }

    static func matches(_ name: String, _ query: String) -> Bool {
        query.isEmpty || name.localizedStandardContains(query)
    }

    func rows(_ entries: [Entry], matching query: String) -> [Entry] {
        let visible = query.isEmpty ? entries : entries.filter { Self.matches($0.name, query) }
        // Both source lists arrive in natural name order with folders first.
        guard self != .name else { return visible }
        return visible.sorted { a, b in
            if a.folder != b.folder { return a.folder }
            if self == .reverseName { return a.name.localizedStandardCompare(b.name) == .orderedDescending }
            // Stable sorting preserves the natural name order of folders and size ties.
            guard !a.folder else { return false }
            return self == .smallest ? a.size < b.size : a.size > b.size
        }
    }
}

private struct FileTools: View {
    @Binding var query: String
    @Binding var order: FileOrder
    @Binding var selection: Set<String>

    // Drop hidden selections before they can be included in a transfer.
    private var filter: Binding<String> {
        Binding(get: { query }, set: { value in
            selection = selection.filter { FileOrder.matches($0, value) }
            query = value
        })
    }

    var body: some View {
        HStack(spacing: 8) {
            Image(systemName: "magnifyingglass").foregroundStyle(.secondary)
            TextField("Filter by name", text: filter)
                .textFieldStyle(.plain).autocorrectionDisabled()
                .accessibilityLabel("Filter this folder by name")
            if !query.isEmpty {
                Button { query = "" } label: { Image(systemName: "xmark.circle.fill") }
                    .buttonStyle(.plain).foregroundStyle(.secondary).help("Clear filter")
                    .accessibilityLabel("Clear filter")
            }
            Menu {
                Picker("Sort by", selection: $order) {
                    ForEach(FileOrder.allCases, id: \.self) { option in
                        Text(option.rawValue).tag(option)
                    }
                }.pickerStyle(.inline)
            } label: {
                Label(order.label, systemImage: order.arrow)
            }
            .menuStyle(.borderlessButton).fixedSize()
            .help("Sort this folder").accessibilityLabel("Sort by \(order.rawValue)")
        }
        .font(.callout).padding(.horizontal, 18).frame(height: 34)
        Divider()
    }
}
