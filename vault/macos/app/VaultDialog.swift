import SwiftUI

struct VaultDialog: View {
    @ObservedObject var model: Workspace
    let kind: Dialog
    @FocusState private var focus: Field?
    @State private var reveal = false
    private enum Field { case name, password, confirmation }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            if model.dialog == kind {
                switch kind {
                case .credentials: credentials
                case .rename, .forget, .settings, .activity, .help, .switchVault, .results:
                    LibraryPanel(model: model, kind: kind)
                case .folder, .note: compose.disabled(model.busy)
                case .protect: protect
                case .starters: starters
                case .review:
                    if let plan = model.plan { review(plan) }
                }
            }
        }
        .padding(24)
        .frame(width: kind == .note ? 565 : 495)
        .onAppear {
            if kind == .credentials { focus = .password }
            if kind == .folder || (kind == .note && model.editRevision == nil) { focus = .name }
        }
    }

    private func heading(_ title: String, symbol: String, warning: Bool = false) -> some View {
        HStack(spacing: 11) {
            Image(systemName: symbol).font(.system(size: 19, weight: .medium))
                .foregroundStyle(warning ? Color.orange : .blue)
            Text(title).font(.title2.weight(.semibold))
        }
    }

    private func buttons(_ title: String, enabled: Bool, action: @escaping () -> Void) -> some View {
        HStack {
            Spacer()
            Button("Cancel") { model.dismissDialog() }.keyboardShortcut(.cancelAction)
            Button(title, action: action).buttonStyle(.borderedProminent)
                .keyboardShortcut(.defaultAction).disabled(!enabled)
        }
        .controlSize(.large)
    }

    private func pathLabel(_ path: String) -> some View {
        Label {
            Text(path).lineLimit(3).truncationMode(.middle).fixedSize(horizontal: false, vertical: true)
        } icon: { Image(systemName: "folder") }
        .foregroundStyle(.secondary)
    }

    private var credentials: some View {
        let creating = model.action == .create
        return Group {
            heading(creating ? "Create a vault" : "Unlock " + model.vaultLabel, symbol: creating ? "lock.badge.plus" : "lock.open")
            pathLabel(model.vaultFolder?.url.path ?? "")
            if creating {
                TextField("Vault name", text: $model.vaultLabel).controlSize(.large)
                    .accessibilityLabel("Vault name")
                Text("Only files you add to the vault are encrypted. Keep your password safe. There is no reset.")
                    .font(.callout).fixedSize(horizontal: false, vertical: true)
            }
            if SavedVault.label(model.vaultLabel) == nil {
                Text("Choose a name up to 60 characters.").foregroundStyle(.orange)
            }
            HStack {
                SecureField(creating ? "New password" : "Password", text: $model.password)
                    .focused($focus, equals: .password).controlSize(.large)
                    .onSubmit {
                        if creating { focus = .confirmation }
                        else { model.authenticate() }
                    }
                Button { reveal.toggle() } label: {
                    Image(systemName: reveal ? "eye.slash" : "eye").frame(width: 19)
                }
                .help(reveal ? "Hide password" : "Show password")
                .accessibilityLabel(reveal ? "Hide password" : "Show password")
            }
            .onReceive(NotificationCenter.default.publisher(for: NSApplication.didResignActiveNotification)) { _ in
                reveal = false
            }
            if reveal && !model.password.isEmpty {
                Text(verbatim: model.password)
                    .font(.system(.body, design: .monospaced)).textSelection(.disabled)
                    .privacySensitive().fixedSize(horizontal: false, vertical: true)
            }
            if creating {
                SecureField("Confirm password", text: $model.confirmation)
                    .focused($focus, equals: .confirmation).controlSize(.large)
                    .onSubmit { model.authenticate() }
            }
            VStack(alignment: .leading, spacing: 5) {
                Text((creating ? "At least 15 characters. " : "") + "Up to 255 UTF-8 bytes. No line breaks or NUL. Spaces are preserved.")
                    .fixedSize(horizontal: false, vertical: true)
                if !model.password.isEmpty && model.password.allSatisfy(\.isWhitespace) {
                    Text("Use at least one non-space character.").foregroundStyle(.orange)
                } else if model.password.utf8.count > 255 {
                    Text("The password is longer than 255 bytes.").foregroundStyle(.orange)
                } else if creating && !model.confirmation.isEmpty && !Rules.matches(model.password, model.confirmation) {
                    Text("The passwords don’t match.").foregroundStyle(.orange)
                } else if !creating && model.retrySeconds > 0 {
                    Text("Try unlocking again in \(model.retrySeconds)s.").foregroundStyle(.orange)
                }
            }
            .font(.callout).foregroundStyle(.secondary)
            if creating {
                Divider()
                folderChoices
                Toggle("Open after creation", isOn: $model.openAfterCreation)
            }
            Toggle("Remember name and location on this Mac", isOn: $model.rememberVault)
                .help("Keeps a shortcut after quitting. Your password is never saved.")
            Divider()
            buttons(creating ? (model.openAfterCreation ? "Create & open" : "Create vault") : "Unlock",
                    enabled: model.canSubmit, action: model.authenticate)
        }
    }

    private var compose: some View {
        let note = kind == .note
        let editing = model.editRevision != nil
        let valid = (note ? Rules.note(model.draftName) : Rules.name(model.draftName)) && !model.nameTaken
        let length = model.draftText.utf8.count
        return Group {
            heading(note ? (editing ? "Edit private note" : "New private note") : "New folder", symbol: note ? "square.and.pencil" : "folder.badge.plus")
            pathLabel((["Vault"] + model.directory).joined(separator: " / "))
            if editing {
                HStack {
                    Text(verbatim: model.draftName).lineLimit(1).truncationMode(.middle).fontWeight(.medium)
                    Spacer()
                    Button("Save as new…") { model.makeNoteCopy(); focus = .name }
                }
            } else {
                TextField(note ? "Name.txt or Name.md" : "Folder name", text: $model.draftName)
                    .focused($focus, equals: .name).controlSize(.large)
            }
            if model.nameTaken {
                Text("That name is already in use.").foregroundStyle(.orange)
            } else if !model.draftName.isEmpty && !valid {
                Text(note ? "Use a visible, non-reserved .txt, .md or .markdown name without slashes, up to 175 UTF-8 bytes." :
                        "Use a visible, non-reserved folder name without slashes, up to 175 UTF-8 bytes.").foregroundStyle(.orange)
            }
            if note {
                PrivateNoteEditor(model: model)
                    .privacySensitive().frame(height: 235)
                    .overlay(RoundedRectangle(cornerRadius: 4).stroke(Color(nsColor: .separatorColor)))
                Text("Kept in memory until saved. Copy and cut are off. Locking discards unsaved changes.")
                    .foregroundStyle(.secondary).font(.callout).fixedSize(horizontal: false, vertical: true)
                Text("\(length.formatted()) / 1,048,576 UTF-8 bytes")
                    .foregroundStyle(length > Rules.textLimit ? Color.orange : .secondary).font(.callout)
            }
            if let notice = model.notice, notice.tone == .warning { Text(notice.text).foregroundStyle(.orange) }
            if model.draftText.utf8.contains(0) { Text("Remove NUL characters before saving.").foregroundStyle(.orange) }
            if let activity = model.activity {
                ProgressView(activity).controlSize(.small)
            } else if note {
                HStack {
                    Spacer()
                    Button("Cancel") { model.dismissDialog() }.keyboardShortcut(.cancelAction)
                    Button(editing ? "Save changes" : "Save note") { model.saveDraft() }
                        .buttonStyle(.borderedProminent).keyboardShortcut("s", modifiers: .command)
                        .disabled(!valid || length > Rules.textLimit || model.draftText.utf8.contains(0))
                }.controlSize(.large)
            } else {
                buttons("Create folder", enabled: valid, action: model.saveDraft)
            }
        }
    }

    @ViewBuilder private var protect: some View {
        if let folder = model.localFolder {
            heading("Auto-protect new files?", symbol: "shield.lefthalf.filled")
            Text("Watch this folder").fontWeight(.medium)
            pathLabel(folder.url.path)
            Text("Copy and verify in").fontWeight(.medium)
            pathLabel(([model.currentName] + model.directory).joined(separator: " / "))
            Text("New files must be nonempty and unchanged for at least 6 seconds. A matching .part or .crdownload file pauses the wait. Existing files, subfolders, links and name conflicts are skipped.")
            Text("Later edits are flagged on this Mac and won’t replace the vault copy. Choose a folder with up to \(SelectedFolder.watchLimit) items.")
            Text("Originals stay readable on this Mac. This destination stays fixed while you browse. Auto-protect stops when you lock or switch vaults.")
                .foregroundStyle(.secondary)
            buttons("Turn on auto-protect", enabled: model.unlocked && model.protection == nil,
                    action: model.startProtection)
        }
    }

    private var folderChoices: some View {
        VStack(alignment: .leading, spacing: 9) {
            HStack {
                Text("Folders").font(.headline)
                Text(model.chosenStarters.isEmpty ? "Optional" : "\(model.chosenStarters.count) selected")
                    .font(.callout).foregroundStyle(.secondary)
                Spacer()
                Button("All") { model.starterSelection = Set(Rules.starterFolders) }
                    .buttonStyle(.link)
                Button("Clear") {
                    model.starterSelection = []
                    model.extraFolders = []
                    model.customStarter = ""
                }.buttonStyle(.link)
            }
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), alignment: .leading), count: 3), spacing: 9) {
                ForEach(Rules.starterFolders, id: \.self) { name in
                    Toggle(name, isOn: Binding(get: { model.starterSelection.contains(name) }, set: { on in
                        if on { model.starterSelection.insert(name) }
                        else { model.starterSelection.remove(name) }
                    })).toggleStyle(.checkbox)
                }
            }
            if !model.extraFolders.isEmpty {
                ScrollView(.horizontal, showsIndicators: true) {
                    HStack {
                        ForEach(model.extraFolders, id: \.self) { name in
                            Button { model.extraFolders.removeAll { $0 == name } } label: {
                                Label(name, systemImage: "xmark.circle.fill").lineLimit(1)
                            }.help("Remove \(name) from the selection")
                        }
                    }
                }.frame(height: 31)
            }
            HStack {
                TextField("Custom folder name", text: $model.customStarter)
                    .onSubmit { model.appendCustomFolder() }
                    .disabled(model.extraFolders.count >= 12)
                Button { model.appendCustomFolder() } label: { Image(systemName: "plus") }
                    .disabled(model.typedFolder.isEmpty || !model.validStarters)
                    .help("Keep this folder and add another")
            }
            if !model.validStarters {
                Text("Choose a different visible name without slashes, up to 175 UTF-8 bytes.")
                    .font(.callout).foregroundStyle(.orange)
            }
        }
    }

    private var starters: some View {
        Group {
            heading("Choose folders", symbol: "folder.badge.plus")
            Text("Add folders to the top of this vault. Existing items stay in place.")
            folderChoices
            Divider()
            buttons(model.chosenStarters.count == 1 ? "Add folder" : "Add folders",
                    enabled: model.validStarters && !model.chosenStarters.isEmpty, action: model.addStarters)
        }
    }

    private func review(_ plan: TransferPlan) -> some View {
        let sending = plan.direction == .send
        let vault = ([model.currentName] + plan.directory).joined(separator: " / ")
        return Group {
            heading(sending ? "Send & verify" : "Export readable copies?",
                    symbol: sending ? "arrow.right.circle" : "exclamationmark.triangle", warning: !sending)
            Text(sending
                 ? "Copies go into the vault. Originals stay on this Mac."
                 : "Exported files will be unencrypted. Anyone with access to the destination may read them. Originals stay in the vault.")
                .fixedSize(horizontal: false, vertical: true)
            VStack(alignment: .leading, spacing: 6) {
                Text("Destination").fontWeight(.medium)
                pathLabel(sending ? vault : plan.folder.url.path)
            }
            Text("\(plan.entries.count) \(plan.entries.count == 1 ? "file" : "files")").fontWeight(.medium)
            List(plan.entries) { entry in FileRow(entry: entry) }
                .frame(height: min(180, CGFloat(plan.entries.count * 38 + 12))).listStyle(.inset)
                .clipShape(RoundedRectangle(cornerRadius: 7))
            Text("The helper reads each copy back to check its contents before saving. Existing names are skipped.")
                .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            buttons(sending ? "Send & verify" : "Export readable copies", enabled: true, action: model.confirmTransfer)
        }
    }
}
