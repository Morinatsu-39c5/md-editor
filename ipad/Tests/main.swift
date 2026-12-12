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
check("CRLF tab", "⟨first\r\nsecond⟩\r\nthird", "⟨    first\r\n    second⟩\r\nthird", tab)
check("CRLF quote", "⟨first\r\nsecond⟩\r\nthird", "⟨> first\r\n> second⟩\r\nthird", op(.quote))
check("CRLF exit", "- ‸\r\nnext", "‸\r\nnext", newline)
check("CRLF continuation", "a\r\n- abc‸", "a\r\n- abc\r\n- ‸", newline)
check("mixed endings", "⟨a\r\nb\nc⟩", "⟨    a\r\n    b\n    c⟩", tab)
check("CRLF block", "a‸\r\nnext", "# a‸\r\nnext", op(.heading(1)))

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

// Pencil roll → scroll
func checkRoll(_ name: String, _ angles: [Double], _ expected: [Double], line: Int = #line) {
    var t = RollTracker()
    let got = angles.map { (t.update($0) * 1000).rounded() / 1000 }
    if got == expected {
        passed += 1
    } else {
        failures += 1
        print("FAIL \(name) (line \(line))\n  expected: \(expected)\n  got:      \(got)")
    }
}
let k = RollTracker.pointsPerRadian
checkRoll("roll: first sample only sets the start", [1.0], [0])
checkRoll("roll: wobble below the start angle", [0, 0.05, 0.1, 0.05], [0, 0, 0, 0])
checkRoll("roll: start counts the whole roll", [0, 0.1, 0.2], [0, 0, 0.2 * k])
checkRoll("roll: then every step", [0, 0.2, 0.3], [0, 0.2 * k, 0.1 * k])
checkRoll("roll: backwards scrolls up", [0, -0.2, -0.3], [0, -0.2 * k, -0.1 * k])
checkRoll("roll: noise ignored", [0, 0.2, 0.201], [0, 0.2 * k, 0])
checkRoll("roll: across the ±π seam", [0, 0.2, .pi - 0.05, -.pi + 0.05],
          [0, 0.2 * k, ((.pi - 0.25) * k * 1000).rounded() / 1000, (0.1 * k * 1000).rounded() / 1000])
do {
    var t = RollTracker()
    _ = t.update(0); _ = t.update(0.3)
    t.lift() // out of hover range: the jump to the next angle is not a roll
    let jump = t.update(2.0), next = t.update(2.1)
    if jump == 0 && abs(next - 0.1 * k) < 0.001 && t.rolling { passed += 1 } else {
        failures += 1
        print("FAIL roll: lift (jump \(jump), next \(next))")
    }
    t.reset()
    if t.update(0) == 0 && t.update(0.1) == 0 && !t.rolling { passed += 1 } else {
        failures += 1
        print("FAIL roll: reset starts over")
    }
}

// Pencil roll: smoothing, speed, direction
func rollTotal(_ angles: [Double], smoothing: Int = 0, speed: Double = 1, reversed: Bool = false) -> Double {
    var t = RollTracker(smoothing: smoothing, speed: speed, reversed: reversed)
    return angles.reduce(0) { $0 + t.update($1) }
}
func expectRoll(_ name: String, _ got: Double, _ expected: Double, tolerance: Double = 0.5, line: Int = #line) {
    if abs(got - expected) <= tolerance {
        passed += 1
    } else {
        failures += 1
        print("FAIL \(name) (line \(line))\n  expected: \(expected)\n  got:      \(got)")
    }
}
let twitch = [0.0, 0.17, 0.0] // a quick 10° wobble and back
expectRoll("roll: unfiltered twitch scrolls there and back", rollTotal(twitch), 0)
do {
    var t = RollTracker()
    let steps = twitch.map { t.update($0) }
    expectRoll("roll: unfiltered twitch moves", abs(steps[1]), 0.17 * k)
}
do {
    var t = RollTracker(smoothing: 2)
    let moved = twitch.map { abs(t.update($0)) }.reduce(0, +)
    expectRoll("roll: smoothing holds a twitch", moved, 0, tolerance: 0)
}
let slow = (0...300).map { Double($0) * 0.001 } // 0 → 0.3 rad in steps below the dead band
expectRoll("roll: slow roll still scrolls in full", rollTotal(slow), 0.3 * k, tolerance: 0.002 * k)
let steady = (0...60).map { Double($0) * 0.01 } + Array(repeating: 0.6, count: 40) // then held still
expectRoll("roll: smoothing catches up when held", rollTotal(steady, smoothing: 3), 0.6 * k, tolerance: 0.01 * k)
expectRoll("roll: speed", rollTotal(steady, speed: 2), 1.2 * k, tolerance: 0.002 * k)
expectRoll("roll: reversed", rollTotal(steady, reversed: true), -0.6 * k, tolerance: 0.002 * k)

// Handedness from the barrel's lean
func expectHand(_ name: String, _ got: Bool, _ expected: Bool, line: Int = #line) {
    if got == expected { passed += 1 } else {
        failures += 1
        print("FAIL \(name) (line \(line)): got \(got ? "right" : "left")")
    }
}
expectHand("hand: barrel to the lower right", Handedness.guess(azimuth: .pi / 4, previous: false), true)
expectHand("hand: barrel to the lower left", Handedness.guess(azimuth: 3 * .pi / 4, previous: true), false)
expectHand("hand: straight back keeps right", Handedness.guess(azimuth: .pi / 2, previous: true), true)
expectHand("hand: straight back keeps left", Handedness.guess(azimuth: .pi / 2 + 0.1, previous: false), false)

// Haptic ticks every fixed distance
do {
    func ticks(_ ds: [Double]) -> [Int] {
        var t = TickCounter()
        return ds.map { t.add($0) }
    }
    let st = TickCounter.step
    let cases: [(String, [Double], [Int])] = [
        ("ticks: none before the step", [st * 0.4, st * 0.4], [0, 0]),
        ("ticks: one at the step", [st * 0.6, st * 0.6, st * 0.6], [0, 1, 0]),
        ("ticks: either direction counts", [st * 0.6, -st * 0.6], [0, 1]),
        ("ticks: a long jump", [st * 2.5], [2]),
        ("ticks: no movement, no tick", [0, 0, 0], [0, 0, 0]),
    ]
    for (name, ds, expected) in cases {
        let got = ticks(ds)
        if got == expected { passed += 1 } else {
            failures += 1
            print("FAIL \(name)\n  expected: \(expected)\n  got:      \(got)")
        }
    }
}

// Handoff: the Mac's iCloud path on this iPad
func expectPath(_ name: String, _ got: String?, _ expected: String?, line: Int = #line) {
    if got == expected { passed += 1 } else {
        failures += 1
        print("FAIL \(name) (line \(line))\n  expected: \(expected ?? "nil")\n  got:      \(got ?? "nil")")
    }
}
if !CommandLine.arguments.contains("--skip-handoff") {
    expectPath("handoff: relative on the Mac",
               HandoffPaths.relative("/Users/a/Library/Mobile Documents/com~apple~CloudDocs/笔记/a.md"), "com~apple~CloudDocs/笔记/a.md")
    expectPath("handoff: relative on the iPad",
               HandoffPaths.relative("/private/var/mobile/Library/Mobile Documents/com~apple~CloudDocs/笔记"), "com~apple~CloudDocs/笔记")
    expectPath("handoff: outside iCloud", HandoffPaths.relative("/Users/a/Documents/a.md"), nil)
    let ipadRoot = URL(fileURLWithPath: "/private/var/mobile/Library/Mobile Documents/com~apple~CloudDocs")
    let ipadNotes = ipadRoot.appendingPathComponent("笔记")
    let folders = [(path: "com~apple~CloudDocs", url: ipadRoot), (path: "com~apple~CloudDocs/笔记", url: ipadNotes)]
    expectPath("handoff: in the granted root", HandoffPaths.resolve("com~apple~CloudDocs/工作/b.md", in: folders)?.path,
               ipadRoot.path + "/工作/b.md")
    expectPath("handoff: deepest folder wins", HandoffPaths.resolve("com~apple~CloudDocs/笔记/a.md", in: folders)?.path,
               ipadNotes.path + "/a.md")
    expectPath("handoff: not in any folder", HandoffPaths.resolve("iCloud~com~x~y/Documents/c.md", in: folders)?.path, nil)
    expectPath("handoff: a sibling with a longer name is not inside",
               HandoffPaths.resolve("com~apple~CloudDocs/笔记本/d.md", folder: "com~apple~CloudDocs/笔记", url: ipadNotes)?.path, nil)
    expectPath("handoff: decomposed vs composed names",
               HandoffPaths.resolve("com~apple~CloudDocs/Cafe\u{301}/e.md", folder: "com~apple~CloudDocs/Café", url: ipadRoot)?.path,
               ipadRoot.path + "/e.md")
}

// Markdown files on the web
expectPath("url: scheme added", RemoteLinks.parse("  example.com/a.md \n")?.absoluteString, "https://example.com/a.md")
expectPath("url: http kept", RemoteLinks.parse("http://example.com/a.md")?.absoluteString, "http://example.com/a.md")
expectPath("url: not the web", RemoteLinks.parse("ftp://example.com/a.md")?.absoluteString, nil)
expectPath("url: no host", RemoteLinks.parse("https://")?.absoluteString, nil)
expectPath("url: empty", RemoteLinks.parse("   ")?.absoluteString, nil)
expectPath("url: spaces encoded", RemoteLinks.parse("example.com/my notes.md")?.absoluteString, "https://example.com/my%20notes.md")
expectPath("url: github page → raw",
           RemoteLinks.parse("https://github.com/user/repo/blob/main/docs/README.md?plain=1")?.absoluteString,
           "https://raw.githubusercontent.com/user/repo/main/docs/README.md")
expectPath("url: github other page kept", RemoteLinks.parse("https://github.com/user/repo/tree/main/docs")?.absoluteString,
           "https://github.com/user/repo/tree/main/docs")
expectPath("url: github blob owner", RemoteLinks.parse("https://github.com/blob/repo/blob/main/a%20b.md")?.absoluteString,
           "https://raw.githubusercontent.com/blob/repo/main/a%20b.md")
expectPath("url: github incomplete path", RemoteLinks.parse("https://github.com/blob/repo")?.absoluteString,
           "https://github.com/blob/repo")
expectPath("url: gitlab page → raw", RemoteLinks.parse("https://gitlab.com/g/p/-/blob/main/a.md")?.absoluteString,
           "https://gitlab.com/g/p/-/raw/main/a.md")
expectPath("url: markdown ext", RemoteLinks.isMarkdown("/x/Notes.MarkDown") ? "yes" : "no", "yes")
expectPath("url: other ext", RemoteLinks.isMarkdown("/x/page.html") ? "yes" : "no", "no")
expectPath("url: name", RemoteLinks.name(URL(string: "https://example.com/docs/%E7%AC%94%E8%AE%B0.md")!), "笔记.md")
expectPath("url: name of a site", RemoteLinks.name(URL(string: "https://example.com/")!), "example.com")

print("\(passed)/\(passed + failures) passed")
exit(failures == 0 ? 0 : 1)
