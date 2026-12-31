import Foundation

// A shortcut holds no credentials. Every use still requires SelectedFolder
// validation and a fresh unlock through the helper.
struct SavedVault: Identifiable, Codable, Equatable {
    var id = UUID()
    var name: String
    let path: String
    var pinned = false
    var remembered = true
    var url: URL { URL(fileURLWithPath: path, isDirectory: true) }

    static func label(_ proposed: String) -> String? {
        let trimmed = proposed.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, trimmed.count <= 60,
              trimmed.rangeOfCharacter(from: .controlCharacters) == nil else { return nil }
        return trimmed
    }
}

struct VaultLibrary: Codable {
    private static let key = "VaultLibrary.v1"
    private(set) var items: [SavedVault] = []
    private(set) var selectedID: UUID?
    var selection: SavedVault? { items.first { $0.id == selectedID } }

    static func load(_ defaults: UserDefaults) -> Self {
        guard let bytes = defaults.data(forKey: key),
              let saved = try? JSONDecoder().decode(Self.self, from: bytes) else { return Self() }
        var seen = Set<UUID>()
        var paths = Set<String>()
        var library = Self()
        library.items = saved.items.filter {
            $0.remembered && $0.path.hasPrefix("/") && !$0.path.utf8.contains(0) &&
            SavedVault.label($0.name) != nil && seen.insert($0.id).inserted && paths.insert($0.path).inserted
        }
        library.selectedID = library.items.first { $0.id == saved.selectedID }?.id ?? library.items.first?.id
        return library
    }

    func save(_ defaults: UserDefaults) {
        var copy = self
        copy.items.removeAll { !$0.remembered }
        if copy.selection == nil { copy.selectedID = copy.items.first?.id }
        if copy.items.isEmpty { defaults.removeObject(forKey: Self.key) }
        else if let encoded = try? JSONEncoder().encode(copy) { defaults.set(encoded, forKey: Self.key) }
    }

    mutating func record(_ folder: URL, label: String, remember: Bool) {
        let existing = items.first { $0.path == folder.path }
        let name = SavedVault.label(label) ?? SavedVault.label(folder.lastPathComponent) ?? "Vault"
        var item = existing ?? SavedVault(name: name, path: folder.path)
        item.name = name
        item.remembered = remember
        items.removeAll { $0.id == item.id }
        items.insert(item, at: 0)
        selectedID = item.id
    }

    mutating func edit(_ id: UUID, change: (inout SavedVault) -> Void) {
        guard let index = items.firstIndex(where: { $0.id == id }) else { return }
        change(&items[index])
    }

    mutating func remove(_ id: UUID) {
        items.removeAll { $0.id == id }
        if selectedID == id { selectedID = items.first?.id }
    }
}

enum LibraryAction {
    case add, create, find, unlock(SavedVault)
}

struct ActivityEvent: Identifiable {
    let id = UUID()
    let time = Date()
    let summary: String
}

extension Workspace {
    var vaults: [SavedVault] {
        library.items.filter(\.pinned) + library.items.filter { !$0.pinned }
    }
    var selectedVault: SavedVault? { library.selection }
    var currentName: String { selectedVault?.name ?? vaultFolder?.url.lastPathComponent ?? "Vault" }

    func renameVault(_ item: SavedVault, to name: String) {
        guard let valid = SavedVault.label(name) else { return }
        library.edit(item.id) { $0.name = valid }
    }

    func togglePin(_ item: SavedVault) {
        library.edit(item.id) { $0.pinned.toggle() }
    }

    func forgetVault(_ item: SavedVault) {
        guard phase == .locked || (unlocked && item.id != selectedVault?.id) else { return }
        library.remove(item.id)
        unavailable.remove(item.id)
        notice = Notice("Shortcut removed. Your encrypted vault is still on disk.")
    }

    func unlockSaved(_ item: SavedVault) {
        guard available, phase == .locked, library.items.contains(item) else { return }
        guard VaultFinder.isCandidate(item.url), let folder = try? SelectedFolder(item.url) else {
            unavailable.insert(item.id)
            notice = Notice("Vault unavailable. Reconnect its drive or use Find vaults if you moved it.", .warning)
            return
        }
        unavailable.remove(item.id)
        selected(folder, for: .vault(.unlock))
    }

    func requestLibraryAction(_ destination: LibraryAction) {
        guard available else { return }
        if unlocked {
            if case .unlock(let item) = destination, item.id == selectedVault?.id {
                navigate(to: [])
                return
            }
            nextVaultAction = destination
            dialog = .switchVault
            return
        }
        guard phase == .locked else { return }
        switch destination {
        case .create: choose(.vault(.create))
        case .add: choose(.vault(.unlock))
        case .find: choose(.find)
        case .unlock(let item): unlockSaved(item)
        }
    }

    func showPanel(_ kind: Dialog, item: SavedVault? = nil) {
        guard available else { return }
        editingVault = item
        if let item { vaultLabel = item.name }
        dialog = kind
    }

    func showPlace(_ directory: FileManager.SearchPathDirectory) {
        guard available, let url = FileManager.default.urls(for: directory, in: .userDomainMask).first,
              let place = try? SelectedFolder(url) else {
            notice = Notice("Choose the folder to grant access to it.", .warning)
            return
        }
        selected(place, for: .local)
    }

    func recordEvent(_ summary: String) {
        events.insert(ActivityEvent(summary: summary), at: 0)
        if events.count > 25 { events.removeLast() }
    }

    // Build 38 kept no vault registry. Use the app's own last folder as a
    // one-time suggestion. Never mount volumes, search siblings or auto-unlock.
    func suggestPreviousLocation() {
        let key = "DidCheckPreviousLocation"
        guard !defaults.bool(forKey: key) else { return }
        defaults.set(true, forKey: key)
        guard vaults.isEmpty, let data = defaults.data(forKey: "NSOSPLastRootDirectory") else { return }
        var stale = false
        guard let url = try? URL(resolvingBookmarkData: data, options: [.withoutUI, .withoutMounting],
                                relativeTo: nil, bookmarkDataIsStale: &stale),
              url.isFileURL, (url.host ?? "").isEmpty,
              (try? url.resourceValues(forKeys: [.volumeIsLocalKey]).volumeIsLocal) == true
        else { return }
        if VaultFinder.isCandidate(url) {
            previousLocation = url
        } else {
            searchStart = url
        }
    }

    func openCandidate(_ url: URL) {
        guard phase == .locked, VaultFinder.isCandidate(url), let folder = try? SelectedFolder(url) else {
            notice = Notice("This vault is unavailable. Reconnect its drive or choose its folder.", .warning)
            return
        }
        if dialog == .results { dismissDialog() }
        selected(folder, for: .vault(.unlock))
    }

    func findVaults(in folder: SelectedFolder) {
        guard phase == .locked, available else { return }
        found = nil
        dialog = .results
        let search = Task.detached(priority: .userInitiated) {
            try folder.validate()
            let results = try VaultFinder.find(under: folder.url)
            try folder.validate()
            return results
        }
        finder = Task {
            let results = await withTaskCancellationHandler {
                try? await search.value
            } onCancel: { search.cancel() }
            guard !Task.isCancelled, dialog == .results else { return }
            found = results ?? VaultFinder.Results(folders: [], incomplete: true)
            finder = nil
        }
    }
}
