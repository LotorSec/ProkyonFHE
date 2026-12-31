import AppKit
import SwiftUI

enum Phase { case locked, creating, opening, unlocked, closing }
enum Dialog: String, Identifiable {
    case credentials, folder, note, protect, starters, review, rename, forget, switchVault, settings, help, activity, results
    var id: String { rawValue }
}
enum Destination { case local, vault(VaultAction), export, find }

struct Notice {
    enum Tone { case info, success, warning }
    let text: String
    let tone: Tone
    init(_ text: String, _ tone: Tone = .info) {
        self.text = text
        self.tone = tone
    }
}

@MainActor
final class Workspace: ObservableObject {
    @Published private(set) var phase: Phase = .locked
    @Published private(set) var directory: [String] = []
    @Published private(set) var entries: [Entry] = []
    @Published private(set) var localFolder: SelectedFolder?
    @Published private(set) var localFiles: [SelectedFolder.LocalFile] = []
    @Published private(set) var vaultFolder: SelectedFolder?
    @Published private(set) var scanning = false
    @Published private(set) var activity: String?
    @Published private(set) var plan: TransferPlan?
    @Published private(set) var action: VaultAction = .unlock
    @Published private(set) var choosing = false
    @Published var localSelection = Set<String>()
    @Published var vaultSelection = Set<String>()
    @Published var notice: Notice?
    @Published var dialog: Dialog?
    @Published var password = ""
    @Published var confirmation = ""
    @Published var draftName = ""
    @Published var draftText = ""
    @Published private(set) var editRevision: String?
    weak var noteView: NSTextView?
    @Published private(set) var protection: Protection?
    private var watcher: Task<Void, Never>?
    @Published private(set) var retrySeconds = 0

    let defaults: UserDefaults
    @Published var library: VaultLibrary { didSet { library.save(defaults) } }
    @Published var sidebarHidden: Bool { didSet { defaults.set(sidebarHidden, forKey: "SidebarHidden") } }
    @Published var idleMinutes: Int { didSet { defaults.set(idleMinutes, forKey: "IdleMinutes") } }
    @Published var rememberByDefault: Bool { didSet { defaults.set(rememberByDefault, forKey: "RememberVaults") } }
    @Published var unavailable = Set<UUID>()
    @Published var vaultLabel = ""
    @Published var rememberVault = true
    @Published var openAfterCreation = false
    @Published var starterSelection = Set<String>()
    @Published var customStarter = ""
    @Published var extraFolders: [String] = []
    @Published var editingVault: SavedVault?
    @Published var events: [ActivityEvent] = []
    @Published var found: VaultFinder.Results?
    @Published var previousLocation: URL?
    @Published var searchStart: URL?
    var nextVaultAction: LibraryAction?
    var finder: Task<Void, Never>?
    private var afterLock: LibraryAction?

    weak var window: NSWindow?
    private var openPanel: NSOpenPanel?
    private var scanner: Task<Void, Never>?
    private var worker: Task<Void, Never>?
    private var session: HelperSession?
    private var progress: TransferReport?
    private var throttle = UnlockThrottle()
    private var lastInput = ProcessInfo.processInfo.systemUptime
    private let executable: URL
    private var scanID = UUID()
    private var quitHandler: (() -> Void)?

    init(executable: URL = HelperSession.bundledExecutable, defaults: UserDefaults = .standard) {
        self.defaults = defaults
        self.library = VaultLibrary.load(defaults)
        self.sidebarHidden = defaults.bool(forKey: "SidebarHidden")
        self.rememberByDefault = defaults.object(forKey: "RememberVaults") as? Bool ?? true
        let minutes = defaults.integer(forKey: "IdleMinutes")
        self.idleMinutes = [1, 5, 10, 15].contains(minutes) ? minutes : 15
        self.executable = executable
    }

    var busy: Bool { activity != nil || phase == .closing }
    var available: Bool { !busy && dialog == nil && !choosing }
    var unlocked: Bool { phase == .unlocked }
    var lockable: Bool {
        phase != .closing && (phase != .locked || dialog != nil || choosing || localFolder != nil)
    }
    var selectedSources: [SelectedFolder.LocalFile] { localFiles.filter { localSelection.contains($0.id) } }
    var selectedExports: [Entry] { entries.filter { !$0.folder && vaultSelection.contains($0.id) } }
    var canSend: Bool { available && unlocked && !scanning && !localSelection.isEmpty }
    var canExport: Bool { available && unlocked && !selectedExports.isEmpty }
    var canSubmit: Bool {
        Rules.password(password, creating: action == .create) &&
        SavedVault.label(vaultLabel) != nil && (action != .create || validStarters) &&
        (action == .create ? Rules.matches(password, confirmation) : retrySeconds == 0)
    }
    var nameTaken: Bool { editRevision == nil && entries.contains { $0.name == draftName } }
    var editableNote: Entry? {
        guard vaultSelection.count == 1, let item = selectedExports.first,
              Rules.note(item.name), item.size <= Rules.textLimit else { return nil }
        return item
    }

    func input(at now: TimeInterval = ProcessInfo.processInfo.systemUptime) {
        // A delayed timer must not let the first event after the deadline revive a session.
        tick(at: now)
        lastInput = now
    }

    func tick(at now: TimeInterval = ProcessInfo.processInfo.systemUptime) {
        let remaining = throttle.remaining(at: now)
        if retrySeconds != remaining { retrySeconds = remaining }
        if lockable && now - lastInput >= Double(idleMinutes * 60) {
            lock(reason: Notice("Locked after inactivity."))
        }
    }

    func choose(_ destination: Destination) {
        guard available, let window else { return }
        let panel = NSOpenPanel()
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.allowsMultipleSelection = false
        panel.resolvesAliases = false
        panel.showsHiddenFiles = false
        switch destination {
        case .local:
            panel.message = "Choose a folder to browse regular files on this Mac."
            panel.prompt = "Choose folder"
        case .vault(let action):
            guard phase == .locked else { return }
            panel.canCreateDirectories = action == .create
            panel.message = action == .create
                ? "Choose the parent folder for a new hidden .prokyon-vault folder."
                : "Choose the parent folder containing .prokyon-vault."
            panel.prompt = action == .create ? "Use this folder" : "Open vault"
        case .find:
            guard phase == .locked else { return }
            panel.directoryURL = searchStart
            panel.message = "Look for Prokyon vaults in this folder and its subfolders. Files stay closed."
            panel.prompt = "Find vaults"
        case .export:
            guard canExport else { return }
            panel.canCreateDirectories = true
            panel.message = "Choose a destination for readable, unencrypted copies. You’ll review before exporting."
            panel.prompt = "Choose destination"
        }
        openPanel = panel
        choosing = true
        panel.beginSheetModal(for: window) { [weak self, weak panel] response in
            guard let self, let panel, self.openPanel === panel else { return }
            self.openPanel = nil
            self.choosing = false
            guard response == .OK, let url = panel.url else { return }
            do {
                self.selected(try SelectedFolder(url), for: destination)
            } catch {
                self.notice = Notice("Choose an accessible folder outside the vault’s hidden storage, without symbolic links.", .warning)
            }
        }
    }

    func selected(_ folder: SelectedFolder, for destination: Destination) {
        guard available else { return }
        switch destination {
        case .local:
            localFolder = folder
            refreshLocal()
        case .vault(let action):
            guard phase == .locked else { return }
            clearDrafts()
            let previous = vaults.first { $0.path == folder.url.path }
            vaultLabel = previous?.name ?? SavedVault.label(folder.url.lastPathComponent) ?? "Vault"
            rememberVault = previous?.remembered ?? rememberByDefault
            self.action = action
            vaultFolder = folder
            notice = nil
            dialog = .credentials
        case .find:
            findVaults(in: folder)
        case .export:
            guard canExport else { return }
            plan = TransferPlan(exporting: selectedExports, from: directory, to: folder)
            dialog = .review
        }
    }

    func refreshLocal() {
        guard let folder = localFolder else { return }
        cancelScan()
        let token = scanID
        scanning = true
        let scan = Task.detached(priority: .userInitiated) { try folder.files() }
        scanner = Task {
            let files = await withTaskCancellationHandler {
                try? await scan.value
            } onCancel: { scan.cancel() }
            guard scanID == token, !Task.isCancelled else { return }
            localFiles = files ?? []
            scanning = false
            if files == nil { notice = Notice("Couldn’t read this folder. Choose it again or check access.", .warning) }
            scanner = nil
        }
    }

    private func cancelScan() {
        scanID = UUID()
        scanner?.cancel()
        scanner = nil
        scanning = false
        localFiles = []
        localSelection = []
    }

    func dismissDialog() {
        if dialog == .credentials || phase == .locked { vaultFolder = nil }
        finder?.cancel()
        finder = nil
        found = nil
        editingVault = nil
        nextVaultAction = nil
        dialog = nil
        clearDrafts()
    }

    private func clearDrafts() {
        password = ""
        confirmation = ""
        draftName = ""
        starterSelection = []
        customStarter = ""
        extraFolders = []
        openAfterCreation = false
        vaultLabel = ""
        noteView?.isEditable = false
        noteView?.string = ""
        noteView?.undoManager?.removeAllActions()
        noteView = nil
        editRevision = nil
        draftText = ""
        plan = nil
    }

    private func startHelper() throws -> HelperSession {
        let child = try HelperSession(executable: executable)
        session = child
        child.onExit = { [weak self, weak child] in
            guard let self, self.session === child, self.unlocked else { return }
            self.lock(reason: Notice("The vault helper stopped unexpectedly.", .warning))
        }
        return child
    }

    func authenticate() {
        let now = ProcessInfo.processInfo.systemUptime
        guard phase == .locked, dialog == .credentials, canSubmit, let folder = vaultFolder,
              action == .create || throttle.remaining(at: now) == 0 else { return }
        let creating = action == .create
        let name = vaultLabel
        let remember = rememberVault
        let folders = creating ? chosenStarters : []
        let stayOpen = !creating || openAfterCreation
        defer {
            clearDrafts()
            dialog = nil
        }
        do {
            try folder.validate()
            let initFrame = creating ? try Request(op: "init", parent: folder.url.path, password: password).frame() : nil
            let openFrame = (stayOpen || !folders.isEmpty)
                ? try Request(op: "open", parent: folder.url.path, password: password).frame() : nil
            let first = try startHelper()
            phase = creating ? .creating : .opening
            activity = creating ? "Creating vault…" : "Unlocking vault…"
            notice = nil
            worker = Task {
                var child = first
                var created = false
                do {
                    if let initFrame {
                        let result = try await child.request(initFrame)
                        try active(child)
                        guard result.ok else {
                            lock(reason: Notice(result.explanation("Couldn’t create a vault. Check the parent folder."), .warning))
                            return
                        }
                        let clean = await child.finishCreation()
                        try active(child)
                        guard clean else {
                            lock(reason: Notice("Creation didn’t finish cleanly. Check the folder before retrying.", .warning))
                            return
                        }
                        try folder.validate()
                        created = true
                        saveShortcut(folder, name: name, remember: remember)
                        recordEvent("Vault created")
                        guard openFrame != nil else {
                            lock(reason: Notice("Vault created. Choose Unlock when you’re ready.", .success))
                            return
                        }
                        // Init exits locked. Use a fresh session for the requested
                        // setup only. No credentials are written to the library.
                        activity = folders.isEmpty ? "Opening new vault…" : "Creating selected folders…"
                        child = try startHelper()
                    }
                    guard let openFrame else { throw SessionError.protocolError }
                    let result = try await child.request(openFrame)
                    try active(child)
                    guard result.ok else {
                        if !creating { recordFailure() }
                        let message = created ? "Vault created, but setup stopped. Unlock to check the folders." :
                            result.explanation("Couldn’t unlock. Check the folder and password.")
                        lock(reason: Notice(message, .warning))
                        return
                    }
                    if !creating {
                        throttle = UnlockThrottle()
                        retrySeconds = 0
                    }
                    var listing = try await list(child, at: [])
                    if !folders.isEmpty {
                        let report = try await createFolders(folders, in: child, existing: listing)
                        listing = try await list(child, at: [])
                        notice = report
                    }
                    try active(child)
                    guard child.running else { throw SessionError.disconnected }
                    try folder.validate()
                    if !created { saveShortcut(folder, name: name, remember: remember) }
                    if !stayOpen {
                        lock(reason: notice ?? Notice("Vault created and locked.", .success))
                        return
                    }
                    entries = listing
                    phase = .unlocked
                    recordEvent("Vault unlocked")
                    activity = nil
                    worker = nil
                } catch {
                    guard session === child, !Task.isCancelled else { return }
                    if created {
                        lock(reason: Notice("Vault created. Unlock it to check which folders were added.", .warning))
                    } else if let failure = error as? ListingFailure {
                        lock(reason: Notice(failure.message, .warning))
                    } else {
                        if !creating { recordFailure() }
                        lock(reason: Notice("The helper couldn’t complete the request. Check the vault and try again.", .warning))
                    }
                }
            }
        } catch {
            vaultFolder = nil
            notice = Notice("Couldn’t start. Check folder access and the bundled vault helper.", .warning)
        }
    }

    private func saveShortcut(_ folder: SelectedFolder, name: String, remember: Bool) {
        library.record(folder.url, label: name, remember: remember)
        if let item = selectedVault { unavailable.remove(item.id) }
        previousLocation = nil
        searchStart = nil
        sidebarHidden = false
    }

    private func recordFailure() {
        let now = ProcessInfo.processInfo.systemUptime
        throttle.failed(at: now)
        retrySeconds = throttle.remaining(at: now)
    }

    func confirmSwitch() {
        guard dialog == .switchVault, let destination = nextVaultAction, unlocked else { return }
        lock(then: destination)
    }

    func panicLock() {
        lock(reason: Notice("Panic lock complete. Drafts cleared and auto-protect off."))
    }

    func lock(reason: Notice? = nil, then destination: LibraryAction? = nil) {
        afterLock = destination
        guard phase != .closing else { return }
        if unlocked { recordEvent("Vault locked") }
        let interrupted = progress?.message(interrupted: true)
        let finalNotice = interrupted.map { Notice($0, .warning) } ?? reason ?? Notice("Vault locked.")
        phase = .closing
        notice = nil
        worker?.cancel()
        worker = nil
        stopProtection()
        session?.stop()
        activity = nil
        progress = nil
        cancelScan()
        localFolder = nil
        vaultFolder = nil
        entries = []
        directory = []
        vaultSelection = []
        dismissDialog()
        let panel = openPanel
        openPanel = nil
        choosing = false
        panel?.cancel(nil)
        window?.makeFirstResponder(nil)
        window?.undoManager?.removeAllActions()
        guard let child = session else { finishLock(finalNotice); return }
        Task {
            await child.waitForExit()
            guard session === child else { return }
            finishLock(finalNotice)
        }
    }

    private func finishLock(_ result: Notice) {
        session = nil
        phase = .locked
        notice = result
        let finished = quitHandler
        quitHandler = nil
        let pending = afterLock
        afterLock = nil
        if let finished { finished() }
        else if let pending { requestLibraryAction(pending) }
    }

    func prepareToQuit(_ completion: @escaping () -> Void) {
        quitHandler = completion
        lock()
    }

    private func active(_ child: HelperSession) throws {
        try Task.checkCancellation()
        guard session === child, phase != .closing else { throw CancellationError() }
    }

    private func command(_ child: HelperSession, _ request: Request) async throws -> Reply {
        try active(child)
        let result = try await child.request(request.frame())
        try active(child)
        return result
    }

    private func list(_ child: HelperSession, at path: [String]) async throws -> [Entry] {
        let reply = try await command(child, Request(op: "list", dir: path))
        guard reply.ok else {
            throw ListingFailure(message: reply.explanation("Couldn’t list this folder. Refresh or choose another folder."))
        }
        return try reply.listing()
    }

    private struct ListingFailure: Error { let message: String }

    private func perform(_ label: String, savingDraft: Bool = false, background: Bool = false,
                         work: @escaping (HelperSession) async throws -> Void) {
        guard unlocked, !busy, !choosing, (dialog == nil || savingDraft), let child = session else { return }
        if !background { notice = nil }
        activity = label
        worker = Task {
            do {
                try await work(child)
                try active(child)
            } catch {
                guard session === child, !Task.isCancelled else { return }
                if let failure = error as? ListingFailure {
                    notice = Notice(failure.message, .warning)
                } else {
                    lock(reason: Notice("Lost contact with the vault helper. Check the last operation after unlocking.", .warning))
                    return
                }
            }
            activity = nil
            progress = nil
            worker = nil
        }
    }
}

extension Workspace {
    func navigate(to path: [String]) {
        guard directory.starts(with: path) ||
                (path.dropLast().elementsEqual(directory) && entries.contains { $0.folder && $0.name == path.last }) else { return }
        perform("Reading vault…") { [self] child in
            entries = try await list(child, at: path)
            directory = path
            vaultSelection = []
        }
    }

    func compose(_ kind: Dialog) {
        guard unlocked, available, [.note, .folder, .starters].contains(kind) else { return }
        clearDrafts()
        notice = nil
        dialog = kind
    }

    func editNote() {
        guard let item = editableNote else { return }
        perform("Opening private note…") { [self] child in
            let result = try await command(child, Request(op: "read", dir: directory, name: item.name))
            guard result.ok else {
                notice = Notice(result.explanation("Couldn’t open this note."), .warning)
                return
            }
            guard let text = result.text, text.utf8.count <= Rules.textLimit, !text.utf8.contains(0),
                  let revision = result.revision, !revision.isEmpty else { throw SessionError.protocolError }
            clearDrafts()
            draftName = item.name
            draftText = text
            editRevision = revision
            dialog = .note
        }
    }

    func makeNoteCopy() {
        guard unlocked, !busy, dialog == .note, editRevision != nil else { return }
        editRevision = nil
        draftName = ""
        notice = nil
    }

    func saveDraft() {
        guard unlocked, !busy, let dialog, dialog == .note || dialog == .folder,
              Rules.name(draftName), !nameTaken else { return }
        let note = dialog == .note
        guard !note || (Rules.note(draftName) && draftText.utf8.count <= Rules.textLimit &&
                        !draftText.utf8.contains(0)) else { return }
        let op = note ? (editRevision == nil ? "write" : "save") : "mkdir"
        let request = Request(op: op, dir: directory, name: draftName, text: note ? draftText : nil,
                              revision: editRevision)
        perform(note ? "Saving note…" : "Creating folder…", savingDraft: true) { [self] child in
            let result = try await command(child, request)
            guard result.ok else {
                notice = Notice(result.explanation(note ? "Couldn’t save this note." : "Couldn’t create the folder."), .warning)
                return
            }
            dismissDialog()
            vaultSelection = []
            do {
                entries = try await list(child, at: directory)
                notice = Notice(note ? "Note saved and verified in the vault." : "Folder created.", .success)
            } catch is ListingFailure {
                notice = Notice("Saved, but the folder couldn’t be refreshed. Try Refresh.", .warning)
            }
        }
    }

    var typedFolder: String { customStarter.trimmingCharacters(in: .whitespacesAndNewlines) }
    var validStarters: Bool {
        typedFolder.isEmpty || (Rules.name(typedFolder) && !extraFolders.contains(typedFolder) &&
            !starterSelection.contains(typedFolder) && extraFolders.count < 12)
    }
    var chosenStarters: [String] {
        Rules.starterFolders.filter { starterSelection.contains($0) } + extraFolders +
            (typedFolder.isEmpty ? [] : [typedFolder])
    }

    func appendCustomFolder() {
        guard !typedFolder.isEmpty, validStarters else { return }
        if Rules.starterFolders.contains(typedFolder) { starterSelection.insert(typedFolder) }
        else { extraFolders.append(typedFolder) }
        customStarter = ""
    }

    private func createFolders(_ names: [String], in child: HelperSession, existing: [Entry]) async throws -> Notice {
        var added = 0
        var present = 0
        for name in names {
            if let entry = existing.first(where: { $0.name == name }) {
                if entry.folder { present += 1 }
                continue
            }
            if try await command(child, Request(op: "mkdir", dir: [], name: name)).ok { added += 1 }
        }
        let failed = names.count - added - present
        var message = added == 1 ? "1 folder added." : "\(added) folders added."
        if present > 0 { message += " \(present) already present." }
        if failed > 0 { message += " \(failed) could not be created." }
        if added > 0 { recordEvent("Added \(added) folders") }
        return Notice(message, failed == 0 ? .success : .warning)
    }

    func addStarters() {
        guard unlocked, dialog == .starters, validStarters, !chosenStarters.isEmpty else { return }
        let names = chosenStarters
        dismissDialog()
        perform("Adding folders…") { [self] child in
            let existing = try await list(child, at: [])
            let report = try await createFolders(names, in: child, existing: existing)
            do {
                entries = try await list(child, at: [])
                directory = []
                vaultSelection = []
                notice = report
            } catch is ListingFailure {
                notice = Notice("\(report.text) Refresh to see changes.", .warning)
            }
        }
    }

    func reviewSend() {
        guard canSend, let localFolder else { return }
        let files = selectedSources
        guard !files.isEmpty else { return }
        plan = TransferPlan(sending: files, from: localFolder, to: directory)
        dialog = .review
    }

    func confirmTransfer() {
        guard unlocked, dialog == .review, let plan, !plan.entries.isEmpty, plan.directory == directory else { return }
        dismissDialog()
        transfer(plan)
    }

    private func transfer(_ plan: TransferPlan, watchID: UUID? = nil) {
        let automatic = watchID != nil
        perform(automatic ? "Auto-protecting…" : "Preparing transfer…", background: automatic) { [self] child in
            var report = TransferReport(direction: plan.direction, total: plan.entries.count)
            progress = report
            let importing = plan.direction == .send
            let existing: Set<String>
            do {
                existing = importing ? Set(try await list(child, at: plan.directory).map(\.name)) : []
            } catch let failure as ListingFailure {
                if let watchID, protection?.id == watchID { stopProtection() }
                throw failure
            }
            var sent: [Entry] = []
            for entry in plan.entries {
                try active(child)
                if let watchID, protection?.id != watchID { break }
                report.attempted += 1
                let operation = automatic ? "Protecting" : (importing ? "Sending" : "Exporting")
                activity = "\(operation) \(report.attempted) of \(report.total)…"
                if automatic { protection?.handled.insert(entry.name) }
                guard importing ? Rules.name(entry.name) : Rules.existingName(entry.name),
                      !entry.folder, !existing.contains(entry.name) else { continue }
                let path: String
                do {
                    if importing {
                        guard let source = plan.sources[entry.name] else { continue }
                        path = try plan.folder.importPath(for: source, automatic: automatic)
                    } else {
                        path = try plan.folder.exportPath(for: entry)
                    }
                } catch {
                    // A new write or download marker during a batch needs a fresh quiet interval.
                    if automatic { protection?.handled.remove(entry.name) }
                    continue
                }
                let identity = plan.sources[entry.name].map { plan.folder.identity(for: $0) }
                let request = Request(op: importing ? "import" : "export", dir: plan.directory, name: entry.name,
                                      path: path, source: identity)
                let response = try await command(child, request)
                if response.ok {
                    report.copied += 1
                    if importing {
                        sent.append(entry)
                    } else if plan.folder.matchesExport(entry) {
                        report.verified += 1
                    }
                    progress = report
                } else if report.issue == nil {
                    report.issue = response.explanation("Check source and destination access.")
                }
            }
            if importing {
                if !automatic { localSelection = [] }
                activity = "Verifying copies…"
                do {
                    let listing = try await list(child, at: plan.directory)
                    if directory == plan.directory { entries = listing }
                    let stored = Set(listing)
                    for entry in sent {
                        guard let source = plan.sources[entry.name], stored.contains(entry),
                              (try? plan.folder.importPath(for: source, automatic: automatic)) != nil else { continue }
                        report.verified += 1
                        if let watchID, protection?.id == watchID {
                            protection?.copies[entry.name] = source
                        }
                    }
                } catch is ListingFailure {
                    if let watchID, protection?.id == watchID { stopProtection() }
                    notice = Notice("\(report.message()) Refresh to see changes.", .warning)
                    return
                }
            } else {
                vaultSelection = []
                if localFolder == plan.folder { refreshLocal() }
            }
            recordEvent("\(report.verified) of \(report.total) files verified on \(importing ? "import" : "export")")
            if let watchID {
                guard protection?.id == watchID else { return }
                protection?.skipped += report.total - report.verified
                if !report.complete {
                    notice = Notice("Auto-protect · " + report.message(), .warning)
                }
            } else {
                notice = Notice(report.message(), report.complete ? .success : .warning)
            }
        }
    }
}

extension Workspace {
    struct Protection {
        let id = UUID()
        let folder: SelectedFolder
        let destination: [String]
        var ready = false
        fileprivate var handled = Set<String>()
        fileprivate var copies: [String: SelectedFolder.LocalFile] = [:]
        fileprivate(set) var changed = Set<String>()
        var verified: Int { copies.count - changed.count }
        var skipped = 0
    }

    func startProtection() {
        guard unlocked, !busy, dialog == .protect, protection == nil, let folder = localFolder else { return }
        dismissDialog()
        notice = nil
        let watch = Protection(folder: folder, destination: directory)
        protection = watch
        watcher = Task { [weak self] in
            typealias Candidate = (file: SelectedFolder.LocalFile, since: TimeInterval)
            var pending: [String: Candidate] = [:]
            while !Task.isCancelled {
                let scan = Task.detached(priority: .utility) {
                    let result = try folder.scan(watching: true)
                    try folder.validate()
                    return result
                }
                let result = await withTaskCancellationHandler {
                    await scan.result
                } onCancel: { scan.cancel() }
                guard !Task.isCancelled, let self, self.unlocked, let current = self.protection,
                      current.id == watch.id else { return }
                guard case let .success((files, downloading)) = result else {
                    self.stopProtection()
                    if case .failure(SelectedFolder.Problem.tooManyItems) = result {
                        self.notice = Notice("Auto-protect stopped. Choose a folder with at most \(SelectedFolder.watchLimit) items.", .warning)
                    } else {
                        self.notice = Notice("Auto-protect stopped. Choose the source folder again and check access.", .warning)
                    }
                    return
                }
                self.tick()
                guard self.unlocked else { return }
                if self.localFolder == folder && !self.scanning && self.available && self.localFiles != files {
                    self.localFiles = files
                    self.localSelection.formIntersection(files.map(\.id))
                }
                if current.ready {
                    let remaining = 2_000 - current.handled.count
                    if remaining <= 0 && !self.busy {
                        self.stopProtection()
                        self.notice = Notice("Auto-protect reached its session limit. Review the copies before restarting.", .warning)
                        return
                    }
                    let now = ProcessInfo.processInfo.systemUptime
                    var next: [String: Candidate] = [:]
                    var batch: [SelectedFolder.LocalFile] = []
                    for file in files {
                        if let original = current.copies[file.id], original != file,
                           !current.changed.contains(file.id) {
                            self.protection?.changed.insert(file.id)
                        }
                        let lower = file.id.lowercased()
                        guard !current.handled.contains(file.id), file.entry.size > 0,
                              !downloading.contains(lower),
                              ![".tmp", ".crdownload", ".part", "~"].contains(where: { lower.hasSuffix($0) })
                        else { continue }
                        guard let candidate = pending[file.id], candidate.file == file else {
                            next[file.id] = (file, now)
                            continue
                        }
                        if self.available, batch.count < min(16, remaining), now - candidate.since >= 6 {
                            batch.append(file)
                        } else {
                            next[file.id] = candidate
                        }
                    }
                    pending = next
                    if !batch.isEmpty {
                        self.transfer(TransferPlan(sending: batch, from: folder, to: watch.destination),
                                      watchID: watch.id)
                    }
                } else {
                    self.protection?.handled = Set(files.map(\.id))
                    self.protection?.ready = true
                }
                do { try await Task.sleep(for: .seconds(2)) } catch { return }
            }
        }
    }

    func stopProtection() {
        watcher?.cancel()
        watcher = nil
        protection = nil
    }
}
