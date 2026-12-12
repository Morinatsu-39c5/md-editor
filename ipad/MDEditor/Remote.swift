// Remote.swift — Markdown files read from the web (打开网址…, a link to a .md
// file in the preview, or Handoff from the Mac). The file opens over the
// window like the syntax sample: editable, not saved, with 存储为… to keep a
// copy in Files. Relative images and links resolve on the web, and the window
// offers the address to Handoff so the Mac can read it at the same place.
import SwiftUI
import UIKit

@MainActor
enum RemoteOpener {
    /// The window in front (the menu command and the launch screen act on it).
    static var activeScene: UIWindowScene? {
        let scenes = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
        return scenes.first { $0.activationState == .foregroundActive } ?? scenes.first
    }

    /// 文件 → 打开网址… : ask for the address.
    static func prompt(in scene: UIWindowScene? = nil, initial: String = "https://") {
        guard let scene = scene ?? activeScene else { return }
        let a = UIAlertController(title: L("打开网址"),
                                  message: L("输入 Markdown 文件的网址。GitHub 和 GitLab 的文件页面会自动换成原始文件。"),
                                  preferredStyle: .alert)
        a.addTextField { f in
            f.text = initial
            f.keyboardType = .URL
            f.autocapitalizationType = .none
            f.autocorrectionType = .no
            f.clearButtonMode = .whileEditing
        }
        a.addAction(UIAlertAction(title: L("取消"), style: .cancel))
        let open = UIAlertAction(title: L("打开"), style: .default) { [weak a] _ in
            let text = a?.textFields?.first?.text ?? ""
            guard let url = RemoteLinks.parse(text) else {
                let bad = UIAlertController(title: L("网址无效。"), message: L("请输入以 http:// 或 https:// 开头的网址。"),
                                            preferredStyle: .alert)
                bad.addAction(UIAlertAction(title: L("好"), style: .default) { _ in prompt(in: scene, initial: text) })
                Handoff.shared.present(bad, in: scene)
                return
            }
            self.open(url, in: scene)
        }
        a.addAction(open)
        a.preferredAction = open
        Handoff.shared.present(a, in: scene)
    }

    /// Downloads `url` and shows it over `scene`, scrolled to `line`; if it is
    /// already shown somewhere, brings that forward instead.
    static func open(_ url: URL, line: Double = 0, in scene: UIWindowScene? = nil) {
        let scene = scene ?? activeScene
        let url = RemoteLinks.raw(url)
        if Handoff.shared.bringForward(url, line: line, from: scene) { return }
        guard let scene else { return }
        Handoff.shared.showLine(line, when: url)
        let vc = UIHostingController(rootView: RemoteView(url: url))
        vc.modalPresentationStyle = .fullScreen
        Handoff.shared.present(vc, in: scene)
    }
}

extension RemoteOpener {
    /// A link clicked in the preview: a Markdown file is read here (from the
    /// web, or the file on this iPad / in iCloud Drive); other web and mail
    /// links go to their apps.
    static func follow(_ url: URL, from view: UIView) {
        let scene = view.window?.windowScene
        switch url.scheme?.lowercased() ?? "" {
        case "http", "https":
            if RemoteLinks.isMarkdown(url.path) {
                open(url, in: scene)
            } else {
                UIApplication.shared.open(url)
            }
        case "mailto":
            UIApplication.shared.open(url)
        case "file":
            if RemoteLinks.isMarkdown(url.path), let scene { Handoff.shared.openLink(url, in: scene) }
        default:
            break
        }
    }
}

/// A Markdown file from the web, downloaded and shown like a document.
struct RemoteView: View {
    let url: URL
    @Environment(\.dismiss) private var dismiss

    @State private var document = MarkdownDocument()
    @State private var state = Load.loading
    @State private var savedText = ""
    @State private var exportCopy: MarkdownDocument?
    @State private var saving = false
    @State private var confirmClose = false
    @State private var afterClose: (() -> Void)?
    @State private var saveError: String?

    private enum Load: Equatable {
        case loading, loaded, failed(String)
    }

    static let maxSize = 20 << 20 // the Mac app's REMOTE_MAX

    var body: some View {
        NavigationStack {
            content
                .navigationTitle(RemoteLinks.name(url))
                .navigationBarTitleDisplayMode(.inline)
                .toolbar {
                    ToolbarItem(placement: .cancellationAction) {
                        Button(L("完成")) { requestClose() }
                    }
                }
                .toolbar(state == .loaded ? .hidden : .automatic, for: .navigationBar)
        }
        .alert(L("是否要存储对“%s”所做的更改？").replacingOccurrences(of: "%s", with: RemoteLinks.name(url)),
               isPresented: $confirmClose) {
            Button(L("存储为…")) { save() }
            Button(L("不存储"), role: .destructive) { finishClose() }
            Button(L("取消"), role: .cancel) { afterClose = nil }
        } message: {
            Text(L("如果不存储，你的更改将会丢失。"))
        }
        .fileExporter(isPresented: $saving, document: exportCopy, contentTypes: [.markdown],
                      defaultFilename: (RemoteLinks.name(url) as NSString).deletingPathExtension) { result in
            defer { exportCopy = nil }
            switch result {
            case .success:
                guard let exportCopy else { afterClose = nil; return }
                savedText = exportCopy.text
                if afterClose != nil && document.text.utf8.elementsEqual(savedText.utf8) { finishClose() }
                else { afterClose = nil }
            case .failure(let error):
                afterClose = nil
                saveError = error.localizedDescription
            }
        } onCancellation: {
            afterClose = nil
            exportCopy = nil
        }
        .alert(L("无法存储文稿。"), isPresented: Binding(get: { saveError != nil }, set: { if !$0 { saveError = nil } })) {
            Button(L("好"), role: .cancel) {}
        } message: {
            Text(saveError ?? "")
        }
        .task { await load() }
    }

    private func requestClose(then next: @escaping () -> Void = {}) {
        guard exportCopy == nil, !confirmClose else { return }
        afterClose = next
        if document.text.utf8.elementsEqual(savedText.utf8) { finishClose() }
        else { confirmClose = true }
    }

    private func finishClose() {
        let next = afterClose
        afterClose = nil
        dismiss()
        next?()
    }

    private func save() {
        exportCopy = document
        saving = true
    }

    @ViewBuilder
    private var content: some View {
        switch state {
        case .loading:
            ProgressView(L("正在下载…"))
                .frame(maxWidth: .infinity, maxHeight: .infinity)
        case .failed(let why):
            ContentUnavailableView {
                Label(L("无法下载“%s”。").replacingOccurrences(of: "%s", with: RemoteLinks.name(url)),
                      systemImage: "exclamationmark.icloud")
            } description: {
                Text(why)
            } actions: {
                Button(L("好")) { dismiss() }
            }
        case .loaded:
            DocumentView(document: $document, remoteURL: url, saveCopy: save,
                         close: { requestClose() }, closeForHandoff: requestClose)
        }
    }

    private func load() async {
        guard state == .loading else { return }
        let request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 30)
        do {
            let (data, response) = try await URLSession.shared.data(for: request)
            if let http = response as? HTTPURLResponse, http.statusCode >= 400 {
                state = .failed(String(format: L("服务器返回了错误 %ld。"), http.statusCode))
            } else if data.count > Self.maxSize {
                state = .failed(L("文件太大（超过 20 MB）。"))
            } else if data.prefix(8192).contains(0) {
                state = .failed(L("这不是文本文件。"))
            } else if let text = try? MarkdownDocument.decode(data) {
                document = MarkdownDocument(text: text)
                savedText = text
                state = .loaded
            } else {
                state = .failed(L("这不是文本文件。"))
            }
        } catch {
            state = .failed(error.localizedDescription)
        }
    }
}
