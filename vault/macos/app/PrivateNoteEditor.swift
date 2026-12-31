import SwiftUI

// No document controller, file URL, undo history, system find pasteboard,
// selection services or outbound pasteboard writes. Plain text may be pasted in.
private final class NoteTextView: NSTextView {
    weak var workspace: Workspace?

    override var writablePasteboardTypes: [NSPasteboard.PasteboardType] { [] }
    override func writeSelection(to pboard: NSPasteboard, type: NSPasteboard.PasteboardType) -> Bool { false }
    override func writeSelection(to pboard: NSPasteboard, types: [NSPasteboard.PasteboardType]) -> Bool { false }
    override func validRequestor(forSendType sendType: NSPasteboard.PasteboardType?,
                                 returnType: NSPasteboard.PasteboardType?) -> Any? { nil }
    override func dragSelection(with event: NSEvent, offset: NSSize, slideBack: Bool) -> Bool { false }
    override func menu(for event: NSEvent) -> NSMenu? { nil }
    override func performFindPanelAction(_ sender: Any?) {}
    override func copy(_ sender: Any?) {}
    override func cut(_ sender: Any?) {}
    override func complete(_ sender: Any?) {}

    override func didChangeText() {
        super.didChangeText()
        guard let workspace, workspace.unlocked, workspace.dialog == .note,
              workspace.noteView === self, !workspace.busy else { return }
        workspace.draftText = string
    }
}

struct PrivateNoteEditor: NSViewRepresentable {
    @ObservedObject var model: Workspace

    func makeNSView(context: Context) -> NSScrollView {
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        let view = NoteTextView(frame: scroll.contentView.bounds)
        view.autoresizingMask = [.width]
        view.isVerticallyResizable = true
        view.isHorizontallyResizable = false
        view.maxSize = NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        view.textContainer?.containerSize = view.maxSize
        view.textContainer?.widthTracksTextView = true
        view.textContainerInset = NSSize(width: 6, height: 8)
        view.font = .monospacedSystemFont(ofSize: NSFont.systemFontSize, weight: .regular)
        view.isRichText = false
        view.importsGraphics = false
        view.allowsUndo = false
        view.usesFindPanel = false
        view.usesFindBar = false
        view.smartInsertDeleteEnabled = false
        view.isAutomaticTextCompletionEnabled = false
        view.isAutomaticSpellingCorrectionEnabled = false
        view.isContinuousSpellCheckingEnabled = false
        view.isGrammarCheckingEnabled = false
        view.isAutomaticLinkDetectionEnabled = false
        view.isAutomaticDataDetectionEnabled = false
        view.isAutomaticQuoteSubstitutionEnabled = false
        view.isAutomaticDashSubstitutionEnabled = false
        view.isAutomaticTextReplacementEnabled = false
        view.enabledTextCheckingTypes = 0
        view.inlinePredictionType = .no
        if #available(macOS 15, *) { view.writingToolsBehavior = .none }
        view.setAccessibilityLabel("Private note text")
        scroll.documentView = view
        if model.unlocked, model.dialog == .note {
            view.string = model.draftText
            view.workspace = model
            model.noteView = view
        }
        return scroll
    }

    func updateNSView(_ scroll: NSScrollView, context: Context) {
        guard let view = scroll.documentView as? NoteTextView else { return }
        view.isEditable = model.noteView === view && model.unlocked && model.dialog == .note && !model.busy
    }

    static func dismantleNSView(_ scroll: NSScrollView, coordinator: ()) {
        guard let view = scroll.documentView as? NoteTextView else { return }
        view.workspace = nil
        view.string = ""
    }
}
