// SettingsView.swift — 首选项: text (fonts, sizes, colors), appearance and
// language, as in the Mac app. Every change applies right away to all windows.
import SwiftUI
import UIKit

struct SettingsView: View {
    var openSample: () -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var fontPickerFor: TextPart?
    @State private var addingFolder = false
    @State private var folderError: String?
    private let settings = AppSettings.shared

    var body: some View {
        NavigationStack {
            Form {
                ForEach(TextPart.allCases, id: \.self) { part in
                    Section(title(part)) {
                        fontRow(part)
                        sizeRow(part)
                        ForEach(TextAppearance.allCases, id: \.self) { appearance in
                            let label = L(appearance == .light ? "浅色模式文字颜色" : "深色模式文字颜色")
                            let traits = UITraitCollection(userInterfaceStyle: appearance.interfaceStyle)
                            colorRow(label, hex: settings.fonts[part.rawValue][colorFor: appearance],
                                     standard: defaultColor(part).resolvedColor(with: traits)) {
                                settings.setColor(part, appearance: appearance, $0)
                            }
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
                    VStack(alignment: .leading, spacing: 4) {
                        LabeledContent(L("悬浮按钮不透明度"),
                                       value: settings.floatingControlsOpacity.formatted(.percent.precision(.fractionLength(0))))
                        Slider(value: Binding(get: { settings.floatingControlsOpacity }, set: { settings.setFloatingControlsOpacity($0) }),
                               in: AppSettings.floatingControlsOpacityRange, step: 0.05)
                            .accessibilityLabel(L("悬浮按钮不透明度"))
                    }
                    Picker(L("惯用手"), selection: Binding(get: { settings.pencil.hand }, set: { hand in
                        var pencil = settings.pencil
                        pencil.hand = hand
                        settings.setPencil(pencil)
                    })) {
                        Text(L("自动")).tag(Handedness.auto.rawValue)
                        Text(L("右手")).tag(Handedness.right.rawValue)
                        Text(L("左手")).tag(Handedness.left.rawValue)
                    }
                } header: {
                    Text(L("外观"))
                } footer: {
                    Text(L("强调色用于链接、编辑器中的标题和侧边栏的当前项。"))
                    Text(L("悬浮按钮在惯用手一侧，大纲在对侧。"))
                }

                pencilSection
                handoffSection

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

    /// Apple Pencil Pro: the squeeze menu and how rolling scrolls while it is open.
    private var pencilSection: some View {
        let p = settings.pencil
        func set(_ change: @escaping (inout PencilPrefs) -> Void) {
            var q = settings.pencil
            change(&q)
            settings.setPencil(q)
        }
        return Section {
            Toggle(L("捏合笔身打开格式菜单"), isOn: Binding(get: { p.menu }, set: { v in set { $0.menu = v } }))
            VStack(alignment: .leading, spacing: 4) {
                LabeledContent(L("转动滚动速度"),
                               value: p.speed.formatted(.number.precision(.fractionLength(0...2))) + "×")
                Slider(value: Binding(get: { p.speed }, set: { v in set { $0.speed = v } }),
                       in: PencilPrefs.speedRange, step: 0.25)
            }
            .disabled(!p.menu)
            Picker(L("消抖"), selection: Binding(get: { p.smoothing }, set: { v in set { $0.smoothing = v } })) {
                Text(L("关")).tag(0)
                Text(L("弱")).tag(1)
                Text(L("中")).tag(2)
                Text(L("强")).tag(3)
            }
            .disabled(!p.menu)
            Toggle(L("反转滚动方向"), isOn: Binding(get: { p.reversed }, set: { v in set { $0.reversed = v } }))
                .disabled(!p.menu)
            Toggle(L("转动时震动反馈"), isOn: Binding(get: { p.haptics }, set: { v in set { $0.haptics = v } }))
                .disabled(!p.menu)
        } header: {
            Text(verbatim: "Apple Pencil")
        } footer: {
            Text(L("需要 Apple Pencil Pro。菜单出现在笔尖上方、握笔手的另一侧（右手在左上方，左手在右上方）；“自动”按笔身倾斜的方向判断。菜单打开时转动笔身可滚动笔下的内容，每滚动一段距离笔身震动一下；消抖越强，越不受手的轻微晃动影响，但跟手会稍慢。"))
        }
    }

    /// Handoff from the Mac: the iCloud Drive folders this app may open files in.
    private var handoffSection: some View {
        let handoff = Handoff.shared
        return Section {
            ForEach(handoff.folders) { f in
                Label(f.name, systemImage: f.id == "com~apple~CloudDocs" ? "icloud" : "folder")
            }
            .onDelete { idx in idx.map { handoff.folders[$0].id }.forEach(handoff.removeFolder) }
            Button(L("添加文件夹…")) { addingFolder = true }
        } header: {
            Text(L("连续互通"))
        } footer: {
            Text(L("在 Mac 版中打开 iCloud 云盘里的文件时，iPad 的程序坞会出现接力图标，点它即可在这里打开同一文件并停在同一位置。iPad 只能打开你授权过的文件夹中的文件；授权“iCloud 云盘”本身即可覆盖其中所有文件，向左轻扫可移除。两台设备需登录同一 Apple ID，并在设置中开启“接力”。"))
        }
        .fileImporter(isPresented: $addingFolder, allowedContentTypes: [.folder]) { result in
            if case .success(let url) = result, !handoff.addFolder(url) {
                folderError = L("所选文件夹不在 iCloud 云盘中。")
            }
        }
        .alert(folderError ?? "", isPresented: Binding(get: { folderError != nil }, set: { if !$0 { folderError = nil } })) {
            Button(L("好")) {}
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
