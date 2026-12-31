import Foundation

// Compile with the workspace model, vault library, finder and helper session,
// excluding the GUI entry point. Pass the absolute path of a freshly built helper.
@main
@MainActor
struct WorkspaceSmoke {
    private struct Failed: Error { let label: String }
    private static func check(_ ok: Bool, _ label: String) throws {
        if !ok { throw Failed(label: label) }
    }
    private static func until(_ label: String, _ ready: () -> Bool) async throws {
        let deadline = ProcessInfo.processInfo.systemUptime + 30
        while !ready() {
            try check(ProcessInfo.processInfo.systemUptime < deadline, label)
            try await Task.sleep(for: .milliseconds(15))
        }
    }

    static func main() async {
        do {
            try check(CommandLine.arguments.count == 2, "expected one helper executable")
            try await exercise(URL(fileURLWithPath: CommandLine.arguments[1]))
            print("PASS Swift vault sidebar, discovery, persistence, transfers, private notes, auto-protect, panic lock, cancellation, retry delay and idle lock")
        } catch {
            let category = String(describing: type(of: error)) + " code " + String((error as NSError).code)
            print("FAIL Swift workspace " + ((error as? Failed)?.label ?? category))
            exit(1)
        }
    }

    static func exercise(_ helper: URL) async throws {
        let password = " " + UUID().uuidString + " "
        try check(Rules.password(password, creating: true), "password with spaces")
        try check(!Rules.matches("e\u{301}", "é"), "bytewise confirmation")
        try check(!Rules.password(String(repeating: " ", count: 22), creating: true), "blank password")
        try check(!Rules.password(String(repeating: "a", count: 14), creating: true), "short password")
        try check(Rules.password(String(repeating: "e\u{301}", count: 8), creating: true), "scalar count")
        try check(Rules.password(String(repeating: "a", count: 255), creating: true), "maximum password")
        try check(!Rules.password(String(repeating: "é", count: 128), creating: false), "password byte limit")
        for invalid in ["\r", "\n", "\0"] {
            try check(!Rules.password(password + invalid, creating: false), "unsafe password")
        }
        for invalid in [".dot", "..", "a/b", "gocryptfs.conf", "key.PQKEY", "m.prokyon-key"] {
            try check(!Rules.name(invalid), "reserved names")
        }
        let long = String(repeating: "x", count: 200)
        let visible = Entry(name: long, folder: false, size: 1)
        let hidden = Entry(name: ".hidden", folder: false, size: 0)
        let listing = try Reply(ok: true, entries: [visible, hidden], error: nil).listing()
        try check(listing == [visible] && !Rules.name(long), "existing names")
        var limit = UnlockThrottle()
        limit.failed(at: 0)
        limit.failed(at: 3)
        try check(limit.remaining(at: 3) == 4 && limit.remaining(at: 7) == 0, "increasing delay")

        let manager = FileManager.default
        // Foundation may return /var even after resolving symlinks, while both
        // production readers require every path component to be a real directory.
        let temp = ProcessInfo.processInfo.environment["TMPDIR"] ?? manager.temporaryDirectory.path
        guard let resolved = realpath(temp, nil) else { throw Failed(label: "fixture root") }
        defer { free(resolved) }
        let root = URL(fileURLWithPath: String(cString: resolved), isDirectory: true)
            .appendingPathComponent(UUID().uuidString)
        try manager.createDirectory(at: root, withIntermediateDirectories: false, attributes: [.posixPermissions: 0o700])
        defer { try? manager.removeItem(at: root) }
        func directory(_ name: String) throws -> SelectedFolder {
            let url = root.appendingPathComponent(name, isDirectory: true)
            try manager.createDirectory(at: url, withIntermediateDirectories: false, attributes: [.posixPermissions: 0o700])
            return try SelectedFolder(url)
        }
        let parent = try directory("vault")
        let local = try directory("source")
        let destination = try directory("out")
        let payload = Data(repeating: 0x79, count: 512_789)
        let file = local.url.appendingPathComponent("abc.bin")
        try payload.write(to: file)
        try Data().write(to: local.url.appendingPathComponent("empty"))
        try Data().write(to: local.url.appendingPathComponent(".hidden"))
        try manager.createSymbolicLink(at: local.url.appendingPathComponent("link"), withDestinationURL: file)
        try manager.createSymbolicLink(at: destination.url.appendingPathComponent("empty"),
                                       withDestinationURL: destination.url.appendingPathComponent("missing"))
        let nested = local.url.appendingPathComponent("subfolder")
        try manager.createDirectory(at: nested, withIntermediateDirectories: false)

        let suite = "org.lotorsec.prokyon.smoke." + UUID().uuidString
        guard let defaults = UserDefaults(suiteName: suite) else { throw Failed(label: "isolated preferences") }
        defer { defaults.removePersistentDomain(forName: suite) }
        let model = Workspace(executable: helper, defaults: defaults)
        try check(model.vaults.isEmpty && model.selectedVault == nil, "clean vault list")
        func credentials(_ action: VaultAction, _ pass: String) {
            model.selected(parent, for: .vault(action))
            model.password = pass
            if action == .create {
                model.vaultLabel = "Personal"
                model.confirmation = pass
            }
            model.authenticate()
        }
        credentials(.create, password)
        try check(model.password.isEmpty && model.confirmation.isEmpty && model.dialog == nil, "submit clearing")
        try await until("creation exit") { model.phase == .locked }
        try check(model.notice?.tone == .success, "one-shot initialization")
        guard let saved = model.selectedVault else { throw Failed(label: "created vault selected immediately") }
        try check(model.vaults.count == 1 && saved.name == "Personal" && saved.path == parent.url.path,
                  "created vault visible by name and path")

        // Reproduce the only available hint from the first Mac release.
        let previousSuite = suite + ".previous"
        guard let previous = UserDefaults(suiteName: previousSuite) else { throw Failed(label: "migration defaults") }
        defer { previous.removePersistentDomain(forName: previousSuite) }
        previous.set(try parent.url.bookmarkData(), forKey: "NSOSPLastRootDirectory")
        let migrated = Workspace(executable: helper, defaults: previous)
        migrated.suggestPreviousLocation()
        try check(migrated.previousLocation?.path == parent.url.path && migrated.vaults.isEmpty &&
                  migrated.phase == .locked, "last folder suggested without auto-unlock or storage")
        migrated.openCandidate(parent.url)
        try check(migrated.dialog == .credentials, "last location opens password dialog")
        migrated.dismissDialog()

        let rejected = UUID().uuidString
        credentials(.unlock, rejected)
        try await until("rejected unlock") { model.phase == .locked }
        try check(model.retrySeconds > 0 && model.password.isEmpty, "failed unlock delay")
        try check(model.vaults.map(\.id) == [saved.id], "failed unlock preserves existing shortcut")
        credentials(.unlock, password)
        try check(model.phase == .locked && !model.canSubmit, "cooldown survives reopening")
        model.dismissDialog()
        try await until("cooldown expiry") { model.tick(); return model.retrySeconds == 0 }
        model.unlockSaved(saved)
        try check(!model.choosing && model.dialog == .credentials && model.action == .unlock &&
                  model.vaultFolder?.url.path == parent.url.path, "unlock from sidebar without a picker")
        model.password = password
        model.authenticate()
        try await until("unlock") { !model.busy }
        try check(model.unlocked && model.entries.isEmpty, "open and list")
        try check(model.vaults.map(\.id) == [saved.id], "unlock does not duplicate shortcut")
        model.compose(.starters)
        try check(model.starterSelection.isEmpty, "starter folders are opt-in")
        model.starterSelection = Set(Rules.starterFolders)
        model.addStarters()
        try await until("starter folders") { !model.busy }
        try check(Set(model.entries.map(\.name)) == Set(Rules.starterFolders), "starter names")
        model.navigate(to: ["Documents"])
        try await until("folder navigation") { !model.busy }
        model.compose(.folder)
        model.draftName = "旅行"
        model.saveDraft()
        try await until("mkdir") { !model.busy }
        model.navigate(to: ["Documents", "旅行"])
        try await until("nested navigation") { !model.busy }
        try check(model.directory == ["Documents", "旅行"], "nested directory")
        model.compose(.note)
        model.draftName = "note.md"
        let note = String(repeating: "🦉", count: Rules.textLimit / 4)
        model.draftText = note + "!"
        model.saveDraft()
        try check(model.dialog == .note, "oversized note")
        model.draftText = note
        model.saveDraft()
        try await until("maximum note") { !model.busy }
        try check(model.entries.first?.size == Int64(Rules.textLimit), "large pipe frame")
        model.selected(local, for: .local)
        try await until("local scan") { !model.scanning }
        try check(model.localFiles.map(\.id) == ["abc.bin", "empty"], "regular and visible files only")
        model.localSelection = Set(model.localFiles.map(\.id))
        model.reviewSend()
        try check(model.dialog == .review && model.entries.count == 1, "send review")
        model.confirmTransfer()
        try await until("send") { !model.busy }
        try check(model.notice?.tone == .success && model.entries.count == 3, "verified copies")
        try check(try Data(contentsOf: file) == payload, "retained original")
        model.vaultSelection = Set(model.entries.map(\.id))
        model.selected(destination, for: .export)
        try check(model.dialog == .review && !manager.fileExists(atPath: destination.url.appendingPathComponent("abc.bin").path),
                  "no export without confirmation")
        model.confirmTransfer()
        try await until("export") { !model.busy }
        try check(model.notice?.tone == .warning && model.notice?.text.contains("2 of 3") == true, "partial export")
        try check(try Data(contentsOf: destination.url.appendingPathComponent("abc.bin")) == payload, "binary contents")
        try check(try Data(contentsOf: destination.url.appendingPathComponent("note.md")) == Data(note.utf8), "note contents")
        try check(!manager.fileExists(atPath: destination.url.appendingPathComponent("missing").path), "symlink untouched")
        model.vaultSelection = ["note.md"]
        model.editNote()
        try await until("private read") { !model.busy }
        try check(model.dialog == .note && model.editRevision != nil && model.draftText == note, "read maximum note")
        model.draftText = "a\0b"
        model.saveDraft()
        try check(!model.busy && model.dialog == .note, "reject NUL edit")
        let revised = "# 東京\n\nEdited privately 🦉\n"
        model.draftText = revised
        let backing = parent.url.appendingPathComponent(".prokyon-vault")
        let contents = manager.enumerator(at: backing, includingPropertiesForKeys: [.fileSizeKey])
        guard let ciphertext = contents?.compactMap({ $0 as? URL }).first(where: {
            ((try? $0.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0) > Rules.textLimit
        }) else { throw Failed(label: "large note fixture") }
        try manager.setAttributes([.modificationDate: Date(timeIntervalSince1970: 100)], ofItemAtPath: ciphertext.path)
        model.saveDraft()
        try await until("stale edit") { !model.busy }
        try check(model.dialog == .note && model.draftText == revised && model.notice?.tone == .warning,
                  "failed save preserves editable draft")
        model.dismissDialog()
        model.editNote()
        try await until("re-read after conflict") { !model.busy }
        try check(model.draftText == note, "conflict keeps original")
        model.draftText = revised
        model.saveDraft()
        try await until("private save") { !model.busy }
        try check(model.dialog == nil && model.draftText.isEmpty && model.editRevision == nil &&
                  model.notice?.tone == .success, "verified edit clears draft")
        try check(try Data(contentsOf: destination.url.appendingPathComponent("note.md")) == Data(note.utf8),
                  "private save leaves previous export alone")
        model.vaultSelection = ["note.md"]
        model.editNote()
        try await until("private re-read") { !model.busy }
        try check(model.draftText == revised, "private edit round trip")
        model.makeNoteCopy()
        model.draftName = "copy.markdown"
        model.saveDraft()
        try await until("private save as new") { !model.busy }
        try check(model.entries.contains { $0.name == "copy.markdown" }, "save as new")
        try check(model.protection == nil, "auto-protect starts off")
        let inbox = try directory("watch")
        try Data("old".utf8).write(to: inbox.url.appendingPathComponent("existing.txt"))
        model.selected(inbox, for: .local)
        try await until("watch folder selected") { !model.scanning }
        model.showPanel(.protect)
        model.startProtection()
        try await until("watch ready") { model.protection?.ready == true }
        try Data("still excluded".utf8).write(to: inbox.url.appendingPathComponent("existing.txt"))
        let fresh = inbox.url.appendingPathComponent("fresh.txt")
        let placeholder = inbox.url.appendingPathComponent("placeholder.txt")
        let partial = inbox.url.appendingPathComponent("partial.txt")
        let chrome = inbox.url.appendingPathComponent("browser.txt")
        try Data().write(to: placeholder)
        for (target, suffix) in [(partial, "part"), (chrome, "crdownload")] {
            try Data("still downloading".utf8).write(to: target)
            try Data().write(to: target.appendingPathExtension(suffix))
        }
        let started = ProcessInfo.processInfo.systemUptime
        try payload.write(to: fresh)
        try Data("collision".utf8).write(to: inbox.url.appendingPathComponent("note.md"))
        try Data("secret".utf8).write(to: inbox.url.appendingPathComponent(".invisible"))
        try manager.createSymbolicLink(at: inbox.url.appendingPathComponent("linked.txt"), withDestinationURL: fresh)
        try manager.createDirectory(at: inbox.url.appendingPathComponent("ignored"), withIntermediateDirectories: false)
        try payload.write(to: inbox.url.appendingPathComponent("ignored/nested.txt"))
        let fixedDestination = model.directory
        model.navigate(to: [])
        try await until("fixed destination and collision") {
            !model.busy && model.protection?.verified == 1 && model.protection?.skipped == 1
        }
        try check(ProcessInfo.processInfo.systemUptime - started >= 6, "wait for quiet files")
        try check(model.directory.isEmpty && !model.entries.contains { $0.name == "fresh.txt" }, "navigation stays put")
        try check(try Data(contentsOf: fresh) == payload, "watched original retained")
        for index in fixedDestination.indices {
            model.navigate(to: Array(fixedDestination[...index]))
            try await until("return to watched destination") { !model.busy }
        }
        try check(Set(model.entries.map(\.id)) == ["abc.bin", "empty", "note.md", "copy.markdown", "fresh.txt"],
                  "baseline, unsafe sources, empty placeholders and partial downloads excluded")
        let finished = ProcessInfo.processInfo.systemUptime
        try payload.write(to: placeholder)
        try manager.removeItem(at: partial.appendingPathExtension("part"))
        try manager.removeItem(at: chrome.appendingPathExtension("crdownload"))
        try Data("edited later".utf8).write(to: fresh)
        try await until("later edits invalidate verification") {
            model.protection?.changed == ["fresh.txt"] && model.protection?.verified == 0
        }
        try await until("completed downloads and populated placeholder copied") {
            !model.busy && model.protection?.verified == 3
        }
        try check(ProcessInfo.processInfo.systemUptime - finished >= 6, "quiet interval after download finishes")
        try check(model.protection?.skipped == 1 && model.protection?.changed == ["fresh.txt"] &&
                  model.entries.contains { $0.name == "placeholder.txt" && $0.size == Int64(payload.count) } &&
                  model.entries.contains { $0.name == "partial.txt" } && model.entries.contains { $0.name == "browser.txt" },
                  "completed files copied exactly once")
        model.vaultSelection = ["fresh.txt"]
        model.editNote()
        try await until("read original automatic copy") { !model.busy }
        try check(Data(model.draftText.utf8) == payload, "later source edits never overwrite the vault copy")
        model.dismissDialog()
        model.vaultSelection = ["note.md"]
        model.editNote()
        try await until("reopen after name collision") { !model.busy }
        try check(model.draftText == revised, "auto-protect never overwrites")
        model.draftText = "unsaved private content"
        model.panicLock()
        try check(model.phase == .closing && model.draftText.isEmpty && model.editRevision == nil &&
                  model.dialog == nil && model.protection == nil && model.localFolder == nil, "immediate panic clear")
        try await until("panic lock") { model.phase == .locked }
        try Data().write(to: inbox.url.appendingPathComponent("after-lock.txt"))
        credentials(.unlock, password)
        try await until("reopen after panic") { !model.busy }
        try check(model.unlocked && model.protection == nil && model.localFiles.isEmpty, "no watcher on reopen")
        model.selected(inbox, for: .local)
        try await until("choose watch folder again") { !model.scanning }
        model.showPanel(.protect)
        model.startProtection()
        try await until("watch ready before idle") { model.protection?.ready == true }
        let originalFolder = root.appendingPathComponent("moved-inbox")
        try manager.moveItem(at: inbox.url, to: originalFolder)
        try manager.createDirectory(at: inbox.url, withIntermediateDirectories: false)
        try Data("replacement".utf8).write(to: inbox.url.appendingPathComponent("replacement.md"))
        try await until("watcher rejects replaced folder") { model.protection == nil }
        try check(model.notice?.tone == .warning, "watcher warns on identity change")
        model.selected(local, for: .local)
        try await until("reselect for idle") { !model.scanning }
        model.showPanel(.protect)
        model.startProtection()
        try await until("watching at idle") { model.protection?.ready == true }
        model.compose(.note)
        model.draftText = "discard this"
        let now = ProcessInfo.processInfo.systemUptime
        model.input(at: now)
        model.tick(at: now + 899)
        try check(model.unlocked, "early timeout")
        model.tick(at: now + 900)
        try check(model.phase == .closing && model.dialog == nil && model.draftText.isEmpty &&
                  model.entries.isEmpty && model.localFiles.isEmpty && model.vaultFolder == nil && model.protection == nil, "closing clears state")
        try await until("idle lock") { model.phase == .locked }
        credentials(.unlock, password)
        try await Task.sleep(for: .milliseconds(20))
        model.lock()
        try await until("cancel unlock") { model.phase == .locked }
        credentials(.unlock, password)
        try await until("fresh unlock") { !model.busy }
        try check(model.unlocked && Set(model.entries.map(\.name)) == Set(Rules.starterFolders), "reopen without stale callbacks")
        model.lock()
        try await until("final lock") { model.phase == .locked }
        try check(model.selectedVault?.id == saved.id && model.vaults.count == 1, "lock keeps selected vault")
        model.renameVault(saved, to: "Home archive")
        guard let renamed = model.selectedVault else { throw Failed(label: "selection after rename") }
        model.togglePin(renamed)

        let restored = Workspace(executable: helper, defaults: defaults)
        guard let archive = restored.selectedVault else { throw Failed(label: "selection after restart") }
        try check(restored.phase == .locked && restored.vaultFolder == nil && archive.id == saved.id &&
                  archive.pinned && archive.name == "Home archive" && archive.path == parent.url.path,
                  "saved name, pin and location restored without opening")

        let other = try directory("other")
        restored.selected(other, for: .vault(.create))
        restored.vaultLabel = "Session only"
        restored.rememberVault = false
        restored.openAfterCreation = true
        restored.starterSelection = ["Photos"]
        restored.customStarter = "Personal"
        restored.password = password
        restored.confirmation = password
        restored.authenticate()
        try await until("open after creation") { restored.unlocked && !restored.busy }
        try check(restored.vaultFolder?.url.path == other.url.path && restored.password.isEmpty &&
                  restored.confirmation.isEmpty, "opened new vault without saved password")
        try check(Set(restored.entries.map(\.name)) == ["Photos", "Personal"] &&
                  restored.entries.allSatisfy(\.folder), "only selected and custom folders created")
        restored.requestLibraryAction(.unlock(archive))
        try check(restored.unlocked && restored.dialog == .switchVault, "switch requires confirmation")
        restored.dismissDialog()
        try check(restored.unlocked && restored.vaultFolder?.url.path == other.url.path, "cancel preserves vault")
        restored.requestLibraryAction(.unlock(archive))
        restored.confirmSwitch()
        try await until("lock before switch") { restored.phase == .locked && restored.dialog == .credentials }
        try check(restored.vaultFolder?.url.path == parent.url.path && restored.entries.isEmpty &&
                  restored.password.isEmpty, "switch discards the previous listing and requires unlock")
        restored.dismissDialog()

        let alias = root.appendingPathComponent("shortcut", isDirectory: true)
        try manager.createSymbolicLink(at: alias, withDestinationURL: parent.url)
        let candidate = nested.appendingPathComponent(".prokyon-vault", isDirectory: true)
        try manager.createDirectory(at: candidate, withIntermediateDirectories: false)
        try manager.createSymbolicLink(at: candidate.appendingPathComponent("gocryptfs.conf"),
                                       withDestinationURL: parent.url.appendingPathComponent(".prokyon-vault/gocryptfs.conf"))
        try Data(repeating: 1, count: 16).write(to: candidate.appendingPathComponent("gocryptfs.diriv"))
        let found = try VaultFinder.find(under: root)
        try check(found.folders.count == 2 && Set(found.folders.map(\.path)) == [parent.url.path, other.url.path],
                  "find both vaults and ignore symlinked folders and metadata")
        let direct = try VaultFinder.find(under: parent.url)
        try check(!direct.incomplete && direct.folders.map(\.path) == [parent.url.path], "find chosen parent itself")

        let reopened = Workspace(executable: helper, defaults: defaults)
        try check(reopened.vaults.map(\.id) == [saved.id], "opt-out expires at relaunch")
        reopened.selected(other, for: .vault(.unlock))
        reopened.rememberVault = true
        reopened.password = rejected
        reopened.authenticate()
        try await until("unrecognized vault failed unlock") { reopened.phase == .locked }
        try check(reopened.retrySeconds > 0 && reopened.vaults.map(\.id) == [saved.id],
                  "failed unlock cannot add another vault")
        let domain = defaults.persistentDomain(forName: suite) ?? [:]
        let bytes = try PropertyListSerialization.data(fromPropertyList: domain, format: .binary, options: 0)
        for value in [password.trimmingCharacters(in: .whitespaces), rejected, other.url.path, "Session only",
                      "note.md", "discard this", "abc.bin", revised, "fresh.txt", inbox.url.path, "unsaved private content"] {
            try check(bytes.range(of: Data(value.utf8)) == nil, "preferences exclude credentials and private data")
        }

        let config = parent.url.appendingPathComponent(".prokyon-vault/gocryptfs.conf")
        let before = try Data(contentsOf: config)
        reopened.forgetVault(archive)
        let forgotten = Workspace(executable: helper, defaults: defaults)
        try check(forgotten.vaults.isEmpty && forgotten.selectedVault == nil, "forgotten shortcut stays removed")
        try check(try Data(contentsOf: config) == before, "forget preserves encrypted vault configuration")
        forgotten.selected(parent, for: .vault(.unlock))
        forgotten.password = password
        forgotten.authenticate()
        try await until("open forgotten vault") { !forgotten.busy }
        try check(forgotten.unlocked && Set(forgotten.entries.map(\.name)) == Set(Rules.starterFolders),
                  "files still accessible after forgetting")
        forgotten.lock()
        try await until("lock rediscovered vault") { forgotten.phase == .locked }

        let setup = try directory("setup")
        forgotten.selected(setup, for: .vault(.create))
        forgotten.password = password
        forgotten.confirmation = password
        forgotten.customStarter = "Work"
        forgotten.appendCustomFolder()
        forgotten.customStarter = "Work"
        try check(!forgotten.canSubmit, "reject repeated custom names")
        forgotten.customStarter = "Family"
        forgotten.authenticate()
        try await until("create custom folders and finish locked") { forgotten.phase == .locked }
        guard let latest = forgotten.selectedVault else { throw Failed(label: "missing created shortcut") }
        try check(latest.path == setup.url.path && forgotten.entries.isEmpty, "selected after setup")
        forgotten.unlockSaved(latest)
        forgotten.password = password
        forgotten.authenticate()
        try await until("unlock after setup") { !forgotten.busy }
        try check(forgotten.unlocked && Set(forgotten.entries.map(\.name)) == ["Work", "Family"],
                  "custom folders only")
        forgotten.idleMinutes = 1
        let recent = ProcessInfo.processInfo.systemUptime
        forgotten.input(at: recent)
        forgotten.tick(at: recent + 60)
        try await until("shorter lock interval") { forgotten.phase == .locked }
        let settings = Workspace(executable: helper, defaults: defaults)
        try check(settings.idleMinutes == 1 && settings.selectedVault?.id == latest.id, "remember settings")
    }
}
