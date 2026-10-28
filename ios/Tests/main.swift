// main.swift — tests for MarkdownEdits, run on the Mac by `make ipad-test`.
// In the strings, ‸ is the caret and ⟨…⟩ the selection.
import Foundation

var failures = 0, passed = 0

func parse(_ marked: String) -> (NSString, NSRange) {
    var text = "", start = -1, end = -1
    for ch in marked {
        switch ch {
        case "‸": start = (text as NSString).length; end = start
        case "⟨": start = (text as NSString).length
        case "⟩": end = (text as NSString).length
        default: text.append(ch)
        }
    }
    return (text as NSString, NSRange(location: start, length: end - start))
}

func mark(_ s: NSString, _ r: NSRange) -> String {
    let before = s.substring(to: r.location), sel = s.substring(with: r), after = s.substring(from: NSMaxRange(r))
    return r.length == 0 ? before + "‸" + after : before + "⟨" + sel + "⟩" + after
}

func check(_ name: String, _ input: String, _ expected: String?, line: Int = #line,
           _ f: (NSString, NSRange) -> TextEdit?) {
    let (s, r) = parse(input)
    var got: String?
    if let e = f(s, r) {
        got = mark(s.replacingCharacters(in: e.range, with: e.text) as NSString, e.selection)
    }
    if got == expected {
        passed += 1
    } else {
        failures += 1
        print("FAIL \(name) (line \(line))\n  input:    \(input.debugDescription)\n  expected: \(expected.debugDescription)\n  got:      \(got.debugDescription)")
    }
}

func newline(_ s: NSString, _ r: NSRange) -> TextEdit? { MarkdownEdits.newline(s, r) }
func tab(_ s: NSString, _ r: NSRange) -> TextEdit? { MarkdownEdits.tab(s, r, indent: true) }
func backTab(_ s: NSString, _ r: NSRange) -> TextEdit? { MarkdownEdits.tab(s, r, indent: false) }
func op(_ o: LineOp) -> (NSString, NSRange) -> TextEdit? { { MarkdownEdits.lineOp($0, $1, o) } }
func bold(_ s: NSString, _ r: NSRange) -> TextEdit? { MarkdownEdits.wrap(s, r, "**", "**", placeholder: "粗体文本") }

// Return: list continuation
check("ol", "1. a\n2. b‸", "1. a\n2. b\n3. ‸", newline)
check("ol paren", "1) a‸", "1) a\n2) ‸", newline)
check("ul", "- a‸", "- a\n- ‸", newline)
check("ul star", "* a‸", "* a\n* ‸", newline)
check("task", "- [x] done‸", "- [x] done\n- [ ] ‸", newline)
check("numbered task", "1. [ ] a‸", "1. [ ] a\n2. [ ] ‸", newline)
check("quote", "> q‸", "> q\n> ‸", newline)
check("quoted list", "> - a‸", "> - a\n> - ‸", newline)
check("nested keeps indent", "    - a‸", "    - a\n    - ‸", newline)
check("split item", "- ab‸cd", "- ab\n- ‸cd", newline)
check("empty item ends list", "- a\n- ‸", "- a\n‸", newline)
check("empty item before more text", "- a\n- ‸\nnext", "- a\n‸\nnext", newline)
check("chinese item", "1. 第三项‸", "1. 第三项\n2. ‸", newline)
check("plain text", "abc‸", nil, newline)
check("selection", "- ⟨ab⟩", nil, newline)

// Tab / Shift-Tab
check("tab list", "- a‸", "    - a‸", tab)
check("tab list mid", "- a‸b", "    - a‸b", tab)
check("tab plain", "ab‸c", "ab    ‸c", tab)
check("shift-tab", "    - a‸", "- a‸", backTab)
check("shift-tab short indent", "  - a‸", "- a‸", backTab)
check("shift-tab plain", "a‸", "a‸", backTab)
check("tab lines", "⟨a\nb⟩", "⟨    a\n    b⟩", tab)
check("tab keeps empty lines", "⟨a\n\nb⟩", "⟨    a\n\n    b⟩", tab)

// Inline wrapping
check("bold", "x ⟨word⟩ y", "x **⟨word⟩** y", bold)
check("unbold around", "x **⟨word⟩** y", "x ⟨word⟩ y", bold)
check("unbold inside", "x ⟨**word**⟩ y", "x ⟨word⟩ y", bold)
check("bold placeholder", "‸", "**⟨粗体文本⟩**", bold)
check("bold after emoji", "😀 ⟨x⟩", "😀 **⟨x⟩**", bold)
check("link url", "⟨https://x.y⟩", "[⟨链接文本⟩](https://x.y)") { MarkdownEdits.link($0, $1, label: "链接文本") }
check("link text", "⟨名字⟩", "[名字](⟨https://⟩)") { MarkdownEdits.link($0, $1, label: "链接文本") }
check("link english label", "⟨https://x.y⟩", "[⟨link text⟩](https://x.y)") { MarkdownEdits.link($0, $1, label: "link text") }

// Format toggles, with the spans from the C highlighter (as the app does)
func toggle(_ k: InlineKind, _ m: String) -> (NSString, NSRange) -> TextEdit? {
    { s, r in
        let spans = Markdown.inlineSpans(Markdown.highlightSpans(s as String))[k] ?? []
        return MarkdownEdits.toggle(s, r, k, spans: spans, m, m, placeholder: "文本")
    }
}
check("unbold caret", "x **wo‸rd** y", "x wo‸rd y", toggle(.strong, "**"))
check("unbold selection", "x **⟨word⟩** y", "x ⟨word⟩ y", toggle(.strong, "**"))
check("unbold part", "**a⟨b⟩c**", "a⟨b⟩c", toggle(.strong, "**"))
check("unbold whole span selected", "⟨**w**⟩", "⟨w⟩", toggle(.strong, "**"))
check("bold at edge wraps", "**w**‸", "**w****⟨文本⟩**", toggle(.strong, "**"))
check("bold plain", "a ⟨w⟩", "a **⟨w⟩**", toggle(.strong, "**"))
check("bold-italic: bold off", "***b‸i***", "*b‸i*", toggle(.strong, "**"))
check("bold-italic: italic off", "***b‸i***", "**b‸i**", toggle(.emph, "*"))
check("italic inside bold", "**a *b‸* c**", "**a b‸ c**", toggle(.emph, "*"))
check("underscore italic", "_a‸_", "a‸", toggle(.emph, "*"))
check("unstrike", "~~x‸~~", "x‸", toggle(.strike, "~~"))
check("uncode double backticks", "``a‸``", "a‸", toggle(.code, "`"))
check("highlight is not code", "==a‸==", "==a`⟨文本⟩`==", toggle(.code, "`"))
check("unbold after emoji", "😀 **⟨x⟩**", "😀 ⟨x⟩", toggle(.strong, "**"))
check("bold in chinese", "中**文‸字**", "中文‸字", toggle(.strong, "**"))

// Tables
check("table 2×1", "abc‸", "abc\n\n| ⟨列 1⟩ | 列 2 |\n| --- | --- |\n|     |     |\n") {
    MarkdownEdits.table($0, $1, columns: 2, rows: 1) { "| 列 \($0) " }
}
check("table english header", "‸", "| ⟨Column 1⟩ |\n| --- |\n|     |\n|     |\n") {
    MarkdownEdits.table($0, $1, columns: 1, rows: 2) { "| Column \($0) " }
}

// Line formats
check("h2", "Title‸", "## Title‸", op(.heading(2)))
check("h2 toggles off", "## Title‸", "Title‸", op(.heading(2)))
check("h2 → h3", "## Title‸", "### Title‸", op(.heading(3)))
check("body", "### Title‸", "Title‸", op(.heading(0)))
check("ol on", "⟨a\nb⟩", "⟨1. a\n2. b⟩", op(.list(.numbered)))
check("ol off", "⟨1. a\n2. b⟩", "⟨a\nb⟩", op(.list(.numbered)))
check("ul → task", "- a‸", "- [ ] a‸", op(.list(.task)))
check("quote on", "a‸", "> a‸", op(.quote))
check("quote off", "> a‸", "a‸", op(.quote))
check("quote lines", "⟨a\n\nb⟩", "⟨> a\n>\n> b⟩", op(.quote))

// Blocks
check("code block", "abc‸", "abc\n\n```‸\n\n```\n") { MarkdownEdits.codeBlock($0, $1) }
check("code block around lines", "⟨a\nb⟩", "```‸\na\nb\n```\n") { MarkdownEdits.codeBlock($0, $1) }
check("rule", "‸", "---\n\n‸") { MarkdownEdits.insertBlock($0, $1, "---\n\n", caret: 5) }

print("\(passed)/\(passed + failures) passed")
exit(failures == 0 ? 0 : 1)
