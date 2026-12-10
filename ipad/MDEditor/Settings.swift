// Settings.swift — text, appearance and language settings shared by every
// window (the Mac app's 首选项, with the same defaults keys), and L(), the UI
// string lookup through the shared translation table (shared/src/i18n.c).
import Observation
import SwiftUI
import UIKit

/// A UI string in the current language: the Simplified Chinese text is the key.
/// Reading the language here makes views that show the string follow a switch.
@MainActor
func L(_ zh: String) -> String {
    _ = AppSettings.shared.language
    return zh.withCString { String(cString: T($0)) }
}

/// Text settings for the editor, the preview body, headings and code.
enum TextPart: Int, CaseIterable {
    case editor, body, heading, code
}

enum TextAppearance: String, CaseIterable {
    case light, dark

    var interfaceStyle: UIUserInterfaceStyle { self == .dark ? .dark : .light }
}

struct FontPref: Equatable {
    var family = "" // "" = the default font
    var size: Double // pt; for headings a percentage of the default sizes
    private var lightColor = "" // "#rrggbb", "" = default
    private var darkColor = ""

    init(size: Double) { self.size = size }

    subscript(colorFor appearance: TextAppearance) -> String {
        get { appearance == .dark ? darkColor : lightColor }
        set {
            if appearance == .dark { darkColor = newValue }
            else { lightColor = newValue }
        }
    }

    func foreground(fallback: UIColor) -> UIColor {
        let light = UIColor(hex: lightColor) ?? fallback
        let dark = UIColor(hex: darkColor) ?? fallback
        return UIColor { traits in
            (traits.userInterfaceStyle == .dark ? dark : light).resolvedColor(with: traits)
        }
    }
}

enum Theme: Int, CaseIterable {
    case system, light, dark
}

struct PencilPrefs: Equatable {
    /// Squeeze opens the format menu.
    var menu = true
    /// Roll scroll speed, a multiple of RollTracker.pointsPerRadian.
    var speed = 1.0
    /// RollTracker.Smoothing level: 0 off … 3 high.
    var smoothing = 2
    var reversed = false
    /// Handedness.rawValue: the menu opens on the side away from the hand.
    var hand = Handedness.auto.rawValue
    /// A haptic tick on the pencil every TickCounter.step points scrolled.
    var haptics = true

    static let speedRange: ClosedRange<Double> = 0.25...4
    static let smoothingLevels = 4

    init() {}

    init(_ ud: UserDefaults) {
        if ud.object(forKey: "PencilSqueezeMenu") != nil { menu = ud.bool(forKey: "PencilSqueezeMenu") }
        if ud.object(forKey: "PencilScrollSpeed") != nil { speed = ud.double(forKey: "PencilScrollSpeed") }
        if ud.object(forKey: "PencilSmoothing") != nil { smoothing = ud.integer(forKey: "PencilSmoothing") }
        reversed = ud.bool(forKey: "PencilReverseScroll")
        hand = ud.integer(forKey: "PencilHand")
        if ud.object(forKey: "PencilHaptics") != nil { haptics = ud.bool(forKey: "PencilHaptics") }
        self = clamped
    }

    var clamped: PencilPrefs {
        var p = self
        p.speed = min(max((speed * 4).rounded() / 4, Self.speedRange.lowerBound), Self.speedRange.upperBound)
        p.smoothing = min(max(smoothing, 0), Self.smoothingLevels - 1)
        if Handedness(rawValue: hand) == nil { p.hand = Handedness.auto.rawValue }
        return p
    }

    func save(_ ud: UserDefaults) {
        ud.set(menu, forKey: "PencilSqueezeMenu")
        ud.set(speed, forKey: "PencilScrollSpeed")
        ud.set(smoothing, forKey: "PencilSmoothing")
        ud.set(reversed, forKey: "PencilReverseScroll")
        ud.set(hand, forKey: "PencilHand")
        ud.set(haptics, forKey: "PencilHaptics")
    }
}

@MainActor
@Observable
final class AppSettings {
    static let shared = AppSettings()

    /// Larger than the Mac app's 14 / 16 / 100% / 14: an iPad is read from further away.
    static let defaultSizes: [Double] = [16, 17, 100, 15]
    static let sizeRange: ClosedRange<Double> = 9...48
    static let headingRange: ClosedRange<Double> = 50...200
    static let floatingControlsOpacityRange = 0.3...1.0

    private(set) var fonts: [FontPref] = defaultSizes.map { FontPref(size: $0) }
    private(set) var theme = Theme.system
    private(set) var background = "" // "#rrggbb", "" = default
    private(set) var accent = ""
    private(set) var floatingControlsOpacity = 1.0
    /// The chosen language (LANG_*), or -1 to follow the system.
    private(set) var languageChoice = -1
    /// The language in use.
    private(set) var language = Int(LANG_HANS)
    /// Changes whenever a text or appearance setting does.
    private(set) var revision = 0
    /// Apple Pencil Pro: squeeze opens the format menu; how its roll scrolls.
    private(set) var pencil = PencilPrefs()
    @ObservationIgnored private(set) var editorStyles = EditorStyles()

    private static let fontKeys = [("EditorFont", "FontSize", "EditorColor"), ("PreviewFont", "PreviewFontSize", "PreviewColor"),
                                   ("HeadingFont", "HeadingScale", "HeadingColor"), ("CodeFont", "CodeFontSize", "CodeColor")]

    private init() {
        let ud = UserDefaults.standard
        for (k, keys) in Self.fontKeys.enumerated() {
            fonts[k].family = ud.string(forKey: keys.0) ?? ""
            if ud.object(forKey: keys.1) != nil { fonts[k].size = ud.double(forKey: keys.1) }
            let legacyColor = ud.string(forKey: keys.2) ?? ""
            for appearance in TextAppearance.allCases {
                fonts[k][colorFor: appearance] = ud.string(forKey: keys.2 + "." + appearance.rawValue) ?? legacyColor
            }
        }
        theme = Theme(rawValue: ud.integer(forKey: "Theme")) ?? .system
        background = ud.string(forKey: "BackgroundColor") ?? ""
        accent = ud.string(forKey: "AccentColor") ?? ""
        floatingControlsOpacity = ud.object(forKey: "FloatingControlsOpacity") == nil
            ? 1 : Self.clampFloatingControlsOpacity(ud.double(forKey: "FloatingControlsOpacity"))
        languageChoice = ud.object(forKey: "Language") == nil ? -1 : ud.integer(forKey: "Language")
        pencil = PencilPrefs(ud)
        clamp()
        editorStyles = EditorStyles(self)
        applyLanguage()
    }

    // MARK: changing settings

    func setFamily(_ part: TextPart, _ family: String) { change { $0.fonts[part.rawValue].family = family } }
    func setSize(_ part: TextPart, _ size: Double) { change { $0.fonts[part.rawValue].size = size } }
    func setColor(_ part: TextPart, appearance: TextAppearance, _ hex: String) {
        change { $0.fonts[part.rawValue][colorFor: appearance] = hex }
    }
    func setTheme(_ t: Theme) { change { $0.theme = t } }
    func setBackground(_ hex: String) { change { $0.background = hex } }
    func setAccent(_ hex: String) { change { $0.accent = hex } }

    func setFloatingControlsOpacity(_ opacity: Double) {
        floatingControlsOpacity = Self.clampFloatingControlsOpacity(opacity)
        UserDefaults.standard.set(floatingControlsOpacity, forKey: "FloatingControlsOpacity")
    }

    private static func clampFloatingControlsOpacity(_ opacity: Double) -> Double {
        min(max(opacity, floatingControlsOpacityRange.lowerBound), floatingControlsOpacityRange.upperBound)
    }

    /// ⌘= / ⌘-: the editor, preview and code sizes together, as on the Mac.
    func zoom(by step: Double) {
        change {
            for p in [TextPart.editor, .body, .code] { $0.fonts[p.rawValue].size += step }
        }
    }

    func resetZoom() {
        change {
            for p in [TextPart.editor, .body, .code] { $0.fonts[p.rawValue].size = Self.defaultSizes[p.rawValue] }
        }
    }

    func resetAll() {
        change {
            $0.fonts = Self.defaultSizes.map { FontPref(size: $0) }
            $0.theme = .system
            $0.background = ""
            $0.accent = ""
        }
        setFloatingControlsOpacity(1)
        setPencil(PencilPrefs())
        setLanguage(-1)
    }

    /// Handedness also controls the layout, without changing the document styles.
    func setPencil(_ p: PencilPrefs) {
        pencil = p.clamped
        pencil.save(.standard)
    }

    func setLanguage(_ lang: Int) {
        languageChoice = lang
        UserDefaults.standard.set(lang, forKey: "Language")
        applyLanguage()
    }

    private func change(_ body: (AppSettings) -> Void) {
        body(self)
        clamp()
        save()
        editorStyles = EditorStyles(self)
        revision += 1
        applyTheme()
    }

    private func clamp() {
        for k in fonts.indices {
            let r = k == TextPart.heading.rawValue ? Self.headingRange : Self.sizeRange
            fonts[k].size = min(max(fonts[k].size.rounded(), r.lowerBound), r.upperBound)
        }
    }

    private func save() {
        let ud = UserDefaults.standard
        for (k, keys) in Self.fontKeys.enumerated() {
            ud.set(fonts[k].family, forKey: keys.0)
            ud.set(fonts[k].size, forKey: keys.1)
            for appearance in TextAppearance.allCases {
                ud.set(fonts[k][colorFor: appearance], forKey: keys.2 + "." + appearance.rawValue)
            }
        }
        ud.set(theme.rawValue, forKey: "Theme")
        ud.set(background, forKey: "BackgroundColor")
        ud.set(accent, forKey: "AccentColor")
    }

    // MARK: language

    /// The system's language for this app (iPad Settings → MD Editor → Language
    /// changes it). The app never overrides AppleLanguages, so this stays true.
    var systemLanguage: Int {
        Int(i18n_lang_for_code(Locale.preferredLanguages.first ?? "en"))
    }

    private func applyLanguage() {
        let lang = (0..<Int(LANG_COUNT)).contains(languageChoice) ? languageChoice : systemLanguage
        i18n_set(Int32(lang))
        if lang != language { language = lang }
    }

    static func nativeName(_ lang: Int) -> String { String(cString: i18n_native_name(Int32(lang))) }

    // MARK: appearance

    func applyTheme() {
        let style: UIUserInterfaceStyle = theme == .light ? .light : theme == .dark ? .dark : .unspecified
        for case let scene as UIWindowScene in UIApplication.shared.connectedScenes {
            for w in scene.windows where w.overrideUserInterfaceStyle != style { w.overrideUserInterfaceStyle = style }
        }
    }

    var accentUIColor: UIColor? { UIColor(hex: accent) }
    var tint: Color? { accentUIColor.map(Color.init(uiColor:)) }
    var editorBackground: UIColor { UIColor(hex: background) ?? .systemBackground }
    /// preview.css --bg: the chosen background, or its own white / #1e1e1e.
    var previewBackground: UIColor {
        UIColor(hex: background) ?? UIColor { $0.userInterfaceStyle == .dark ? UIColor(hex: "#1e1e1e")! : .white }
    }

    /// The preview's settings as the CSS custom properties preview.css reads
    /// (the Mac app's style_css; the iPad has no see-through background).
    var previewCSS: String {
        func family(_ f: String) -> String {
            f.isEmpty ? "" : "\"" + f.filter { !"\"\\<>;}".contains($0) } + "\", "
        }
        func num(_ v: Double) -> String { String(format: "%g", v) }
        let bodyStack = "-apple-system, BlinkMacSystemFont, \"PingFang SC\", \"Hiragino Sans GB\", \"Helvetica Neue\", sans-serif"
        let body = fonts[TextPart.body.rawValue], head = fonts[TextPart.heading.rawValue], code = fonts[TextPart.code.rawValue]
        var css = ":root{--body-font:\(family(body.family))\(bodyStack);"
        css += "--heading-font:\(family(head.family))\(family(body.family))\(bodyStack);"
        css += "--code-font:\(family(code.family))\"SF Mono\", ui-monospace, Menlo, Consolas, monospace;"
        css += "--body-size:\(num(body.size))px;--code-size:\(num(code.size))px;--heading-scale:\(num(head.size / 100));"
        if !accent.isEmpty { css += "--link:\(accent);" }
        if let c = UIColor(hex: background) {
            var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 0
            c.getRed(&r, green: &g, blue: &b, alpha: &a)
            css += "--bg:\(background);--bg-rgb:\(Int(r * 255)), \(Int(g * 255)), \(Int(b * 255));"
        }
        css += "}"
        for appearance in TextAppearance.allCases {
            var colors = ""
            for (property, font) in [("--fg", body), ("--heading", head), ("--code-fg", code)] {
                let hex = font[colorFor: appearance]
                if UIColor(hex: hex) != nil { colors += "\(property):\(hex);" }
            }
            if !colors.isEmpty {
                css += "@media (prefers-color-scheme: \(appearance.rawValue)){:root{\(colors)}}"
            }
        }
        return css
    }
}

extension UIColor {
    /// "#rrggbb" (sRGB), or nil.
    convenience init?(hex: String) {
        guard hex.count == 7, hex.first == "#", let v = UInt32(hex.dropFirst(), radix: 16) else { return nil }
        self.init(red: CGFloat(v >> 16 & 0xFF) / 255, green: CGFloat(v >> 8 & 0xFF) / 255, blue: CGFloat(v & 0xFF) / 255, alpha: 1)
    }

    var hex: String {
        let srgb = cgColor.converted(to: CGColorSpace(name: CGColorSpace.sRGB)!, intent: .defaultIntent, options: nil)
        let c = srgb?.components ?? [0, 0, 0]
        let rgb = c.count >= 3 ? Array(c.prefix(3)) : [c[0], c[0], c[0]] // grayscale
        return "#" + rgb.map { String(format: "%02x", Int((min(max($0, 0), 1) * 255).rounded())) }.joined()
    }
}

/// Text attributes per highlight kind: the Mac editor's palette, with the
/// user's fonts and colors.
struct EditorStyles {
    var base: [NSAttributedString.Key: Any] = [:]
    var kinds: [[NSAttributedString.Key: Any]] = []

    init() {}

    /// A font of `family` ("" = the system monospaced font).
    static func font(_ family: String, _ size: CGFloat, bold: Bool) -> UIFont {
        if !family.isEmpty {
            var d = UIFontDescriptor(fontAttributes: [.family: family])
            if bold, let b = d.withSymbolicTraits(.traitBold) { d = b }
            let f = UIFont(descriptor: d, size: size)
            if f.familyName == family { return f }
        }
        return .monospacedSystemFont(ofSize: size, weight: bold ? .semibold : .regular)
    }

    @MainActor
    init(_ s: AppSettings) {
        let ed = s.fonts[TextPart.editor.rawValue], code = s.fonts[TextPart.code.rawValue]
        let fs = CGFloat(ed.size)
        let font = Self.font(ed.family, fs, bold: false), bold = Self.font(ed.family, fs, bold: true)
        let ps = NSMutableParagraphStyle()
        ps.lineSpacing = fs * 0.3
        base = [.font: font, .foregroundColor: ed.foreground(fallback: .label), .paragraphStyle: ps]

        let link = s.accentUIColor ?? .systemBlue
        var k = [[NSAttributedString.Key: Any]](repeating: [:], count: Int(HL_COUNT.rawValue))
        func set(_ kind: HlKind, _ attrs: [NSAttributedString.Key: Any]) { k[Int(kind.rawValue)] = attrs }
        set(HL_HEADING, [.font: bold, .foregroundColor: s.fonts[TextPart.heading.rawValue].foreground(fallback: link)])
        set(HL_STRONG, [.font: bold])
        set(HL_EMPH, [.obliqueness: 0.18])
        set(HL_STRIKE, [.strikethroughStyle: NSUnderlineStyle.single.rawValue, .foregroundColor: UIColor.secondaryLabel])
        set(HL_CODE, [.foregroundColor: code.foreground(fallback: .systemPink)])
        set(HL_CODEBLOCK, [.font: Self.font(code.family, CGFloat(code.size), bold: false),
                           .foregroundColor: code.foreground(fallback: .systemTeal)])
        set(HL_LINK, [.foregroundColor: link])
        set(HL_URL, [.foregroundColor: UIColor.secondaryLabel, .underlineStyle: NSUnderlineStyle.single.rawValue])
        set(HL_QUOTE, [.foregroundColor: UIColor.secondaryLabel])
        set(HL_LIST, [.font: bold, .foregroundColor: UIColor.systemOrange])
        set(HL_HR, [.foregroundColor: UIColor.tertiaryLabel])
        set(HL_HTML, [.foregroundColor: UIColor.systemPurple])
        set(HL_TABLE, [.foregroundColor: UIColor.tertiaryLabel])
        set(HL_MATH, [.foregroundColor: UIColor.systemIndigo])
        set(HL_MARKER, [.foregroundColor: UIColor.tertiaryLabel])
        kinds = k
    }
}
