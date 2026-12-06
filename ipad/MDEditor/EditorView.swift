// EditorView.swift — the Markdown source editor (UITextView + C syntax highlighter).
import SwiftUI
import UIKit

struct EditorView: UIViewRepresentable {
    @Binding var text: String
    let sync: SyncController
    /// Reading mode: the editor stays alive but must not take the keyboard focus.
    let hidden: Bool
    /// An edge needs extra space when the floating controls overlap the editor.
    let controlEdge: HorizontalEdge?
    let controlClearance: CGFloat
    /// From AppSettings: the editor restyles when `revision` changes.
    let styles: EditorStyles
    let background: UIColor
    let revision: Int

    private var textInsets: UIEdgeInsets {
        UIEdgeInsets(top: 16, left: controlEdge == .leading ? controlClearance : 12,
                     bottom: 16, right: controlEdge == .trailing ? controlClearance : 12)
    }

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeUIView(context: Context) -> UITextView {
        // TextKit 1: scroll sync needs line rects from NSLayoutManager.
        let tv = MarkdownTextView(usingTextLayoutManager: false)
        tv.onTab = { [weak sync] indent in sync?.handleTab(indent: indent) }
        tv.onWillResize = { [weak sync] in sync?.editorWillResize() }
        tv.delegate = context.coordinator
        tv.backgroundColor = background
        tv.textContainerInset = textInsets
        tv.layoutManager.allowsNonContiguousLayout = true
        tv.alwaysBounceVertical = true
        tv.keyboardDismissMode = .interactive
        tv.autocapitalizationType = .none
        tv.autocorrectionType = .no
        tv.smartQuotesType = .no
        tv.smartDashesType = .no
        tv.smartInsertDeleteType = .no
        tv.spellCheckingType = .no
        tv.isFindInteractionEnabled = true // ⌘F
        context.coordinator.styles = styles
        context.coordinator.revision = revision
        tv.text = text
        context.coordinator.highlight(tv)
        sync.textView = tv
        tv.addGestureRecognizer(PaneTouchRecognizer { [weak sync] in sync?.paneTouched(.editor) })
        sync.editorDidChange = { [weak coordinator = context.coordinator, weak tv] in
            guard let coordinator, let tv else { return }
            coordinator.textViewDidChange(tv)
        }
        return tv
    }

    func updateUIView(_ tv: UITextView, context: Context) {
        let c = context.coordinator
        c.parent = self
        (tv as? MarkdownTextView)?.behindPreview = hidden
        tv.scrollsToTop = !hidden // only the shown panes answer a tap on the status bar
        if tv.textContainerInset != textInsets {
            sync.editorWillResize()
            tv.textContainerInset = textInsets
        }
        if c.revision != revision {
            c.revision = revision
            sync.keepingEditorPosition {
                c.styles = styles
                tv.backgroundColor = background
                c.highlight(tv)
            }
        }
        if tv.text != text {
            tv.text = text
            context.coordinator.highlight(tv)
            sync.textChanged()
        }
    }

    @MainActor
    final class Coordinator: NSObject, UITextViewDelegate {
        var parent: EditorView
        var styles = EditorStyles()
        var revision = -1

        init(_ parent: EditorView) { self.parent = parent }

        func textViewDidChange(_ tv: UITextView) {
            highlight(tv)
            parent.sync.textChanged()
            parent.text = tv.text
        }

        func textView(_ tv: UITextView, shouldChangeTextIn range: NSRange, replacementText text: String) -> Bool {
            switch text {
            case "\n": return !parent.sync.handleReturn()
            case "\t": // a Tab that reached the text view rather than MarkdownTextView's key command
                parent.sync.handleTab(indent: true)
                return false
            default: return true
            }
        }

        func textViewDidChangeSelection(_ tv: UITextView) {
            parent.sync.updateFormatState()
        }

        func scrollViewDidScroll(_ scrollView: UIScrollView) {
            parent.sync.editorScrolled()
        }

        func highlight(_ tv: UITextView) {
            if tv.markedTextRange != nil { return } // never restyle an IME composition
            let ts = tv.textStorage
            let spans = Markdown.highlightSpans(ts.string)
            let full = NSRange(location: 0, length: ts.length)
            ts.beginEditing()
            ts.setAttributes(styles.base, range: full)
            for s in spans where NSMaxRange(s.range) <= full.length {
                ts.addAttributes(styles.kinds[Int(s.kind.rawValue)], range: s.range)
            }
            ts.endEditing()
            tv.typingAttributes = styles.base
            parent.sync.setFormatSpans(Markdown.inlineSpans(spans), length: full.length)
        }
    }
}

/// Hardware-keyboard Tab / Shift-Tab indent lists instead of moving focus.
final class MarkdownTextView: UITextView {
    var onTab: ((Bool) -> Void)?
    /// Behind the preview in reading mode: never first responder there (a menu
    /// closing could hand the focus back to it and scroll it to the caret).
    var behindPreview = false {
        didSet { if behindPreview && isFirstResponder { resignFirstResponder() } }
    }

    override var canBecomeFirstResponder: Bool { !behindPreview && super.canBecomeFirstResponder }

    /// A new width re-wraps the text: called first, while the old layout is there.
    var onWillResize: (() -> Void)?

    override var frame: CGRect {
        willSet { if newValue.width != frame.width, frame.width > 0 { onWillResize?() } }
    }

    override var bounds: CGRect {
        willSet { if newValue.width != bounds.width, bounds.width > 0 { onWillResize?() } }
    }

    override var keyCommands: [UIKeyCommand]? {
        let tab = UIKeyCommand(input: "\t", modifierFlags: [], action: #selector(indentTab))
        let backTab = UIKeyCommand(input: "\t", modifierFlags: .shift, action: #selector(outdentTab))
        tab.wantsPriorityOverSystemBehavior = true
        backTab.wantsPriorityOverSystemBehavior = true
        return (super.keyCommands ?? []) + [tab, backTab]
    }

    override func canPerformAction(_ action: Selector, withSender sender: Any?) -> Bool {
        if action == #selector(indentTab) || action == #selector(outdentTab) {
            return markedTextRange == nil // Tab inside an IME composition belongs to the IME
        }
        return super.canPerformAction(action, withSender: sender)
    }

    @objc private func indentTab() { onTab?(true) }
    @objc private func outdentTab() { onTab?(false) }
}
