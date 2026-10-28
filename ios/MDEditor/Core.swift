// Core.swift — Swift wrappers around the C Markdown renderer and highlighter.
import Foundation

enum Markdown {
    struct Heading: Hashable {
        var level: Int // 1...6
        var line: Int  // 0-based source line
        var text: String
    }

    struct Rendered {
        var html = ""
        var headings: [Heading] = []
    }

    /// Preview HTML with data-line attributes (for scroll sync and task
    /// checkboxes), plus the headings for the outline.
    static func render(_ text: String) -> Rendered {
        text.withCString { p in
            var r = MdResult()
            md_render(p, strlen(p), Int32(MD_SOURCE_LINES), &r)
            defer { md_result_free(&r) }
            var out = Rendered(html: r.html.map { String(cString: $0) } ?? "")
            for i in 0..<Int(r.nheadings) {
                let h = r.headings[i]
                out.headings.append(Heading(level: Int(h.level), line: Int(h.line),
                                            text: h.text.map { String(cString: $0) } ?? ""))
            }
            return out
        }
    }

    struct Span {
        var range: NSRange // UTF-16, ready for NSAttributedString
        var kind: HlKind
    }

    /// Syntax spans for the editor. hl_scan works on UTF-8 byte offsets, so they
    /// are mapped to UTF-16 units here (non-BMP characters take two).
    static func highlightSpans(_ text: String) -> [Span] {
        let bytes = Array(text.utf8)
        var map = [Int](repeating: 0, count: bytes.count + 1)
        var i = 0, k = 0
        while i < bytes.count {
            let c = bytes[i]
            let n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4
            for j in 0..<n where i + j < bytes.count { map[i + j] = k }
            k += n == 4 ? 2 : 1
            i += n
        }
        map[bytes.count] = k

        var raw: UnsafeMutablePointer<HlSpan>?
        let count = text.withCString { hl_scan($0, Int32(bytes.count), &raw) }
        defer { free(raw) }
        guard let raw else { return [] }
        var spans: [Span] = []
        spans.reserveCapacity(Int(count))
        for s in UnsafeBufferPointer(start: raw, count: Int(count)) {
            let a = map[Int(s.start)], b = min(map[Int(s.start + s.len)], k)
            if a < b { spans.append(Span(range: NSRange(location: a, length: b - a), kind: s.kind)) }
        }
        return spans
    }
}

extension Markdown {
    /// The highlighter's bold / italic / strikethrough / code spans, by format.
    static func inlineSpans(_ spans: [Span]) -> [InlineKind: [NSRange]] {
        var out: [InlineKind: [NSRange]] = [:]
        for s in spans {
            let kind: InlineKind
            switch s.kind {
            case HL_STRONG: kind = .strong
            case HL_EMPH: kind = .emph
            case HL_STRIKE: kind = .strike
            case HL_CODE: kind = .code
            default: continue
            }
            out[kind, default: []].append(s.range)
        }
        return out
    }
}

/// UTF-16 offsets of every line start, for line ↔ position mapping.
struct LineIndex {
    private(set) var starts: [Int] = [0]

    init(_ s: NSString) {
        let n = s.length
        var i = 0
        while i < n {
            let c = s.character(at: i)
            if c == 0x0A { starts.append(i + 1) }
            i += 1
        }
    }

    var count: Int { starts.count }

    /// The 0-based line containing UTF-16 offset `pos`.
    func line(at pos: Int) -> Int {
        var lo = 0, hi = starts.count - 1
        while lo < hi {
            let mid = (lo + hi + 1) / 2
            if starts[mid] <= pos { lo = mid } else { hi = mid - 1 }
        }
        return lo
    }

    func start(of line: Int) -> Int { starts[max(0, min(line, starts.count - 1))] }
}
