// SyncController.swift — links the editor, the preview and the outline of one
// window: two-way scroll sync in split view, the current-section highlight,
// jumping to a heading, and task checkboxes clicked in the preview.
import Observation
import UIKit
import WebKit

enum ViewMode: Int, CaseIterable {
    case editor = 1, split, preview
}

@MainActor
@Observable
final class SyncController {
    /// The document's headings (from the last render) and the one whose
    /// section is at the top of the visible pane, or -1.
    private(set) var headings: [Markdown.Heading] = []
    private(set) var activeHeading = -1
    /// Bold / italic / strikethrough / code at the selection (menu checkmarks).
    private(set) var activeFormats: Set<InlineKind> = []
    /// The insert-table dialog is open.
    var tableRequest = false
    @ObservationIgnored var tableReturnsFocus = false

    @ObservationIgnored weak var textView: UITextView?
    @ObservationIgnored weak var webView: WKWebView?
    @ObservationIgnored var mode: ViewMode = .split
    /// Re-runs the editor's change handling after an edit made from here.
    @ObservationIgnored var editorDidChange: (() -> Void)?

    @ObservationIgnored private var lines: LineIndex?
    @ObservationIgnored private var fromPreview = false
    /// The source line at the top of the visible pane. The hidden pane is not
    /// kept in step, so a view-mode change brings the new panes here, and so
    /// does any resize (window, rotation, sidebar), which re-wraps the text.
    @ObservationIgnored private var anchor: (line: Double, bottom: Bool) = (0, false) {
        didSet { if anchor.line != oldValue.line { topLineChanged?() } }
    }
    /// The source line at the top of the visible pane (0-based, fractional).
    var topLine: Double { anchor.line }
    /// The line at the top changed (scrolling, a jump, a resize): Handoff to the Mac.
    @ObservationIgnored var topLineChanged: (() -> Void)?
    /// From a view-mode change or pane resize until the panes are back on the
    /// anchor: scrolls caused by the resize are not the user's.
    @ObservationIgnored private var switching = false
    @ObservationIgnored private var restoreQueued = false
    /// A jump the preview may have missed because its page was still loading.
    @ObservationIgnored private var previewJump = false
    @ObservationIgnored private var formatSpans: (length: Int, spans: [InlineKind: [NSRange]])?

    func textChanged() { lines = nil }

    var lineIndex: LineIndex {
        if let lines { return lines }
        let l = LineIndex((textView?.text ?? "") as NSString)
        lines = l
        return l
    }

    func setHeadings(_ h: [Markdown.Heading]) {
        guard h != headings else { return }
        headings = h
        followEditor()
    }

    // MARK: outline

    private func setActive(_ idx: Int) {
        let i = min(idx, headings.count - 1)
        if i != activeHeading { activeHeading = i }
    }

    private func heading(forLine line: Int, bottom: Bool) -> Int {
        if bottom && !headings.isEmpty { return headings.count - 1 }
        var idx = -1
        for (i, h) in headings.enumerated() where h.line <= line { idx = i }
        return idx
    }

    /// Highlight the section at the top of the editor (a little below the edge,
    /// so a heading scrolled exactly to the top counts as current).
    func followEditor() {
        guard mode != .preview, let tv = textView else { return }
        let top = editorTop(tv, offset: 24)
        setActive(heading(forLine: Int(top.line), bottom: top.bottom))
    }

    /// Outline click: put the heading at the top of the editor and the preview.
    func goTo(heading i: Int) {
        guard headings.indices.contains(i) else { return }
        let line = headings[i].line
        if mode != .preview, let tv = textView {
            tv.selectedRange = NSRange(location: min(lineIndex.start(of: line), tv.textStorage.length), length: 0)
            let inset = tv.adjustedContentInset
            let maxOffset = max(-inset.top, tv.contentSize.height + inset.bottom - tv.bounds.height)
            let y = lineRect(tv, line).minY + tv.textContainerInset.top - inset.top - 8
            tv.setContentOffset(CGPoint(x: tv.contentOffset.x, y: min(max(y, -inset.top), maxOffset)), animated: false)
        }
        webView?.evaluateJavaScript("mdScrollToLine(\(line),\(lineIndex.count))")
        anchor = (Double(line), false)
        setActive(i)
    }

    // MARK: view modes

    /// Called before the mode changes, while the panes still have their old sizes.
    func modeWillChange() { switching = true }

    /// The panes have been resized for `new` (on the next turn of the run loop):
    /// put the shown ones on the line the old view was showing.
    func modeChanged(to new: ViewMode) {
        mode = new
        switching = true
        if new == .preview { textView?.resignFirstResponder() }
        restoreAfterLayout()
    }

    /// The editor is about to change width (it still has its old layout).
    func editorWillResize() {
        if !switching, mode != .preview, let tv = textView, tv.window != nil {
            anchor = editorTop(tv, offset: 0) // the line it shows now, even if typing moved it
        }
        switching = true
        restoreAfterLayout()
    }

    /// The preview has changed width; WebKit has not laid it out again yet.
    func previewDidResize() {
        switching = true
        restoreAfterLayout()
    }

    /// Once the panes have their new sizes (the next turn of the run loop),
    /// puts the shown ones back on the anchor. The preview's scroll is pinned
    /// and re-applied when WebKit gets round to the new width.
    private func restoreAfterLayout() {
        guard !restoreQueued else { return }
        restoreQueued = true
        DispatchQueue.main.async { [self] in
            restoreQueued = false
            let a = anchor
            if mode != .preview, let tv = textView {
                tv.layoutIfNeeded()
                scrollEditor(tv, toLine: a.line, bottom: a.bottom)
            }
            if mode != .editor { scrollPreview(to: a) }
            switching = false
            if mode == .preview {
                webView?.evaluateJavaScript("mdReportScroll()") // outline follows the preview now
            } else {
                followEditor()
            }
        }
    }

    // MARK: editor → preview

    func editorScrolled() {
        // not when following the preview, nor the hidden editor in reading mode
        guard !fromPreview, !switching, mode != .preview, let tv = textView else { return }
        // the preview is under a finger: it leads, the editor only follows
        if mode == .split, webView?.scrollView.isTracking == true { return }
        anchor = editorTop(tv, offset: 0)
        if mode == .split { scrollPreview(to: anchor) }
        followEditor()
    }

    /// The preview just received new HTML: keep it on the editor's position.
    func previewUpdated() {
        if previewJump {
            // the page has its content now: show the line jumped to before it loaded
            previewJump = false
            if mode != .editor { scrollPreview(to: anchor) }
            return
        }
        if mode == .split { previewFollowEditor() }
    }

    /// Handoff: show source line `line` (0-based, fractional) at the top of both panes.
    func jump(toLine line: Double) {
        anchor = (max(0, line), false)
        previewJump = true
        switching = true
        restoreAfterLayout()
    }

    func previewFollowEditor() {
        guard let tv = textView, !switching else { return }
        scrollPreview(to: editorTop(tv, offset: 0))
    }

    private func scrollPreview(to top: (line: Double, bottom: Bool)) {
        guard let web = webView else { return }
        if top.bottom {
            web.evaluateJavaScript("mdScrollToBottom()")
            return
        }
        web.evaluateJavaScript(String(format: "mdScrollToLine(%.3f,%ld)", top.line, lineIndex.count))
    }

    /// The fractional source line `offset` points below the top of the editor,
    /// and whether the editor is scrolled to the very end.
    private func editorTop(_ tv: UITextView, offset: CGFloat) -> (line: Double, bottom: Bool) {
        let inset = tv.adjustedContentInset
        let maxOffset = tv.contentSize.height + inset.bottom - tv.bounds.height
        let bottom = tv.contentOffset.y > -inset.top + 1 && tv.contentOffset.y >= maxOffset - 2
        let y = tv.contentOffset.y + inset.top - tv.textContainerInset.top + offset
        if y <= 0 || tv.textStorage.length == 0 { return (0, bottom) }
        let lm = tv.layoutManager
        let glyph = lm.glyphIndex(for: CGPoint(x: 0, y: y), in: tv.textContainer)
        let line = lineIndex.line(at: lm.characterIndexForGlyph(at: glyph))
        let r = lineRect(tv, line)
        let frac = r.height > 0 ? min(1, max(0, (y - r.minY) / r.height)) : 0
        return (Double(line) + frac, bottom)
    }

    /// The vertical extent of a source line (all its wrapped fragments), in
    /// text-container coordinates.
    private func lineRect(_ tv: UITextView, _ line: Int) -> CGRect {
        let lm = tv.layoutManager, idx = lineIndex, n = tv.textStorage.length
        let start = idx.start(of: line)
        let end = line + 1 < idx.count ? idx.start(of: line + 1) : n
        if start >= n { return lm.extraLineFragmentRect }
        let glyphs = lm.glyphRange(forCharacterRange: NSRange(location: start, length: max(1, end - start)),
                                   actualCharacterRange: nil)
        let first = lm.lineFragmentRect(forGlyphAt: glyphs.location, effectiveRange: nil)
        let last = lm.lineFragmentRect(forGlyphAt: max(glyphs.location, NSMaxRange(glyphs) - 1), effectiveRange: nil)
        return first.union(last)
    }

    // MARK: preview → editor

    /// `headingLine` is the source line of the heading at the top of the
    /// preview, or -1 above the first one.
    func previewScrolled(headingLine: Int, top: Double, bottom: Bool) {
        guard mode != .editor, !switching else { return }
        // the editor is under a finger or coasting from one: a report still on
        // its way from the preview must not pull it back
        if mode == .split, let tv = textView, tv.isTracking || tv.isDecelerating { return }
        anchor = (top, bottom)
        setActive(headingLine < 0 && !bottom ? -1 : heading(forLine: headingLine, bottom: bottom))
        guard mode == .split, let tv = textView else { return }
        scrollEditor(tv, toLine: top, bottom: bottom)
    }

    enum Pane { case editor, preview }

    /// A finger or the pencil came down on one pane in split view: the other
    /// stops coasting at once, rather than the two pushing each other.
    func paneTouched(_ pane: Pane) {
        guard mode == .split, let other = pane == .editor ? webView?.scrollView : textView,
              other.isDecelerating else { return }
        other.setContentOffset(other.contentOffset, animated: false)
    }

    /// Scroll the editor so fractional source line `top` is at its top.
    private func scrollEditor(_ tv: UITextView, toLine top: Double, bottom: Bool) {
        let inset = tv.adjustedContentInset
        let maxOffset = max(-inset.top, tv.contentSize.height + inset.bottom - tv.bounds.height)
        var y: CGFloat
        if bottom {
            y = maxOffset
        } else {
            let line = max(0, min(Int(top), lineIndex.count - 1))
            let frac = CGFloat(max(0, top - Double(line)))
            let r = lineRect(tv, line)
            y = r.minY + frac * r.height + tv.textContainerInset.top - inset.top
            y = min(max(y, -inset.top), maxOffset)
        }
        if abs(y - tv.contentOffset.y) < 0.5 { return }
        fromPreview = true
        tv.setContentOffset(CGPoint(x: tv.contentOffset.x, y: y), animated: false)
        fromPreview = false
    }

    /// Pencil roll: scrolls the pane under `point` (window coordinates) by `dy`,
    /// and returns how far it actually moved (less at either end).
    /// The panes then sync each other as for any scroll.
    @discardableResult
    func rollScroll(by dy: CGFloat, at point: CGPoint) -> CGFloat {
        let pane: UIScrollView?
        switch mode {
        case .editor: pane = textView
        case .preview: pane = webView?.scrollView
        case .split:
            if let web = webView, web.bounds.contains(web.convert(point, from: nil)) {
                pane = web.scrollView
            } else {
                pane = textView
            }
        }
        guard let sv = pane else { return 0 }
        paneTouched(sv === textView ? .editor : .preview)
        let inset = sv.adjustedContentInset
        let maxY = max(-inset.top, sv.contentSize.height + inset.bottom - sv.bounds.height)
        let from = sv.contentOffset.y
        let y = min(max(from + dy, -inset.top), maxY)
        sv.setContentOffset(CGPoint(x: sv.contentOffset.x, y: y), animated: false)
        return y - from
    }

    /// Restyling the editor (fonts, sizes) re-wraps it: keep the same line at the top.
    func keepingEditorPosition(_ restyle: () -> Void) {
        guard let tv = textView, mode != .preview, tv.window != nil else {
            restyle()
            return
        }
        let top = editorTop(tv, offset: 0)
        restyle()
        tv.layoutIfNeeded()
        scrollEditor(tv, toLine: top.line, bottom: top.bottom)
    }

    // MARK: format state

    func setFormatSpans(_ spans: [InlineKind: [NSRange]], length: Int) {
        formatSpans = (length, spans)
        updateFormatState()
    }

    /// The formats around the selection, from the last highlight (skipped while
    /// it is out of date, e.g. during an IME composition).
    func updateFormatState() {
        guard let tv = textView, let f = formatSpans, f.length == tv.textStorage.length else { return }
        let s = tv.textStorage.string as NSString, r = tv.selectedRange
        let now = Set(InlineKind.allCases.filter { MarkdownEdits.formatSpan(s, r, $0, spans: f.spans[$0] ?? []) != nil })
        if now != activeFormats { activeFormats = now }
    }

    // MARK: task checkboxes

    private static let taskPattern = try! NSRegularExpression(pattern: #"^[ >]*(?:[-*+]|\d{1,9}[.)])[ \t]+\[([ xX])\]"#)

    /// Flips `[ ]` ↔ `[x]` on a source line, through the text view so it can be undone.
    func toggleTask(line: Int) {
        guard let tv = textView, line >= 0, line < lineIndex.count else { return }
        let s = tv.textStorage.string as NSString
        let lr = s.lineRange(for: NSRange(location: lineIndex.start(of: line), length: 0))
        guard let m = Self.taskPattern.firstMatch(in: s as String, range: lr) else { return }
        let box = m.range(at: 1)
        replace(box, with: s.substring(with: box) != " " ? " " : "x")
    }

    // MARK: editing primitives (used by Formatting.swift)

    /// Replaces text in the editor, undoably, and lets it re-highlight and save.
    /// The text storage is edited directly: UITextView.replace(_:withText:) runs
    /// the text through smart punctuation (turning "---" into "—") even with
    /// smartDashesType = .no.
    func replace(_ r: NSRange, with s: String) {
        guard let tv = textView else { return }
        let old = (tv.textStorage.string as NSString).substring(with: r)
        let undo = tv.undoManager
        undo?.beginUndoGrouping()
        undo?.registerUndo(withTarget: self) { me in // its own replace registers the redo
            me.replace(NSRange(location: r.location, length: (s as NSString).length), with: old)
            me.select(NSRange(location: r.location, length: (old as NSString).length))
        }
        undo?.endUndoGrouping()
        tv.textStorage.replaceCharacters(in: r, with: s)
        editorDidChange?()
    }

    func select(_ r: NSRange) {
        guard let tv = textView else { return }
        tv.selectedRange = r
        tv.scrollRangeToVisible(r)
    }
}

/// Reports a touch on a pane (SyncController.paneTouched) and fails at once,
/// so the pane's own gestures (scrolling, selecting, links) are not affected.
final class PaneTouchRecognizer: UIGestureRecognizer {
    private let touched: () -> Void

    init(_ touched: @escaping () -> Void) {
        self.touched = touched
        super.init(target: nil, action: nil)
        cancelsTouchesInView = false
        delaysTouchesBegan = false
        delaysTouchesEnded = false
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent) {
        touched()
        state = .failed
    }
}
