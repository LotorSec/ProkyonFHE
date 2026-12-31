import SwiftUI

struct VaultSidebar: View {
    @ObservedObject var model: Workspace

    var body: some View {
        VStack(spacing: 0) {
            HStack {
                Text("My vaults").font(.title3.weight(.semibold))
                Text("\(model.vaults.count)").font(.callout.monospacedDigit()).foregroundStyle(.secondary)
                Spacer()
                Button { model.requestLibraryAction(.create) } label: { Image(systemName: "plus") }
                    .help("New vault (⌘N)").accessibilityLabel("New vault")
            }.padding(.horizontal, 16).frame(height: 54)
            ScrollViewReader { proxy in
                ScrollView {
                    VStack(alignment: .leading, spacing: 3) {
                        ForEach(model.vaults) { item in
                            vaultRow(item).id(item.id)
                        }
                        if model.vaults.isEmpty {
                            if let url = model.previousLocation {
                                Button { model.openCandidate(url) } label: {
                                    Label {
                                        VStack(alignment: .leading, spacing: 3) {
                                            Text(url.lastPathComponent).lineLimit(1).truncationMode(.middle)
                                            Text("Found on this Mac").font(.caption).foregroundStyle(.secondary)
                                        }
                                    } icon: { Image(systemName: "lock.fill") }
                                }.buttonStyle(.plain).padding(10)
                            } else {
                                Text("Vaults you create or unlock appear here.")
                                    .foregroundStyle(.secondary).font(.callout)
                                    .fixedSize(horizontal: false, vertical: true).padding(.horizontal, 8).padding(.bottom, 6)
                            }
                        }
                        Divider().padding(.vertical, 7)
                        action("New vault…", "plus.square") { model.requestLibraryAction(.create) }
                        action("Open existing…", "folder.badge.plus") { model.requestLibraryAction(.add) }
                        action("Find vaults…", "magnifyingglass") { model.requestLibraryAction(.find) }
                        Text("This Mac").font(.callout.weight(.semibold)).foregroundStyle(.secondary)
                            .padding(.top, 18).padding(.horizontal, 9).padding(.bottom, 3)
                        action("Desktop", "desktopcomputer") { model.showPlace(.desktopDirectory) }
                        action("Documents", "doc.text") { model.showPlace(.documentDirectory) }
                        action("Downloads", "arrow.down.circle") { model.showPlace(.downloadsDirectory) }
                        action("Choose folder…", "folder") { model.choose(.local) }
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 8).padding(.bottom, 10)
                }
                .onChange(of: model.selectedVault?.id, initial: true) { _, id in
                    if let id { proxy.scrollTo(id, anchor: .top) }
                }
            }
            Divider()
            VStack(spacing: 2) {
                action("Activity", "clock.arrow.circlepath") { model.showPanel(.activity) }
                action("Settings", "gearshape") { model.showPanel(.settings) }
                action("Help & shortcuts", "questionmark.circle") { model.showPanel(.help) }
            }.padding(8)
        }
        .background(Color(nsColor: .controlBackgroundColor).opacity(0.38))
        .disabled(!model.available)
    }

    private func action(_ title: String, _ icon: String, perform: @escaping () -> Void) -> some View {
        Button(action: perform) {
            HStack(spacing: 10) {
                Image(systemName: icon).foregroundStyle(.secondary).frame(width: 18)
                Text(title)
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 9).frame(height: 29).contentShape(Rectangle())
        }.buttonStyle(SidebarButton())
    }

    private func vaultRow(_ item: SavedVault) -> some View {
        let selected = item.id == model.selectedVault?.id
        let open = selected && model.unlocked
        let missing = model.unavailable.contains(item.id)
        let status = missing ? "Unavailable" : (open ? "Unlocked" : "Locked")
        return HStack(spacing: 2) {
            Button { model.requestLibraryAction(.unlock(item)) } label: {
                HStack(spacing: 9) {
                    Image(systemName: missing ? "externaldrive.badge.exclamationmark" : (open ? "lock.open.fill" : "lock.fill"))
                        .frame(width: 19)
                        .foregroundStyle(missing ? Color.secondary : (open ? Color.orange : Color.green))
                    VStack(alignment: .leading, spacing: 3) {
                        HStack(spacing: 4) {
                            Text(item.name).fontWeight(.medium).lineLimit(1).truncationMode(.middle)
                            if item.pinned { Image(systemName: "pin.fill").font(.caption2) }
                        }
                        Text(status + (item.remembered ? "" : " · Session only"))
                            .font(.caption).lineLimit(1).foregroundStyle(.secondary)
                    }
                    Spacer(minLength: 0)
                }.padding(.leading, 8).frame(height: 47).contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .help((open ? "Vault root" : "Unlock") + "\n" + item.path)
            Menu { vaultOptions(item, open: open) } label: {
                Image(systemName: "ellipsis").frame(width: 22, height: 26)
            }
            .menuStyle(.borderlessButton).menuIndicator(.hidden).fixedSize().padding(.trailing, 5)
            .accessibilityLabel("Options for " + item.name)
        }
        .background(selected ? Color.accentColor.opacity(0.14) : Color.clear, in: RoundedRectangle(cornerRadius: 8))
        .contextMenu { vaultOptions(item, open: open) }
    }

    @ViewBuilder private func vaultOptions(_ item: SavedVault, open: Bool) -> some View {
        if open {
            Button("Lock vault") { model.lock() }
        } else {
            Button("Unlock…") { model.requestLibraryAction(.unlock(item)) }
        }
        Divider()
        Button(item.pinned ? "Unpin" : "Pin to top") { model.togglePin(item) }
        Button("Rename shortcut…") { model.showPanel(.rename, item: item) }
        Button("Remove from sidebar…") { model.showPanel(.forget, item: item) }.disabled(open)
    }
}

private struct SidebarButton: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        Row(configuration: configuration)
    }
    private struct Row: View {
        let configuration: ButtonStyleConfiguration
        @State private var hovering = false
        var body: some View {
            configuration.label
                .background(Color.primary.opacity(configuration.isPressed ? 0.12 : (hovering ? 0.06 : 0)),
                            in: RoundedRectangle(cornerRadius: 6))
                .onHover { hovering = $0 }
        }
    }
}
