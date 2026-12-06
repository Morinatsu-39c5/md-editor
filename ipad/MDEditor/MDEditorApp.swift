// MDEditorApp.swift — MD Editor for iPad: document browser, outline, editor and live preview.
import SwiftUI

@main
struct MDEditorApp: App {
    /// Handoff from the Mac arrives through its scene delegate (Handoff.swift).
    @UIApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate

    init() {
        // Load the settings (language, theme) before the first window, and give
        // every window the chosen theme, the document browser included.
        _ = AppSettings.shared
        _ = Handoff.shared // reopen the granted folders
        NotificationCenter.default.addObserver(forName: UIScene.didActivateNotification, object: nil, queue: .main) { _ in
            MainActor.assumeIsolated { AppSettings.shared.applyTheme() }
        }
    }

    var body: some Scene {
        DocumentGroup(newDocument: MarkdownDocument()) { file in
            DocumentView(document: file.$document, fileURL: file.fileURL)
        }
        .commands {
            ViewCommands()
            FormatCommands()
            AppCommands()
        }
        // No DocumentGroupLaunchScene, even with only NewDocumentButton: on iPadOS 26
        // its view under an open document re-lays itself out without end (the window
        // goes black and the app is killed). 打开网址… is in the 文件 menu.
    }
}

struct DocumentView: View {
    @Binding var document: MarkdownDocument
    /// Where it is saved (nil for the sample), for Handoff.
    var fileURL: URL?
    /// Where it was downloaded from, for one read from the web (RemoteView).
    var remoteURL: URL?
    /// 存储为… for one read from the web.
    var saveCopy: (() -> Void)?
    /// Closes it where it is not a DocumentGroup document (RemoteView).
    var close: (() -> Void)?
    /// Shown by SampleView rather than from a file.
    var isSample = false
    @SceneStorage("viewMode") private var sceneMode: ViewMode = .split
    @SceneStorage("showOutline") private var sceneOutline = true
    /// One read from the web is shown by UIKit (RemoteOpener), outside any
    /// SwiftUI scene, where SceneStorage drops changes: it keeps its own.
    @State private var ownMode: ViewMode?
    @State private var ownOutline: Bool?
    @Environment(\.horizontalSizeClass) private var sizeClass
    @State private var html = ""
    @State private var sync = SyncController()
    @State private var pencilMenu = PencilMenu()
    @State private var advertiser = HandoffAdvertiser()
    /// Closes the document (back to the browser), for Handoff.
    @Environment(\.dismiss) private var dismiss
    @State private var showSettings = false
    @State private var sample: MarkdownDocument?
    private let settings = AppSettings.shared

    var body: some View {
        HStack(spacing: 0) {
            if showOutline {
                OutlineView(sync: sync)
                    .frame(width: 240)
                    .transition(.move(edge: .leading))
                Rectangle()
                    .fill(Color(uiColor: .separator))
                    .frame(width: 1 / UIScreen.main.scale)
            }
            panes
        }
        .ignoresSafeArea(.container, edges: .bottom)
        .background(PencilInput(menu: pencilMenu))
        .overlay { PencilMenuView(menu: pencilMenu, sync: sync, canEdit: mode != .preview) }
        .toolbar {
            ToolbarItem(placement: .topBarLeading) {
                Button {
                    withAnimation(.easeInOut(duration: 0.2)) { showOutline.toggle() }
                } label: {
                    Label(showOutline ? L("隐藏大纲") : L("显示大纲"), systemImage: "sidebar.left")
                }
            }
            ToolbarItemGroup(placement: .primaryAction) {
                // Not shown in reading mode: on iPadOS 26+ a tap on a disabled bar
                // item falls through to the bar, which scrolls the preview to the top.
                if mode != .preview {
                    FormatToolbarMenu(sync: sync)
                }
                if let saveCopy {
                    Button(action: saveCopy) {
                        Label(L("存储为…"), systemImage: "square.and.arrow.down")
                    }
                }
                if !isSample {
                    Button {
                        showSettings = true
                    } label: {
                        Label(L("首选项…"), systemImage: "gearshape")
                    }
                }
                if sizeClass == .compact {
                    // A narrow window has no room for three segments (they would
                    // go into the overflow menu with the other buttons): one
                    // button showing the current view, with the choice in a menu.
                    Menu {
                        modePicker.pickerStyle(.inline)
                    } label: {
                        Label(L("视图"), systemImage: Self.icon(mode))
                    }
                } else {
                    modePicker.pickerStyle(.segmented)
                }
            }
        }
        .tint(settings.tint)
        .sheet(isPresented: $sync.tableRequest) { InsertTableView(sync: sync) }
        .sheet(isPresented: $showSettings) { SettingsView(openSample: openSample) }
        .fullScreenCover(item: $sample) { SampleView(document: $0) }
        .focusedSceneValue(\.viewMode, modeBinding)
        .focusedSceneValue(\.showOutline, outlineBinding)
        .focusedSceneValue(\.editor, mode == .preview ? nil : sync)
        .focusedSceneValue(\.showSettings, isSample ? nil : $showSettings)
        .focusedSceneValue(\.openSample, isSample ? nil : OpenSampleAction(run: openSample))
        .onAppear {
            sync.mode = mode
            pencilMenu.scroll = { [sync] dy, point in sync.rollScroll(by: dy, at: point) }
            settings.applyTheme() // a new window starts without the override
            render()
            if let url = fileURL ?? remoteURL {
                Handoff.shared.documentAppeared(url, sync: sync) { closeDocument() }
                advertiser.start(url, sync: sync)
            }
        }
        .onDisappear {
            if let url = fileURL ?? remoteURL { Handoff.shared.documentDisappeared(url) }
            advertiser.stop()
        }
        .onChange(of: fileURL) { old, new in // renamed or moved
            if let old { Handoff.shared.documentDisappeared(old) }
            if let new {
                Handoff.shared.documentAppeared(new, sync: sync) { closeDocument() }
                advertiser.start(new, sync: sync)
            } else {
                advertiser.stop()
            }
        }
        .onChange(of: mode) { _, new in sync.modeChanged(to: new) }
        .task(id: document.text) {
            // Coalesce fast typing: re-render once the text has been still briefly.
            try? await Task.sleep(for: .milliseconds(60))
            if !Task.isCancelled { render() }
        }
    }

    private var modePicker: some View {
        Picker(L("视图"), selection: modeBinding) {
            ForEach(ViewMode.allCases, id: \.self) { m in
                Label(Self.title(m), systemImage: Self.icon(m)).tag(m)
            }
        }
    }

    private static func icon(_ m: ViewMode) -> String {
        switch m {
        case .editor: "square.and.pencil"
        case .split: "rectangle.split.2x1"
        case .preview: "eye"
        }
    }

    @MainActor
    private static func title(_ m: ViewMode) -> String {
        switch m {
        case .editor: L("编辑器")
        case .split: L("分栏")
        case .preview: L("预览")
        }
    }

    private func closeDocument() {
        if let close { close() } else { dismiss() }
    }

    /// What relative links and images in the preview resolve against.
    private var previewBase: String {
        (fileURL ?? remoteURL)?.deletingLastPathComponent().absoluteString ?? ""
    }

    private var mode: ViewMode {
        get { ownMode ?? sceneMode }
        nonmutating set { if remoteURL == nil { sceneMode = newValue } else { ownMode = newValue } }
    }

    private var showOutline: Bool {
        get { ownOutline ?? sceneOutline }
        nonmutating set { if remoteURL == nil { sceneOutline = newValue } else { ownOutline = newValue } }
    }

    private var outlineBinding: Binding<Bool> {
        Binding(get: { showOutline }, set: { showOutline = $0 })
    }

    /// The view mode, set through here so the position is held before the panes resize.
    private var modeBinding: Binding<ViewMode> {
        Binding(get: { mode }, set: { new in
            if new != mode { sync.modeWillChange() }
            mode = new
        })
    }

    /// 帮助 → Markdown 语法示例: the sample document in the UI language. SwiftUI
    /// cannot create a document from code on iOS, so it opens over the window,
    /// editable but not saved.
    private func openSample() {
        let names = ["sample", "sample.zh-Hant", "sample.ja", "sample.en"]
        let name = names.indices.contains(settings.language) ? names[settings.language] : "sample"
        guard let url = Bundle.main.url(forResource: name, withExtension: "md") ?? Bundle.main.url(forResource: "sample", withExtension: "md"),
              let text = try? String(contentsOf: url, encoding: .utf8) else { return }
        // after the settings sheet (if open) has gone
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.35) { sample = MarkdownDocument(text: text) }
    }

    private func render() {
        let r = Markdown.render(document.text)
        html = r.html
        sync.setHeadings(r.headings)
    }

    private var panes: some View {
        GeometryReader { geo in
            let w = geo.size.width, half = (w / 2).rounded()
            // Both views stay alive in every mode (the preview keeps its page and
            // scroll position); the hidden one is moved aside, not destroyed.
            ZStack(alignment: .topLeading) {
                EditorView(text: $document.text, sync: sync, hidden: mode == .preview, styles: settings.editorStyles,
                           background: settings.editorBackground, revision: settings.revision)
                    .frame(width: mode == .editor ? w : half)
                    .opacity(mode == .preview ? 0 : 1)
                    .allowsHitTesting(mode != .preview)
                    .accessibilityHidden(mode == .preview)
                PreviewView(html: html, css: settings.previewCSS, sync: sync, hidden: mode == .editor,
                            background: settings.previewBackground, base: previewBase)
                    .frame(width: mode == .preview ? w : w - half)
                    .offset(x: mode == .preview ? 0 : mode == .split ? half : w)
                    .accessibilityHidden(mode == .editor)
                if mode == .split {
                    Rectangle()
                        .fill(Color(uiColor: .separator))
                        .frame(width: 1 / UIScreen.main.scale)
                        .offset(x: half)
                }
            }
            .frame(width: w, height: geo.size.height, alignment: .topLeading)
            .clipped()
        }
    }
}

extension MarkdownDocument: Identifiable {
    var id: String { text }
}

struct SampleView: View {
    @State var document: MarkdownDocument
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            DocumentView(document: $document, isSample: true)
                .navigationTitle(L("Markdown 语法示例"))
                .navigationBarTitleDisplayMode(.inline)
                .toolbar {
                    ToolbarItem(placement: .cancellationAction) {
                        Button(L("完成")) { dismiss() }
                    }
                }
        }
    }
}

// MARK: - menu commands (shown in the iPadOS menu bar and the ⌘ shortcut overlay)

private struct ViewModeKey: FocusedValueKey {
    typealias Value = Binding<ViewMode>
}

private struct ShowOutlineKey: FocusedValueKey {
    typealias Value = Binding<Bool>
}

private struct EditorKey: FocusedValueKey {
    typealias Value = SyncController
}

private struct ShowSettingsKey: FocusedValueKey {
    typealias Value = Binding<Bool>
}

struct OpenSampleAction {
    let run: () -> Void
}

private struct OpenSampleKey: FocusedValueKey {
    typealias Value = OpenSampleAction
}

extension FocusedValues {
    var viewMode: Binding<ViewMode>? {
        get { self[ViewModeKey.self] }
        set { self[ViewModeKey.self] = newValue }
    }

    var showOutline: Binding<Bool>? {
        get { self[ShowOutlineKey.self] }
        set { self[ShowOutlineKey.self] = newValue }
    }

    /// The window's editor, when it is visible.
    var editor: SyncController? {
        get { self[EditorKey.self] }
        set { self[EditorKey.self] = newValue }
    }

    var showSettings: Binding<Bool>? {
        get { self[ShowSettingsKey.self] }
        set { self[ShowSettingsKey.self] = newValue }
    }

    var openSample: OpenSampleAction? {
        get { self[OpenSampleKey.self] }
        set { self[OpenSampleKey.self] = newValue }
    }
}

struct ViewCommands: Commands {
    @FocusedBinding(\.viewMode) private var mode
    @FocusedBinding(\.showOutline) private var showOutline

    var body: some Commands {
        // Into the system View (显示) menu rather than a second menu of the same name.
        CommandGroup(before: .toolbar) {
            Group {
                Button(L("仅编辑器")) { mode = .editor }
                    .keyboardShortcut("1", modifiers: [.command, .option])
                Button(L("分栏")) { mode = .split }
                    .keyboardShortcut("2", modifiers: [.command, .option])
                Button(L("仅预览（阅读模式）")) { mode = .preview }
                    .keyboardShortcut("3", modifiers: [.command, .option])
            }
            .disabled(mode == nil)
            // No ⌃⌘S as on the Mac: iPadOS keeps that for its own Show Sidebar item.
            Button(showOutline == true ? L("隐藏大纲") : L("显示大纲")) {
                withAnimation(.easeInOut(duration: 0.2)) { showOutline?.toggle() }
            }
            .disabled(showOutline == nil)
            Divider()
            // ⌘= / ⌘- / ⌘0: editor, preview and code sizes together, as on the Mac
            Button(L("放大")) { AppSettings.shared.zoom(by: 1) }
                .keyboardShortcut("=")
            Button(L("缩小")) { AppSettings.shared.zoom(by: -1) }
                .keyboardShortcut("-")
            Button(L("实际大小")) { AppSettings.shared.resetZoom() }
                .keyboardShortcut("0")
        }
    }
}

struct FormatCommands: Commands {
    @FocusedValue(\.editor) private var editor

    var body: some Commands {
        // Replaces the system Format menu's font items (whose ⌘B / ⌘I would
        // otherwise apply rich-text styles) with the Markdown commands.
        CommandGroup(replacing: .textFormatting) {
            FormatMenuItems(shortcuts: true, active: editor?.activeFormats ?? []) { a in
                if let editor { a.perform(editor) }
            }
            .disabled(editor == nil)
        }
    }
}

struct AppCommands: Commands {
    @FocusedBinding(\.showSettings) private var showSettings
    @FocusedValue(\.openSample) private var openSample

    var body: some Commands {
        CommandGroup(after: .newItem) {
            // ⌘L as in the Mac app
            Button(L("打开网址…")) { RemoteOpener.prompt() }
                .keyboardShortcut("l")
        }
        CommandGroup(replacing: .appSettings) {
            Button(L("首选项…")) { showSettings = true }
                .keyboardShortcut(",")
                .disabled(showSettings == nil)
        }
        CommandGroup(replacing: .help) {
            Button(L("Markdown 语法示例")) { openSample?.run() }
                .disabled(openSample == nil)
        }
    }
}
