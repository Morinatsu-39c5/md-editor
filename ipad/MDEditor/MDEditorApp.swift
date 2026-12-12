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
            LocalDocumentView(document: file.$document, fileURL: file.fileURL)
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

private struct LocalDocumentView: View {
    @Binding var document: MarkdownDocument
    var fileURL: URL?
    @Environment(\.dismiss) private var dismiss
    var body: some View {
        DocumentView(document: $document, fileURL: fileURL, close: { dismiss() })
            .background(LocalDocumentChrome().allowsHitTesting(false))
    }
}

/// Hide DocumentGroup's hosting navigation bar during the document's own
/// presentation. Restore it after returning to the browser.
private struct LocalDocumentChrome: UIViewControllerRepresentable {
    func makeUIViewController(context: Context) -> Controller { Controller() }
    func updateUIViewController(_ controller: Controller, context: Context) {}

    final class Controller: UIViewController {
        private weak var hiddenBarOwner: UINavigationController?

        override func loadView() {
            view = UIView()
            view.isUserInteractionEnabled = false
        }

        override func willMove(toParent parent: UIViewController?) {
            super.willMove(toParent: parent)
            if let parent { hideBar(in: parent) }
        }

        override func viewWillAppear(_ animated: Bool) {
            super.viewWillAppear(animated)
            if let parent { hideBar(in: parent) }
        }

        override func viewDidLayoutSubviews() {
            super.viewDidLayoutSubviews()
            if let parent, view.window != nil { hideBar(in: parent) }
        }

        override func viewDidDisappear(_ animated: Bool) {
            super.viewDidDisappear(animated)
            // A sheet or a full-screen sample can cover the document without popping it.
            if parent?.isMovingFromParent == true || parent?.isBeingDismissed == true || view.window == nil {
                restoreBar()
            }
        }

        override func didMove(toParent parent: UIViewController?) {
            super.didMove(toParent: parent)
            if parent == nil { restoreBar() }
        }

        private func hideBar(in parent: UIViewController) {
            guard let navigation = (parent as? UINavigationController) ?? parent.navigationController,
                  !navigation.isNavigationBarHidden else { return }
            hiddenBarOwner = navigation
            navigation.setNavigationBarHidden(true, animated: false)
            navigation.setNeedsStatusBarAppearanceUpdate()
        }

        private func restoreBar() {
            hiddenBarOwner?.setNavigationBarHidden(false, animated: false)
            hiddenBarOwner = nil
        }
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
    /// Dismisses this presentation, returning to the browser or previous document.
    var close: () -> Void
    var closeForHandoff: Handoff.CloseForSwitch?
    /// Shown by SampleView rather than from a file.
    var isSample = false
    @State private var mode: ViewMode = .preview
    @SceneStorage("showOutline") private var sceneOutline = true
    /// Web documents are presented outside the SwiftUI scene.
    @State private var ownOutline: Bool?
    @State private var html = ""
    @State private var sync = SyncController()
    @State private var pencilMenu = PencilMenu()
    @State private var advertiser = HandoffAdvertiser()
    @State private var showSettings = false
    @State private var sample: MarkdownDocument?
    private let settings = AppSettings.shared
    private static let controlClearance: CGFloat = 44

    private var acceptsDocumentGestures: Bool { !showSettings && sample == nil && !sync.tableRequest }

    var body: some View {
        interactiveDocument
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
                Handoff.shared.documentAppeared(url, sync: sync, close: closeForHandoff ?? { next in close(); next() })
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
                Handoff.shared.documentAppeared(new, sync: sync, close: { next in close(); next() })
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

    private var interactiveDocument: some View {
        documentLayout
            .toolbar(.hidden, for: .navigationBar)
            .toolbarBackground(.hidden, for: .navigationBar)
            .statusBarHidden(true)
            .persistentSystemOverlays(.hidden)
            .overlay { PencilMenuView(menu: pencilMenu, sync: sync, canEdit: mode != .preview) }
            .modifier(PencilInput(menu: pencilMenu, enabled: acceptsDocumentGestures))
            .gesture(DocumentBackGesture(enabled: acceptsDocumentGestures, close: close))
            .tint(settings.tint)
    }

    private var documentLayout: some View {
        let rightHanded = pencilMenu.interfaceRightHanded
        return HStack(spacing: 0) {
            if showOutline && rightHanded { outline(at: .leading) }
            panes
            if showOutline && !rightHanded { outline(at: .trailing) }
        }
        .background {
            Color(uiColor: mode == .preview ? settings.previewBackground : settings.editorBackground)
                .ignoresSafeArea(.container, edges: [.top, .bottom])
        }
        .ignoresSafeArea(.container, edges: .bottom)
        .overlay(alignment: .topLeading) {
            if !rightHanded { floatingControls(at: .leading) }
        }
        .overlay(alignment: .topTrailing) {
            if rightHanded { floatingControls(at: .trailing) }
        }
        .animation(.easeInOut(duration: 0.26), value: rightHanded)
    }

    private var floatingControls: some View {
        VStack(spacing: 0) {
            if !isSample {
                Button { showSettings = true } label: { floatingIcon("gearshape") }
                    .accessibilityLabel(L("首选项…"))
            }
            Menu {
                Picker(L("视图"), selection: modeBinding) {
                    ForEach(ViewMode.allCases, id: \.self) { option in
                        Label(Self.title(option), systemImage: Self.icon(option)).tag(option)
                    }
                }
                .pickerStyle(.inline)
            } label: {
                floatingIcon(Self.icon(mode), selected: true)
            }
            .menuOrder(.fixed)
            .accessibilityLabel(L("视图"))
            .accessibilityValue(Self.title(mode))

            Menu {
                Button {
                    withAnimation(.easeInOut(duration: 0.2)) { showOutline.toggle() }
                } label: {
                    Label(showOutline ? L("隐藏大纲") : L("显示大纲"), systemImage: "sidebar.left")
                }
                if mode != .preview {
                    Menu {
                        FormatMenuItems(shortcuts: false, active: sync.activeFormats) { $0.perform(sync) }
                    } label: {
                        Label(L("格式"), systemImage: "bold.italic.underline")
                    }
                }
                if let saveCopy {
                    Button(action: saveCopy) {
                        Label(L("存储为…"), systemImage: "square.and.arrow.down")
                    }
                }
            } label: {
                floatingIcon("ellipsis")
            }
            .accessibilityLabel(L("更多操作"))
            Button(action: close) {
                floatingIcon(isSample || remoteURL != nil ? "xmark" : "chevron.left")
            }
            .accessibilityLabel(isSample || remoteURL != nil ? L("完成") : L("关闭"))
        }
        .buttonStyle(.plain)
        .fixedSize()
        .background {
            Capsule()
                .fill(.regularMaterial)
                .frame(width: 36)
                .shadow(color: .black.opacity(0.14), radius: 4, y: 2)
        }
    }

    private func floatingControls(at edge: Edge) -> some View {
        floatingControls
            .opacity(settings.floatingControlsOpacity)
            .padding(6)
            .transition(.move(edge: edge))
    }

    private func floatingIcon(_ symbol: String, selected: Bool = false) -> some View {
        Image(systemName: symbol)
            .font(.system(size: 15, weight: .medium))
            .foregroundStyle(selected ? Color.accentColor : .primary)
            .frame(width: 30, height: 30)
            .background(selected ? Color.accentColor.opacity(0.16) : .clear, in: Circle())
            .frame(width: 44, height: 44)
            .contentShape(Rectangle())
    }

    private func outline(at edge: Edge) -> some View {
        OutlineView(sync: sync)
            .frame(width: 240)
            .background(Color(uiColor: .secondarySystemBackground))
            .overlay(alignment: edge == .leading ? .trailing : .leading) {
                Rectangle()
                    .fill(Color(uiColor: .separator))
                    .frame(width: 1 / UIScreen.main.scale)
            }
            .transition(.move(edge: edge))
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
        case .editor: L("仅编辑器")
        case .split: L("分栏")
        case .preview: L("仅预览（阅读模式）")
        }
    }

    /// What relative links and images in the preview resolve against.
    private var previewBase: String {
        (fileURL ?? remoteURL)?.deletingLastPathComponent().absoluteString ?? ""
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

    private var editorControlEdge: HorizontalEdge? {
        guard mode != .preview else { return nil }
        if !pencilMenu.interfaceRightHanded { return .leading }
        return mode == .editor ? .trailing : nil
    }

    private var panes: some View {
        GeometryReader { geo in
            let w = geo.size.width, half = (w / 2).rounded()
            // Both views stay alive in every mode (the preview keeps its page and
            // scroll position); the hidden one is moved aside, not destroyed.
            ZStack(alignment: .topLeading) {
                EditorView(text: $document.text, sync: sync, hidden: mode == .preview,
                           controlEdge: editorControlEdge, controlClearance: Self.controlClearance,
                           styles: settings.editorStyles,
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

private struct DocumentBackGesture: UIGestureRecognizerRepresentable {
    let enabled: Bool
    let close: () -> Void

    func makeCoordinator(converter: CoordinateSpaceConverter) -> Coordinator { Coordinator() }

    func makeUIGestureRecognizer(context: Context) -> UIScreenEdgePanGestureRecognizer {
        let recognizer = UIScreenEdgePanGestureRecognizer()
        recognizer.edges = .left
        recognizer.maximumNumberOfTouches = 1
        recognizer.allowedTouchTypes = [NSNumber(value: UITouch.TouchType.direct.rawValue)]
        recognizer.delegate = context.coordinator
        return recognizer
    }

    func updateUIGestureRecognizer(_ recognizer: UIScreenEdgePanGestureRecognizer, context: Context) {
        recognizer.isEnabled = enabled
    }

    func handleUIGestureRecognizerAction(_ recognizer: UIScreenEdgePanGestureRecognizer, context: Context) {
        guard recognizer.state == .ended else { return }
        let offset = recognizer.translation(in: recognizer.view)
        if offset.x >= 56 && offset.x > abs(offset.y) { close() }
    }

    final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        func gestureRecognizerShouldBegin(_ gestureRecognizer: UIGestureRecognizer) -> Bool {
            guard let pan = gestureRecognizer as? UIScreenEdgePanGestureRecognizer else { return false }
            let velocity = pan.velocity(in: pan.view)
            return velocity.x > abs(velocity.y)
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
        DocumentView(document: $document, close: { dismiss() }, isSample: true)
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
