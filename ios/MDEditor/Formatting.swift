// Formatting.swift — the formatting commands and their menus, applied to the
// editor through MarkdownEdits.
import SwiftUI
import UIKit

/// Every formatting command, with its title and the Mac app's shortcut.
enum FormatAction: Hashable {
    case bold, italic, strike, mark, code, link
    case heading(Int) // 0 = body text
    case quote, bulletList, numberedList, taskList, codeBlock, table, rule, toc
    case indent, outdent

    static let inline: [FormatAction] = [.bold, .italic, .strike, .mark, .code, .link]
    static let headings: [FormatAction] = (0...6).map { .heading($0) }
    static let blocks: [FormatAction] = [.quote, .bulletList, .numberedList, .taskList, .codeBlock, .table, .rule, .toc]
    static let indentation: [FormatAction] = [.indent, .outdent]

    @MainActor
    var title: String {
        switch self {
        case .bold: L("粗体")
        case .italic: L("斜体")
        case .strike: L("删除线")
        case .mark: L("高亮")
        case .code: L("行内代码")
        case .link: L("链接")
        case .heading(0): L("正文")
        case .heading(let n): String(format: L("标题 %d"), Int32(n))
        case .quote: L("引用")
        case .bulletList: L("无序列表")
        case .numberedList: L("有序列表")
        case .taskList: L("任务列表")
        case .codeBlock: L("代码块")
        case .table: L("表格…")
        case .rule: L("分隔线")
        case .toc: L("目录 [TOC]")
        case .indent: L("增加缩进")
        case .outdent: L("减少缩进")
        }
    }

    /// The toggling inline format this command applies, if any.
    var inlineKind: InlineKind? {
        switch self {
        case .bold: .strong
        case .italic: .emph
        case .strike: .strike
        case .code: .code
        default: nil
        }
    }

    var shortcut: KeyboardShortcut? {
        switch self {
        case .bold: KeyboardShortcut("b")
        case .italic: KeyboardShortcut("i")
        case .strike: KeyboardShortcut("x", modifiers: [.command, .shift])
        case .mark: KeyboardShortcut("h", modifiers: [.command, .shift])
        case .code: KeyboardShortcut("c", modifiers: [.command, .shift])
        case .link: KeyboardShortcut("k")
        case .heading(0): KeyboardShortcut("0", modifiers: [.command, .option])
        case .heading(let n): KeyboardShortcut(KeyEquivalent(Character(String(n))))
        case .quote: KeyboardShortcut("q", modifiers: [.command, .option])
        case .bulletList: KeyboardShortcut("u", modifiers: [.command, .option])
        case .numberedList: KeyboardShortcut("o", modifiers: [.command, .option])
        case .taskList: KeyboardShortcut("x", modifiers: [.command, .option])
        case .codeBlock: KeyboardShortcut("c", modifiers: [.command, .option])
        case .table: KeyboardShortcut("t", modifiers: [.command, .option])
        case .rule: KeyboardShortcut("-", modifiers: [.command, .option])
        case .toc: nil
        case .indent: KeyboardShortcut("]")
        case .outdent: KeyboardShortcut("[")
        }
    }

    @MainActor
    func perform(_ e: SyncController) {
        switch self {
        case .bold: e.toggle(.strong, "**", placeholder: L("粗体文本"))
        case .italic: e.toggle(.emph, "*", placeholder: L("斜体文本"))
        case .strike: e.toggle(.strike, "~~", placeholder: L("删除线文本"))
        case .code: e.toggle(.code, "`", placeholder: "code")
        case .table: e.requestTable()
        default:
            let label = L("链接文本"), highlighted = L("高亮文本")
            e.edit { s, r in
                switch self {
                case .mark: MarkdownEdits.wrap(s, r, "==", "==", placeholder: highlighted)
                case .link: MarkdownEdits.link(s, r, label: label)
                case .heading(let n): MarkdownEdits.lineOp(s, r, .heading(n))
                case .quote: MarkdownEdits.lineOp(s, r, .quote)
                case .bulletList: MarkdownEdits.lineOp(s, r, .list(.bullet))
                case .numberedList: MarkdownEdits.lineOp(s, r, .list(.numbered))
                case .taskList: MarkdownEdits.lineOp(s, r, .list(.task))
                case .codeBlock: MarkdownEdits.codeBlock(s, r)
                case .rule: MarkdownEdits.insertBlock(s, r, "---\n\n", caret: 5)
                case .toc: MarkdownEdits.insertBlock(s, r, "[TOC]\n\n", caret: 7)
                case .indent: MarkdownEdits.lineOp(s, r, .indent)
                case .outdent: MarkdownEdits.lineOp(s, r, .outdent)
                default: nil
                }
            }
        }
    }
}

/// The menu items for every formatting command — used by the menu bar (with
/// shortcuts) and by the toolbar's format menu.
struct FormatMenuItems: View {
    var shortcuts: Bool
    /// The formats at the selection: their items show a checkmark.
    var active: Set<InlineKind>
    var perform: (FormatAction) -> Void

    var body: some View {
        ForEach(FormatAction.inline, id: \.self, content: item)
        Divider()
        Menu(L("标题")) { ForEach(FormatAction.headings, id: \.self, content: item) }
        ForEach(FormatAction.blocks, id: \.self, content: item)
        Divider()
        ForEach(FormatAction.indentation, id: \.self, content: item)
    }

    @ViewBuilder
    private func item(_ a: FormatAction) -> some View {
        if let kind = a.inlineKind {
            Toggle(a.title, isOn: Binding(get: { active.contains(kind) }, set: { _ in perform(a) }))
                .keyboardShortcut(shortcuts ? a.shortcut : nil)
        } else {
            Button(a.title) { perform(a) }
                .keyboardShortcut(shortcuts ? a.shortcut : nil)
        }
    }
}

/// The toolbar's format menu. Its own view, so selection changes (checkmarks)
/// redraw only the menu.
struct FormatToolbarMenu: View {
    let sync: SyncController

    var body: some View {
        Menu {
            FormatMenuItems(shortcuts: false, active: sync.activeFormats) { $0.perform(sync) }
        } label: {
            // not "textformat": its glyph is localized by the system language (格式),
            // which can differ from the app's
            Label(L("格式"), systemImage: "bold.italic.underline")
        }
    }
}

extension SyncController {
    /// Runs an edit computed from the editor's text and selection.
    func edit(_ make: (NSString, NSRange) -> TextEdit?) {
        guard mode != .preview, let tv = textView, let e = make(tv.textStorage.string as NSString, tv.selectedRange) else { return }
        replace(e.range, with: e.text)
        select(e.selection)
    }

    /// Return inside a list or quote. Returns false to let the text view
    /// insert a plain newline.
    func handleReturn() -> Bool {
        guard let tv = textView, tv.markedTextRange == nil,
              let e = MarkdownEdits.newline(tv.textStorage.string as NSString, tv.selectedRange) else { return false }
        replace(e.range, with: e.text)
        select(e.selection)
        return true
    }

    func handleTab(indent: Bool) {
        edit { MarkdownEdits.tab($0, $1, indent: indent) }
    }

    /// Bold, italic, strikethrough, code: remove the format around the selection
    /// or add it (the Mac app's toolbar toggles).
    func toggle(_ kind: InlineKind, _ marker: String, placeholder: String) {
        edit { s, r in
            let spans = Markdown.inlineSpans(Markdown.highlightSpans(s as String))[kind] ?? []
            return MarkdownEdits.toggle(s, r, kind, spans: spans, marker, marker, placeholder: placeholder)
        }
    }

    /// 表格…: ask for the size first (InsertTableView).
    func requestTable() {
        guard mode != .preview else { return }
        tableReturnsFocus = textView?.isFirstResponder ?? false
        tableRequest = true
    }

    func insertTable(columns: Int, rows: Int) {
        let header = L("| 列 %ld ")
        edit { MarkdownEdits.table($0, $1, columns: columns, rows: rows) { String(format: header, $0) } }
        if tableReturnsFocus { textView?.becomeFirstResponder() }
    }
}
