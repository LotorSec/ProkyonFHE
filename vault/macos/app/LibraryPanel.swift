import SwiftUI

struct LibraryPanel: View {
    @ObservedObject var model: Workspace
    let kind: Dialog

    var body: some View {
        VStack(alignment: .leading, spacing: 15) {
            switch kind {
            case .settings: settings
            case .help: help
            case .activity: activity
            case .results: results
            case .rename, .forget: shortcutEditor
            case .switchVault:
                heading("Lock and switch vaults?", "lock.rotation")
                Text("This closes \(model.currentName) and clears your file selections before continuing.")
                actions("Lock & continue") { model.confirmSwitch() }
            default: EmptyView()
            }
        }.frame(maxWidth: .infinity, alignment: .leading)
    }

    private func heading(_ title: String, _ icon: String) -> some View {
        Label(title, systemImage: icon).font(.title2.weight(.semibold))
    }

    private func actions(_ title: String, enabled: Bool = true, perform: @escaping () -> Void) -> some View {
        HStack {
            Spacer()
            Button("Cancel") { model.dismissDialog() }.keyboardShortcut(.cancelAction)
            Button(title, action: perform).buttonStyle(.borderedProminent)
                .keyboardShortcut(.defaultAction).disabled(!enabled)
        }
    }

    private var done: some View {
        HStack {
            Spacer()
            Button("Done") { model.dismissDialog() }.keyboardShortcut(.cancelAction)
        }
    }

    private var settings: some View {
        Group {
            heading("Settings", "gearshape")
            Picker("Lock after inactivity", selection: $model.idleMinutes) {
                ForEach([1, 5, 10, 15], id: \.self) { minutes in
                    Text(minutes == 1 ? "1 minute" : "\(minutes) minutes").tag(minutes)
                }
            }
            Text("Locking discards unsaved notes. The vault also locks when your Mac sleeps or its screen locks.")
                .font(.callout).foregroundStyle(.secondary)
            Divider()
            Toggle("Remember vaults by default", isOn: $model.rememberByDefault)
            Text("Saves names and folder paths in this account’s preferences. Saved names stay visible while locked. You can choose separately for each vault. Remove existing shortcuts using their ••• menu.")
                .font(.callout).foregroundStyle(.secondary)
            Toggle("Show sidebar", isOn: Binding(get: { !model.sidebarHidden }, set: { model.sidebarHidden = !$0 }))
            done
        }.fixedSize(horizontal: false, vertical: true)
    }

    private var help: some View {
        Group {
            heading("Vault help", "questionmark.circle")
            Text("Choose New vault to set a name, location and password. Folders are optional. For an earlier vault, use Find vaults or choose the folder containing .prokyon-vault.")
            Text("Send & verify copies files into the vault and keeps the originals. Export creates readable copies outside the vault. Those copies remain readable after locking.")
            Text("Select a UTF-8 text or Markdown file up to 1 MiB and choose Edit. Locking discards drafts and stops auto-protect. Panic lock works while Prokyon is active.")
            Text("The Mac preview supports vault storage. Separate file locks, snapshots, recovery sets and private compute remain Linux features. Keep a separate backup and your password.")
                .font(.callout).foregroundStyle(.secondary)
            Divider()
            Grid(alignment: .leading, horizontalSpacing: 14, verticalSpacing: 6) {
                GridRow { Text("⌘N"); Text("New vault"); Text("⌘O"); Text("Open existing") }
                GridRow { Text("⌘L"); Text("Lock"); Text("⌘B"); Text("Toggle sidebar") }
                GridRow { Text("⇧⌘L"); Text("Panic lock"); Text("⌘S"); Text("Save note") }
                GridRow { Text("⇧⌘N"); Text("New folder"); Text("⌘,"); Text("Settings") }
            }
            done
        }.fixedSize(horizontal: false, vertical: true)
    }

    private var activity: some View {
        Group {
            heading("Activity", "clock.arrow.circlepath")
            Text("This session only. File names and locations are excluded.").foregroundStyle(.secondary)
            if model.events.isEmpty {
                Text("No vault activity yet.").padding(.vertical, 24)
            } else {
                List(model.events) { event in
                    HStack {
                        Text(event.time, style: .time).foregroundStyle(.secondary).monospacedDigit()
                        Text(event.summary)
                    }
                }.frame(height: 240)
            }
            HStack {
                Button("Clear activity") { model.events.removeAll() }.disabled(model.events.isEmpty)
                done
            }
        }
    }

    @ViewBuilder private var shortcutEditor: some View {
        if let item = model.editingVault {
            let renaming = kind == .rename
            heading(renaming ? "Rename shortcut" : "Remove from sidebar?", renaming ? "pencil" : "sidebar.left")
            Text(item.path).lineLimit(2).truncationMode(.middle).foregroundStyle(.secondary)
            if renaming {
                TextField("Vault name", text: $model.vaultLabel)
                Text("Only the shortcut changes. Use up to 60 characters.").font(.callout)
                actions("Save", enabled: SavedVault.label(model.vaultLabel) != nil) {
                    model.renameVault(item, to: model.vaultLabel)
                    model.dismissDialog()
                }
            } else {
                Text("The vault and all its encrypted files will stay on disk. Use Open existing to add it again.")
                actions("Remove shortcut") {
                    model.forgetVault(item)
                    model.dismissDialog()
                }
            }
        }
    }

    private var results: some View {
        Group {
            heading("Find vaults", "magnifyingglass")
            if let found = model.found {
                Text(found.folders.isEmpty ? "No vaults found here." : "Choose a folder and unlock it to add a shortcut.")
                if !found.folders.isEmpty {
                    List(found.folders, id: \.self) { url in
                        Button { model.openCandidate(url) } label: {
                            HStack {
                                Image(systemName: "lock.fill").foregroundStyle(.secondary)
                                VStack(alignment: .leading, spacing: 3) {
                                    Text(url.lastPathComponent).fontWeight(.medium)
                                    Text(url.path).font(.callout).foregroundStyle(.secondary)
                                }.lineLimit(1).truncationMode(.middle)
                                Spacer()
                                Image(systemName: "chevron.right")
                            }.padding(.vertical, 4).contentShape(Rectangle())
                        }.buttonStyle(.plain)
                    }.frame(height: min(260, CGFloat(found.folders.count * 55 + 16)))
                }
                if found.incomplete {
                    Text("Some folders couldn’t be checked. Try a smaller folder on a local drive.")
                        .font(.callout).foregroundStyle(.orange)
                }
                done
            } else {
                HStack {
                    ProgressView().controlSize(.small)
                    Text("Looking for vault folders…")
                    Spacer()
                    Button("Stop") { model.dismissDialog() }.keyboardShortcut(.cancelAction)
                }
            }
        }
    }
}
