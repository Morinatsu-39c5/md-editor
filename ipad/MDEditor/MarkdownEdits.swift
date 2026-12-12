// MarkdownEdits.swift — Markdown editing commands as pure functions of the text
// and selection, ported from the Mac app (wrap_action, link_action, line_op,
// handle_newline, handle_tab in src/app.c). Foundation only, so `make ipad-test`
// can run them on the Mac.
import Foundation

/// Replace `range` with `text`, then select `selection`.
struct TextEdit: Equatable {
    var range: NSRange
    var text: String
    var selection: NSRange
}

enum ListKind { case bullet, numbered, task }

/// Inline formats that toggle: inside one, the command removes its markers.
enum InlineKind: CaseIterable { case strong, emph, strike, code }

enum LineOp {
    case heading(Int), quote, list(ListKind), indent, outdent
}

/// The length of a list marker (including a task box) at the start of `t`.
/// Markers are ASCII, so the length is the same in characters and UTF-16 units.
func listMarker(_ t: some StringProtocol) -> (length: Int, kind: ListKind)? {
    let b = Array(t.utf8.prefix(16))
    func at(_ i: Int) -> UInt8 { i < b.count ? b[i] : 0 }
    var k = 0, kind = ListKind.bullet
    if (at(0) == UInt8(ascii: "-") || at(0) == UInt8(ascii: "*") || at(0) == UInt8(ascii: "+")) && at(1) == 32 {
        k = 2
    } else {
        while k < 9, (48...57).contains(at(k)) { k += 1 }
        guard k > 0, at(k) == UInt8(ascii: ".") || at(k) == UInt8(ascii: ")"), at(k + 1) == 32 else { return nil }
        k += 2
        kind = .numbered
    }
    if at(k) == UInt8(ascii: "["), [32, UInt8(ascii: "x"), UInt8(ascii: "X")].contains(at(k + 1)),
       at(k + 2) == UInt8(ascii: "]"), at(k + 3) == 32 {
        k += 4
        kind = .task
    }
    return (k, kind)
}

private func utf16Length(_ s: String) -> Int { (s as NSString).length }

enum MarkdownEdits {
    /// Wraps the selection in `pre`/`post`, or unwraps it when it already is.
    static func wrap(_ s: NSString, _ r: NSRange, _ pre: String, _ post: String, placeholder: String) -> TextEdit {
        let pl = utf16Length(pre), ql = utf16Length(post)
        if r.location >= pl, NSMaxRange(r) + ql <= s.length,
           s.substring(with: NSRange(location: r.location - pl, length: pl)) == pre,
           s.substring(with: NSRange(location: NSMaxRange(r), length: ql)) == post {
            return TextEdit(range: NSRange(location: r.location - pl, length: r.length + pl + ql),
                            text: s.substring(with: r),
                            selection: NSRange(location: r.location - pl, length: r.length))
        }
        if r.length >= pl + ql {
            let sel = s.substring(with: r)
            if sel.hasPrefix(pre) && sel.hasSuffix(post) {
                let inner = (sel as NSString).substring(with: NSRange(location: pl, length: r.length - pl - ql))
                return TextEdit(range: r, text: inner, selection: NSRange(location: r.location, length: utf16Length(inner)))
            }
        }
        let inner = r.length > 0 ? s.substring(with: r) : placeholder
        return TextEdit(range: r, text: pre + inner + post,
                        selection: NSRange(location: r.location + pl, length: utf16Length(inner)))
    }

    /// The number of marker characters at each end of `span` (a highlighter
    /// span of `kind`), or 0 when its text does not start with this kind's
    /// markers (==highlight== comes from the highlighter as a code span).
    static func markerLength(_ s: NSString, _ span: NSRange, _ kind: InlineKind) -> Int {
        guard span.length > 0, NSMaxRange(span) <= s.length else { return 0 }
        let c = s.character(at: span.location)
        var run = 0
        while run < span.length && s.character(at: span.location + run) == c { run += 1 }
        let L: Int
        switch kind {
        case .strong: L = c == 42 || c == 95 ? (run >= 2 ? 2 : 0) : 0 // * or _
        case .emph: L = c == 42 || c == 95 ? 1 : 0
        case .strike: L = c == 126 ? min(run, 2) : 0 // ~
        case .code: L = c == 96 ? run : 0 // `
        }
        return span.length >= 2 * L ? L : 0
    }

    /// The innermost span of `kind` holding the selection (for a caret: strictly
    /// inside it, not at either end).
    static func formatSpan(_ s: NSString, _ r: NSRange, _ kind: InlineKind, spans: [NSRange]) -> NSRange? {
        var best: NSRange?
        for f in spans where markerLength(s, f, kind) > 0 {
            guard r.location >= f.location && NSMaxRange(r) <= NSMaxRange(f) else { continue }
            if r.length == 0 && (r.location == f.location || r.location == NSMaxRange(f)) { continue }
            if best == nil || f.length < best!.length { best = f }
        }
        return best
    }

    /// Bold, italic, strikethrough and inline code: inside such a span remove its
    /// markers (keeping the selected text selected), otherwise wrap the selection.
    /// `spans` are the highlighter's spans of `kind` for the current text.
    static func toggle(_ s: NSString, _ r: NSRange, _ kind: InlineKind, spans: [NSRange],
                       _ pre: String, _ post: String, placeholder: String) -> TextEdit {
        if let f = formatSpan(s, r, kind, spans: spans) {
            let L = markerLength(s, f, kind)
            let lo = min(max(r.location, f.location + L), NSMaxRange(f) - L)
            let hi = min(max(NSMaxRange(r), f.location + L), NSMaxRange(f) - L)
            return TextEdit(range: f, text: s.substring(with: NSRange(location: f.location + L, length: f.length - 2 * L)),
                            selection: NSRange(location: lo - L, length: hi - lo))
        }
        let inner = r.length > 0 ? s.substring(with: r) : placeholder
        return TextEdit(range: r, text: pre + inner + post,
                        selection: NSRange(location: r.location + utf16Length(pre), length: utf16Length(inner)))
    }

    static func link(_ s: NSString, _ r: NSRange, label: String) -> TextEdit {
        let sel = s.substring(with: r)
        if r.length > 0 && (sel.hasPrefix("http://") || sel.hasPrefix("https://")) {
            return TextEdit(range: r, text: "[\(label)](\(sel))", selection: NSRange(location: r.location + 1, length: utf16Length(label)))
        }
        let text = r.length > 0 ? sel : label
        return TextEdit(range: r, text: "[\(text)](https://)",
                        selection: NSRange(location: r.location + 1 + utf16Length(text) + 2, length: 8))
    }

    /// A table with `columns` header cells (`header(i)` is the text of cell i,
    /// e.g. "| 列 1 ") and `rows` empty body rows; the first header's name is selected.
    static func table(_ s: NSString, _ r: NSRange, columns: Int, rows: Int, header: (Int) -> String) -> TextEdit {
        var t = ""
        for c in 1...columns { t += header(c) }
        t += "|\n" + String(repeating: "| --- ", count: columns) + "|\n"
        for _ in 0..<rows { t += String(repeating: "|     ", count: columns) + "|\n" }
        return insertBlock(s, r, t, caret: 2, length: utf16Length(header(1)) - 3)
    }

    /// Preserve the surrounding document's newline, including a CRLF pair.
    private static func lineBreak(_ s: NSString, at position: Int) -> String {
        var start = 0, end = 0, contents = 0
        s.getLineStart(&start, end: &end, contentsEnd: &contents, for: NSRange(location: position, length: 0))
        if end == contents && start > 0 {
            s.getLineStart(nil, end: &end, contentsEnd: &contents, for: NSRange(location: start - 1, length: 0))
        }
        return end > contents ? s.substring(with: NSRange(location: contents, length: end - contents)) : "\n"
    }

    /// Inserts a block at the caret, starting a new paragraph if needed.
    static func insertBlock(_ s: NSString, _ r: NSRange, _ block: String, caret: Int, length: Int = 0) -> TextEdit {
        let nl = lineBreak(s, at: r.location)
        let lead = s.lineRange(for: NSRange(location: r.location, length: 0)).location == r.location ? "" : nl + nl
        let body = block.replacingOccurrences(of: "\n", with: nl)
        let prefix = (block as NSString).substring(to: caret).replacingOccurrences(of: "\n", with: nl)
        return TextEdit(range: r, text: lead + body,
                        selection: NSRange(location: r.location + utf16Length(lead + prefix), length: length))
    }

    static func codeBlock(_ s: NSString, _ r: NSRange) -> TextEdit {
        guard r.length > 0 else {
            return insertBlock(s, r, "```\n\n```\n", caret: 3) // caret after ``` for the language name
        }
        let lr = s.lineRange(for: r)
        var blk = s.substring(with: lr)
        let nl = lineBreak(s, at: lr.location)
        if blk.last?.isNewline != true { blk += nl }
        return TextEdit(range: lr, text: "```" + nl + blk + "```" + nl, selection: NSRange(location: lr.location + 3, length: 0))
    }

    /// Applies a line-level format to every line touched by the selection;
    /// lists and quotes toggle off when every line already has them.
    static func lineOp(_ s: NSString, _ r: NSRange, _ op: LineOp) -> TextEdit {
        let lr = s.lineRange(for: r)
        var blk = s.substring(with: lr)
        let trailingNL = blk.last?.isNewline == true ? String(blk.removeLast()) : ""
        let lines = blk.split(omittingEmptySubsequences: false, whereSeparator: \.isNewline)

        var all = true, any = false
        for line in lines {
            let t = line.drop(while: { $0 == " " })
            if t.isEmpty { continue }
            any = true
            switch op {
            case .quote: if !t.hasPrefix(">") { all = false }
            case .list(let kind): if listMarker(t)?.kind != kind { all = false }
            default: break
            }
        }
        if !any { all = false }

        var out: [String] = []
        var num = 1
        for part in lines {
            let line = String(part)
            let ind = line.prefix(while: { $0 == " " }).count
            let indent = String(line.prefix(ind)), t = String(line.dropFirst(ind))
            let empty = t.isEmpty, many = lines.count > 1
            switch op {
            case .heading(let level):
                let h = t.prefix(while: { $0 == "#" }).count
                var body = t, had = 0
                if (1...6).contains(h) && (t.count == h || t.dropFirst(h).first == " ") {
                    body = String(t.dropFirst(h).drop(while: { $0 == " " }))
                    had = h
                }
                let marker = level > 0 && had != level && !(empty && many) ? String(repeating: "#", count: level) + " " : ""
                out.append(indent + marker + body)
            case .quote:
                if all {
                    var b = Substring(t)
                    if b.first == ">" { b = b.dropFirst() }
                    if b.first == " " { b = b.dropFirst() }
                    out.append(indent + b)
                } else if empty && many {
                    out.append(">")
                } else {
                    out.append("> " + line)
                }
            case .list(let kind):
                if empty && many {
                    out.append(indent)
                    continue
                }
                var marker = ""
                if !all {
                    switch kind {
                    case .bullet: marker = "- "
                    case .numbered: marker = "\(num). "; num += 1
                    case .task: marker = "- [ ] "
                    }
                }
                out.append(indent + marker + t.dropFirst(listMarker(t)?.length ?? 0))
            case .indent:
                out.append(empty ? line : "    " + line)
            case .outdent:
                out.append(String(line.dropFirst(min(ind, 4))))
            }
        }

        var result = ""
        for (part, formatted) in zip(lines, out) {
            result += formatted
            if part.endIndex < blk.endIndex { result.append(blk[part.endIndex]) }
        }
        let outLen = utf16Length(result)
        result += trailingNL
        let sel: NSRange
        if r.length == 0 && lines.count == 1 {
            // keep the caret at the same spot relative to the line end
            let oldTail = lr.location + lr.length - utf16Length(trailingNL) - r.location
            sel = NSRange(location: lr.location + max(0, outLen - oldTail), length: 0)
        } else {
            sel = NSRange(location: lr.location, length: outLen)
        }
        return TextEdit(range: lr, text: result, selection: sel)
    }

    /// Return inside a list or quote: continue it, or end it on an empty item.
    /// nil means a plain newline.
    static func newline(_ s: NSString, _ r: NSRange) -> TextEdit? {
        guard r.length == 0 else { return nil }
        let lr = s.lineRange(for: NSRange(location: r.location, length: 0))
        let u = Array(s.substring(with: NSRange(location: lr.location, length: r.location - lr.location)).utf8)
        var p = 0
        while p < u.count && u[p] == 32 { p += 1 }
        let qs = p
        while p < u.count && u[p] == UInt8(ascii: ">") {
            p += 1
            if p < u.count && u[p] == 32 { p += 1 }
        }
        let quoted = p > qs
        let tail = String(decoding: u[p...], as: UTF8.self)
        let marker = listMarker(tail)
        guard marker != nil || quoted else { return nil }

        var lineEnd = 0
        s.getLineStart(nil, end: nil, contentsEnd: &lineEnd, for: r)
        if tail.dropFirst(marker?.length ?? 0).allSatisfy({ $0 == " " }) && r.location == lineEnd {
            // empty item: end the list
            return TextEdit(range: NSRange(location: lr.location, length: r.location - lr.location), text: "",
                            selection: NSRange(location: lr.location, length: 0))
        }
        var ins = lineBreak(s, at: r.location) + String(decoding: u[..<p], as: UTF8.self)
        if let marker {
            let digits = tail.prefix(while: \.isASCII).prefix(while: \.isNumber)
            if let n = Int(digits) {
                ins += "\(n + 1)\(tail.dropFirst(digits.count).prefix(1)) "
            } else {
                ins += "\(tail.prefix(1)) "
            }
            if marker.kind == .task { ins += "[ ] " }
        }
        return TextEdit(range: r, text: ins, selection: NSRange(location: r.location + utf16Length(ins), length: 0))
    }

    /// Tab / Shift-Tab: indent list items and multi-line selections; elsewhere
    /// Tab inserts four spaces.
    static func tab(_ s: NSString, _ r: NSRange, indent: Bool) -> TextEdit {
        let block = s.substring(with: s.lineRange(for: r))
        let multi = block.dropLast().contains(where: \.isNewline)
        if multi || listMarker(block.drop(while: { $0 == " " })) != nil || !indent {
            return lineOp(s, r, indent ? .indent : .outdent)
        }
        return TextEdit(range: r, text: "    ", selection: NSRange(location: r.location + 4, length: 0))
    }
}
