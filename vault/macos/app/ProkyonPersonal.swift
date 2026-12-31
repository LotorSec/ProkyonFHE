import AppKit
import SwiftUI

@main
enum ProkyonPersonal {
    @MainActor static func main() {
        let app = NSApplication.shared
        let delegate = AppDelegate()
        app.delegate = delegate
        app.setActivationPolicy(.regular)
        withExtendedLifetime(delegate) { app.run() }
    }
}

@MainActor
private final class AppDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate, NSMenuItemValidation {
    private let workspace = Workspace()
    private var mainWindow: NSWindow!
    private var monitor: Any?
    private var timer: Timer?

    func applicationDidFinishLaunching(_ notification: Notification) {
        installMenu()
        workspace.suggestPreviousLocation()
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 1220, height: 732),
            styleMask: [.titled, .resizable, .closable, .miniaturizable],
            backing: .buffered, defer: false
        )
        mainWindow = window
        window.delegate = self
        window.title = "Prokyon"
        window.isReleasedWhenClosed = false
        window.isRestorable = false
        window.tabbingMode = .disallowed
        window.contentMinSize = NSSize(width: 1000, height: 560)
        window.contentView = NSHostingView(rootView: WorkspaceView(model: workspace))
        workspace.window = window
        if let visible = window.screen?.visibleFrame {
            window.setFrame(window.constrainFrameRect(window.frame.intersection(
                NSRect(origin: window.frame.origin, size: visible.size)), to: window.screen), display: false)
        }
        window.center()
        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)

        let notifications = NSWorkspace.shared.notificationCenter
        for name in [NSWorkspace.willSleepNotification, NSWorkspace.screensDidSleepNotification,
                     NSWorkspace.sessionDidResignActiveNotification] {
            notifications.addObserver(self, selector: #selector(screenLocked), name: name, object: nil)
        }
        DistributedNotificationCenter.default().addObserver(
            self, selector: #selector(screenLocked), name: Notification.Name("com.apple.screenIsLocked"),
            object: nil, suspensionBehavior: .deliverImmediately
        )
        monitor = NSEvent.addLocalMonitorForEvents(
            matching: [.keyDown, .leftMouseDown, .rightMouseDown, .otherMouseDown, .scrollWheel,
                       .mouseMoved, .leftMouseDragged, .rightMouseDragged, .otherMouseDragged, .gesture]
        ) { [weak self] event in
            guard let self else { return event }
            self.workspace.input()
            if event.type == .keyDown, event.charactersIgnoringModifiers?.lowercased() == "l" {
                let modifiers = event.modifierFlags.intersection([.command, .shift, .option, .control])
                if modifiers == [.command, .shift] {
                    self.panicLock()
                    return nil
                }
                if modifiers == .command && self.workspace.lockable {
                    self.lockVault()
                    return nil
                }
            }
            return event
        }
        let timer = Timer(timeInterval: 1, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.workspace.tick() }
        }
        RunLoop.main.add(timer, forMode: .common)
        RunLoop.main.add(timer, forMode: .modalPanel)
        self.timer = timer
    }

    @objc private func screenLocked(_ notification: Notification) {
        if workspace.lockable { workspace.lock(reason: Notice("Locked when the Mac locked or went to sleep.")) }
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        NSApp.terminate(nil)
        return false
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard workspace.phase != .locked else {
            if workspace.lockable { workspace.lock() }
            return .terminateNow
        }
        workspace.prepareToQuit { sender.reply(toApplicationShouldTerminate: true) }
        return .terminateLater
    }

    func applicationShouldSaveSecureApplicationState(_ app: NSApplication) -> Bool { false }
    func applicationShouldRestoreSecureApplicationState(_ app: NSApplication) -> Bool { false }

    private func installMenu() {
        let bar = NSMenu()
        func menu(_ title: String) -> NSMenu {
            let item = NSMenuItem()
            let submenu = NSMenu(title: title)
            item.submenu = submenu
            bar.addItem(item)
            return submenu
        }
        let app = menu("Prokyon")
        app.addItem(withTitle: "About Prokyon", action: #selector(NSApplication.orderFrontStandardAboutPanel(_:)), keyEquivalent: "")
        app.addItem(.separator())
        app.addItem(withTitle: "Settings…", action: #selector(settings), keyEquivalent: ",").target = self
        app.addItem(.separator())
        app.addItem(withTitle: "Hide Prokyon", action: #selector(NSApplication.hide(_:)), keyEquivalent: "h")
        app.addItem(withTitle: "Quit Prokyon", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        let file = menu("File")
        file.addItem(withTitle: "New Vault…", action: #selector(newVault), keyEquivalent: "n").target = self
        file.addItem(withTitle: "Open Existing Vault…", action: #selector(openVault), keyEquivalent: "o").target = self
        file.addItem(withTitle: "Find Vaults…", action: #selector(findVaults), keyEquivalent: "").target = self
        file.addItem(.separator())
        let newFolderItem = file.addItem(withTitle: "New Folder in Vault…", action: #selector(newFolder), keyEquivalent: "n")
        newFolderItem.keyEquivalentModifierMask = [.command, .shift]
        newFolderItem.target = self
        file.addItem(withTitle: "New Note in Vault…", action: #selector(newNote), keyEquivalent: "").target = self
        file.addItem(.separator())
        file.addItem(withTitle: "Lock Vault", action: #selector(lockVault), keyEquivalent: "l").target = self
        let panic = file.addItem(withTitle: "Panic Lock", action: #selector(panicLock), keyEquivalent: "l")
        panic.keyEquivalentModifierMask = [.command, .shift]
        panic.target = self
        file.addItem(withTitle: "Close", action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
        let edit = menu("Edit")
        edit.addItem(withTitle: "Cut", action: #selector(NSText.cut(_:)), keyEquivalent: "x")
        edit.addItem(withTitle: "Copy", action: #selector(NSText.copy(_:)), keyEquivalent: "c")
        edit.addItem(withTitle: "Paste", action: #selector(NSText.paste(_:)), keyEquivalent: "v")
        edit.addItem(withTitle: "Select All", action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")
        let view = menu("View")
        view.addItem(withTitle: "Toggle Sidebar", action: #selector(toggleSidebar), keyEquivalent: "b").target = self
        view.addItem(withTitle: "Activity", action: #selector(activity), keyEquivalent: "").target = self
        let window = menu("Window")
        window.addItem(withTitle: "Minimize", action: #selector(NSWindow.miniaturize(_:)), keyEquivalent: "m")
        window.addItem(withTitle: "Zoom", action: #selector(NSWindow.zoom(_:)), keyEquivalent: "")
        NSApp.windowsMenu = window
        menu("Help").addItem(withTitle: "Vault Help & Shortcuts", action: #selector(vaultHelp), keyEquivalent: "").target = self
        NSApp.mainMenu = bar
    }

    func validateMenuItem(_ menuItem: NSMenuItem) -> Bool {
        if menuItem.action == #selector(panicLock) { return true }
        if menuItem.action == #selector(lockVault) { return workspace.lockable }
        if menuItem.action == #selector(newFolder) || menuItem.action == #selector(newNote) {
            return workspace.unlocked && workspace.available
        }
        return workspace.available
    }

    @objc private func newVault() { workspace.requestLibraryAction(.create) }
    @objc private func openVault() { workspace.requestLibraryAction(.add) }
    @objc private func findVaults() { workspace.requestLibraryAction(.find) }
    @objc private func toggleSidebar() { workspace.sidebarHidden.toggle() }
    @objc private func newFolder() { workspace.compose(.folder) }
    @objc private func newNote() { workspace.compose(.note) }
    @objc private func settings() { workspace.showPanel(.settings) }
    @objc private func activity() { workspace.showPanel(.activity) }
    @objc private func vaultHelp() { workspace.showPanel(.help) }
    @objc private func panicLock() { workspace.panicLock() }
    @objc private func lockVault() { workspace.lock() }
}
