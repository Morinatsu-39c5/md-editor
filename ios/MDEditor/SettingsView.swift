// SettingsView.swift — 首选项: text (fonts, sizes, colors), appearance and
// language, as in the Mac app. Every change applies right away to all windows.
import SwiftUI
import UIKit

struct SettingsView: View {
    var openSample: () -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var fontPickerFor: TextPart?
    private let settings = AppSettings.shared

    var body: some View {
        NavigationStack {
            Form {
                ForEach(TextPart.allCases, id: \.self) { part in
                    Section(title(part)) {
                        fontRow(part)
                        sizeRow(part)
                        colorRow(L("颜色"), hex: settings.fonts[part.rawValue].color, standard: defaultColor(part)) {
                            settings.setColor(part, $0)
                        }
                    }
                }
                Section {
                } footer: {
                    Text(L("代码块的字体和颜色在编辑器和预览中都会使用；标题的字体和大小用于预览，颜色也用于编辑器。"))
                }

                Section {
                    Picker(L("主题"), selection: Binding(get: { settings.theme }, set: { settings.setTheme($0) })) {
                        Text(L("跟随系统")).tag(Theme.system)
                        Text(L("浅色")).tag(Theme.light)
                        Text(L("深色")).tag(Theme.dark)
                    }
                    colorRow(L("背景颜色"), hex: settings.background, standard: .systemBackground) { settings.setBackground($0) }
                    colorRow(L("强调色"), hex: settings.accent, standard: .systemBlue) { settings.setAccent($0) }
                } header: {
                    Text(L("外观"))
                } footer: {
                    Text(L("强调色用于链接、编辑器中的标题和侧边栏的当前项。"))
                }

                Section {
                    Picker(L("语言"), selection: Binding(get: { settings.languageChoice }, set: { settings.setLanguage($0) })) {
                        Text(L("跟随系统（%s）").replacingOccurrences(of: "%s", with: AppSettings.nativeName(settings.systemLanguage)))
                            .tag(-1)
                        ForEach(0..<Int(LANG_COUNT), id: \.self) { Text(AppSettings.nativeName($0)).tag($0) }
                    }
                } header: {
                    Text(L("语言"))
                } footer: {
                    Text(L("系统提供的文字（如文稿浏览器）跟随 iPad“设置”中本 App 的语言。"))
                }

                Section {
                    Button(L("Markdown 语法示例")) {
                        dismiss()
                        openSample()
                    }
                    Button(L("恢复默认"), role: .destructive) { settings.resetAll() }
                }
            }
            .navigationTitle(L("首选项…").replacingOccurrences(of: "…", with: ""))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button(L("完成")) { dismiss() }
                }
            }
            .sheet(item: $fontPickerFor) { part in
                FontPicker { family in
                    settings.setFamily(part, family)
                    fontPickerFor = nil
                }
            }
        }
    }

    private func title(_ part: TextPart) -> String {
        switch part {
        case .editor: L("编辑器")
        case .body: L("预览正文")
        case .heading: L("标题")
        case .code: L("代码块")
        }
    }

    private func defaultFontName(_ part: TextPart) -> String {
        switch part {
        case .editor, .code: L("默认（系统等宽字体）")
        case .body: L("默认（系统字体）")
        case .heading: L("默认（与正文相同）")
        }
    }

    /// What each color is when it is not set (shown in the color well).
    private func defaultColor(_ part: TextPart) -> UIColor {
        switch part {
        case .editor, .body: .label
        case .heading: settings.accentUIColor ?? .systemBlue // editor headings
        case .code: .systemPink
        }
    }

    private func fontRow(_ part: TextPart) -> some View {
        let family = settings.fonts[part.rawValue].family
        return Menu {
            Button(defaultFontName(part)) { settings.setFamily(part, "") }
            Button(L("其他字体")) { fontPickerFor = part }
        } label: {
            LabeledContent(L("字体"), value: family.isEmpty ? defaultFontName(part) : family)
        }
        .foregroundStyle(.primary)
    }

    private func sizeRow(_ part: TextPart) -> some View {
        let heading = part == .heading
        let range = heading ? AppSettings.headingRange : AppSettings.sizeRange
        let size = settings.fonts[part.rawValue].size
        return Stepper(value: Binding(get: { size }, set: { settings.setSize(part, $0) }), in: range, step: heading ? 10 : 1) {
            LabeledContent(L("字号"), value: heading ? "\(Int(size))%" : "\(Int(size)) pt")
        }
    }

    /// A color well, with a button back to the default color once one is set.
    private func colorRow(_ label: String, hex: String, standard: UIColor, set: @escaping (String) -> Void) -> some View {
        HStack {
            ColorPicker(label, selection: Binding(get: { Color(uiColor: UIColor(hex: hex) ?? standard) },
                                                  set: { set(UIColor($0).hex) }),
                        supportsOpacity: false)
            if !hex.isEmpty {
                Button(L("使用默认颜色")) { set("") }
                    .buttonStyle(.borderless)
                    .font(.footnote)
            } else {
                Text(L("默认")).font(.footnote).foregroundStyle(.secondary)
            }
        }
    }
}

extension TextPart: Identifiable {
    var id: Int { rawValue }
}

/// The system font picker, by family.
struct FontPicker: UIViewControllerRepresentable {
    var picked: (String) -> Void

    func makeCoordinator() -> Coordinator { Coordinator(picked: picked) }

    func makeUIViewController(context: Context) -> UIFontPickerViewController {
        let config = UIFontPickerViewController.Configuration()
        config.includeFaces = false
        let vc = UIFontPickerViewController(configuration: config)
        vc.delegate = context.coordinator
        return vc
    }

    func updateUIViewController(_ vc: UIFontPickerViewController, context: Context) {}

    final class Coordinator: NSObject, UIFontPickerViewControllerDelegate {
        let picked: (String) -> Void
        init(picked: @escaping (String) -> Void) { self.picked = picked }

        func fontPickerViewControllerDidPickFont(_ vc: UIFontPickerViewController) {
            if let family = vc.selectedFontDescriptor?.object(forKey: .family) as? String { picked(family) }
        }
    }
}
