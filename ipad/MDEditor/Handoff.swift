// Handoff.swift — continuing on the iPad a file the Mac app has open (Handoff),
// and offering the iPad's document to the Mac the same way (HandoffAdvertiser).
//
// The Mac app advertises the file in iCloud Drive it is showing, with the
// source line at the top of its window (activity type `local.mdeditor.document`,
// userInfo `path` and `line`; see HandoffPaths). Here the file is found in a
// folder the user has granted (an app may only open files the user chose),
// downloaded if it is only in iCloud, opened as an ordinary document — through
// the window's document browser, after closing the document the window shows
// (it saves as it closes), or by bringing forward the window that already has
// it — and scrolled to that line.
import SwiftUI
import UIKit
import UniformTypeIdentifiers

@MainActor
@Observable
final class Handoff: NSObject {
    static let shared = Handoff()
    static let activityType = "local.mdeditor.document"

    /// Folders the user has granted, by name, for Preferences.
    private(set) var folders: [Folder] = []

    struct Folder: Identifiable {
        let id: String // its path inside iCloud
        let url: URL
        @MainActor var name: String {
            id == "com~apple~CloudDocs" ? L("iCloud 云盘") : url.lastPathComponent
        }
    }

    /// Lines to show, by file path, for documents that are still opening.
    @ObservationIgnored private var pendingLines: [String: Double] = [:]
    /// The open documents' editors and how to close them, by file path.
    @ObservationIgnored private var open: [String: OpenDocument] = [:]
    /// A file waiting for the user to grant its folder.
    @ObservationIgnored private var waiting: (rel: String, line: Double, source: Source, scene: UIWindowScene)?

    /// Where a file to open comes from: the Mac (Handoff) or a link in the preview.
    enum Source { case mac, link }

    /// Open documents and lines to show are found by file path, or by address
    /// for a document read from the web.
    static func key(_ url: URL) -> String {
        url.isFileURL ? url.standardizedFileURL.path : url.absoluteString
    }

    /// Start opening the next document only after any save prompt succeeds.
    typealias CloseForSwitch = (@escaping () -> Void) -> Void

    private struct OpenDocument {
        weak var sync: SyncController?
        let close: CloseForSwitch
        @MainActor var scene: UIWindowScene? { sync?.textView?.window?.windowScene }
    }

    private static let foldersKey = "HandoffFolders"

    private override init() {
        super.init()
        loadFolders()
    }

    // MARK: granted folders

    private func loadFolders() {
        let saved = UserDefaults.standard.array(forKey: Self.foldersKey) as? [Data] ?? []
        var keep: [Data] = []
        folders = saved.compactMap { data in
            var stale = false
            guard let url = try? URL(resolvingBookmarkData: data, bookmarkDataIsStale: &stale),
                  let rel = HandoffPaths.relative(url.path) else { return nil }
            _ = url.startAccessingSecurityScopedResource() // for as long as the app runs
            keep.append(stale ? (try? url.bookmarkData()) ?? data : data)
            return Folder(id: rel, url: url)
        }
        UserDefaults.standard.set(keep, forKey: Self.foldersKey)
    }

    /// A folder the user picked (security-scoped). Returns false if it is not in iCloud.
    @discardableResult
    func addFolder(_ url: URL) -> Bool {
        guard url.startAccessingSecurityScopedResource() || FileManager.default.isReadableFile(atPath: url.path),
              let rel = HandoffPaths.relative(url.path),
              let data = try? url.bookmarkData() else { return false }
        removeFolder(rel)
        folders.append(Folder(id: rel, url: url))
        var saved = UserDefaults.standard.array(forKey: Self.foldersKey) as? [Data] ?? []
        saved.append(data)
        UserDefaults.standard.set(saved, forKey: Self.foldersKey)
        return true
    }

    func removeFolder(_ id: String) {
        guard let i = folders.firstIndex(where: { $0.id == id }) else { return }
        folders[i].url.stopAccessingSecurityScopedResource()
        folders.remove(at: i)
        let saved = UserDefaults.standard.array(forKey: Self.foldersKey) as? [Data] ?? []
        UserDefaults.standard.set(saved.filter { data in
            var stale = false
            let url = try? URL(resolvingBookmarkData: data, bookmarkDataIsStale: &stale)
            return url.flatMap { HandoffPaths.relative($0.path) } != id
        }, forKey: Self.foldersKey)
    }

    // MARK: open documents (DocumentView)

    func documentAppeared(_ url: URL, sync: SyncController, close: @escaping CloseForSwitch) {
        let key = Self.key(url)
        open[key] = OpenDocument(sync: sync, close: close)
        if let line = pendingLines.removeValue(forKey: key) { jump(sync, to: line) }
    }

    func documentDisappeared(_ url: URL) {
        open[Self.key(url)] = nil
    }

    /// The document that opens next at `url` is to show `line`.
    func showLine(_ line: Double, when url: URL) {
        pendingLines[Self.key(url)] = line
    }

    /// If `url` is open in some window: bring that window forward and go to `line`.
    func bringForward(_ url: URL, line: Double?, from scene: UIWindowScene?) -> Bool {
        guard let doc = open[Self.key(url)], let sync = doc.sync, let other = doc.scene else { return false }
        if other !== scene {
            UIApplication.shared.requestSceneSessionActivation(other.session, userActivity: nil, options: nil)
        }
        if let line { sync.jump(toLine: line) }
        return true
    }

    /// After the panes have their sizes and the text its layout.
    private func jump(_ sync: SyncController, to line: Double) {
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.35) { sync.jump(toLine: line) }
    }

    // MARK: receiving

    /// A file in iCloud Drive (`path`), or a file on the web (`url`) the Mac read from there.
    func receive(_ activity: NSUserActivity, in scene: UIWindowScene) {
        guard activity.activityType == Self.activityType, let info = activity.userInfo else { return }
        let line = max(0, (info["line"] as? NSNumber)?.doubleValue ?? 0)
        if let rel = (info["path"] as? String).map(HandoffPaths.normalized), !rel.isEmpty {
            open(rel, line: line, from: .mac, in: scene)
        } else if let s = info["url"] as? String, let url = URL(string: s), RemoteLinks.isWeb(url) {
            RemoteOpener.open(url, line: line, in: scene)
        }
    }

    /// A link in the preview to a Markdown file on this iPad or in iCloud Drive:
    /// open it in place of the document that has the link.
    func openLink(_ link: URL, in scene: UIWindowScene) {
        var parts = URLComponents(url: link, resolvingAgainstBaseURL: false)
        parts?.fragment = nil
        let url = (parts?.url ?? link).standardizedFileURL
        if bringForward(url, line: nil, from: scene) { return }
        if let rel = HandoffPaths.relative(url.resolvingSymlinksInPath().path) {
            open(rel, line: 0, from: .link, in: scene) // in iCloud Drive: through a granted folder
        } else if FileManager.default.isReadableFile(atPath: url.path) {
            openFile(url, line: 0, in: scene) // e.g. in this app's own folder
        } else {
            alert(L("找不到文件“%s”。").replacingOccurrences(of: "%s", with: url.lastPathComponent), in: scene)
        }
    }

    private func open(_ rel: String, line: Double, from source: Source, in scene: UIWindowScene) {
        guard let url = HandoffPaths.resolve(rel, in: folders.map { ($0.id, $0.url) }) else {
            askForFolder(rel, line: line, from: source, in: scene)
            return
        }
        openFile(url, line: line, in: scene)
    }

    /// Opens a file the app may read as a document in `scene`, at `line`.
    private func openFile(_ url: URL, line: Double, in scene: UIWindowScene) {
        if bringForward(url, line: line, from: scene) { return }
        let key = Self.key(url)
        downloaded(url) { [self] ok in
            guard ok else {
                alert(String(format: L("无法打开“%@”：文件不存在，或无法从 iCloud 下载。"), url.lastPathComponent), in: scene)
                return
            }
            let presentFile = { [self] in
                pendingLines[key] = line
                browser(in: scene) { [self] browser in
                    if let browser, let delegate = browser.delegate,
                       delegate.responds(to: #selector(UIDocumentBrowserViewControllerDelegate.documentBrowser(_:didPickDocumentsAt:))) {
                        // as if picked in the browser: DocumentGroup opens it like any document
                        delegate.documentBrowser?(browser, didPickDocumentsAt: [url])
                    } else {
                        pendingLines[key] = nil
                        alert(String(format: L("无法打开“%@”：文件不存在，或无法从 iCloud 下载。"), url.lastPathComponent), in: scene)
                    }
                }
            }
            if let current = open.values.first(where: { $0.scene === scene }) {
                current.close(presentFile)
            } else {
                presentFile()
            }
        }
    }

    /// Downloads the file if only its iCloud placeholder is here; false if it cannot be read.
    private func downloaded(_ url: URL, then done: @escaping @MainActor (Bool) -> Void) {
        try? FileManager.default.startDownloadingUbiquitousItem(at: url)
        DispatchQueue.global(qos: .userInitiated).async {
            var error: NSError?
            var ok = false
            NSFileCoordinator().coordinate(readingItemAt: url, options: [], error: &error) { u in
                ok = FileManager.default.isReadableFile(atPath: u.path)
            }
            let result = ok && error == nil
            DispatchQueue.main.async { done(result) }
        }
    }

    /// The document browser of a window, once it shows one (it appears a moment
    /// after a new window connects); nil when a document is open there.
    private func browser(in scene: UIWindowScene, tries: Int = 0,
                         _ found: @escaping @MainActor (UIDocumentBrowserViewController?) -> Void) {
        func find(_ vc: UIViewController?) -> UIDocumentBrowserViewController? {
            guard let vc else { return nil }
            if let b = vc as? UIDocumentBrowserViewController { return b }
            for c in vc.children { if let b = find(c) { return b } }
            return find(vc.presentedViewController)
        }
        let root = scene.windows.first { $0.isKeyWindow }?.rootViewController ?? scene.windows.first?.rootViewController
        if let b = find(root), b.viewIfLoaded?.window != nil, !b.isBeingPresented { found(b); return }
        if tries >= 40 { found(nil); return }
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.2) { [self] in browser(in: scene, tries: tries + 1, found) }
    }

    // MARK: asking for a folder

    private func askForFolder(_ rel: String, line: Double, from source: Source, in scene: UIWindowScene) {
        let name = (rel as NSString).lastPathComponent
        let a = UIAlertController(
            title: source == .mac ? L("接力打开文件") : nil,
            message: String(format: source == .mac
                ? L("要打开 Mac 上的“%@”，需要允许访问它所在的 iCloud 云盘文件夹。请在接下来的窗口中选择“iCloud 云盘”本身（之后所有文件都能直接接力），或包含这个文件的文件夹。")
                : L("要打开链接的“%@”，需要允许访问它所在的 iCloud 云盘文件夹。请在接下来的窗口中选择“iCloud 云盘”本身，或包含这个文件的文件夹。"), name),
            preferredStyle: .alert)
        a.addAction(UIAlertAction(title: L("取消"), style: .cancel))
        a.addAction(UIAlertAction(title: L("选择文件夹…"), style: .default) { [self] _ in
            waiting = (rel, line, source, scene)
            let picker = UIDocumentPickerViewController(forOpeningContentTypes: [.folder])
            picker.delegate = self
            present(picker, in: scene)
        })
        present(a, in: scene)
    }

    func alert(_ message: String, in scene: UIWindowScene) {
        let a = UIAlertController(title: nil, message: message, preferredStyle: .alert)
        a.addAction(UIAlertAction(title: L("好"), style: .default))
        present(a, in: scene)
    }

    func present(_ vc: UIViewController, in scene: UIWindowScene) {
        var top = scene.windows.first { $0.isKeyWindow }?.rootViewController ?? scene.windows.first?.rootViewController
        while let p = top?.presentedViewController, !p.isBeingDismissed { top = p }
        top?.present(vc, animated: true)
    }
}

extension Handoff: UIDocumentPickerDelegate {
    nonisolated func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
        MainActor.assumeIsolated {
            guard let w = waiting, let url = urls.first else { return }
            waiting = nil
            let name = (w.rel as NSString).lastPathComponent
            guard addFolder(url) else {
                alert(L("所选文件夹不在 iCloud 云盘中。"), in: w.scene)
                return
            }
            guard HandoffPaths.resolve(w.rel, in: folders.map { ($0.id, $0.url) }) != nil else {
                alert(String(format: L("所选文件夹中没有“%@”。"), name), in: w.scene)
                return
            }
            open(w.rel, line: w.line, from: w.source, in: w.scene)
        }
    }

    nonisolated func documentPickerWasCancelled(_ controller: UIDocumentPickerViewController) {
        MainActor.assumeIsolated { waiting = nil }
    }
}

// MARK: - offering the document to the Mac

/// Offers the document a window shows to Handoff while it is in iCloud Drive
/// (its `path` there) or was read from the web (its `url`): the same activity
/// the Mac app offers, so it continues there at the same line.
@MainActor
final class HandoffAdvertiser {
    private var activity: NSUserActivity?
    private var place: (key: String, value: String)?
    private weak var sync: SyncController?
    private var observer: NSObjectProtocol?
    private var pending: DispatchWorkItem?

    /// A document is shown (or its file moved).
    func start(_ url: URL, sync: SyncController) {
        stop()
        if url.isFileURL {
            guard let rel = HandoffPaths.relative(url.resolvingSymlinksInPath().path) else { return }
            place = ("path", rel)
        } else {
            guard RemoteLinks.isWeb(url) else { return }
            place = ("url", url.absoluteString)
        }
        self.sync = sync
        let a = NSUserActivity(activityType: Handoff.activityType)
        a.title = url.isFileURL ? url.lastPathComponent : RemoteLinks.name(url)
        a.isEligibleForHandoff = true
        a.isEligibleForSearch = false
        a.isEligibleForPublicIndexing = false
        a.userInfo = info()
        activity = a
        a.becomeCurrent()
        sync.topLineChanged = { [weak self] in self?.scrolled() }
        // with several windows, the one in front offers its document
        observer = NotificationCenter.default.addObserver(forName: UIScene.didActivateNotification, object: nil, queue: .main) { [weak self] note in
            MainActor.assumeIsolated {
                guard let self, let scene = note.object as? UIScene,
                      scene === self.sync?.textView?.window?.windowScene else { return }
                self.activity?.becomeCurrent()
            }
        }
    }

    func stop() {
        pending?.cancel()
        pending = nil
        if let observer { NotificationCenter.default.removeObserver(observer) }
        observer = nil
        sync?.topLineChanged = nil
        activity?.invalidate()
        activity = nil
    }

    private func info() -> [String: Any] {
        [place?.key ?? "path": place?.value ?? "", "line": NSNumber(value: sync?.topLine ?? 0), "v": NSNumber(value: 1)]
    }

    /// At most twice a second while scrolling.
    private func scrolled() {
        guard activity != nil, pending == nil else { return }
        let work = DispatchWorkItem { [weak self] in
            guard let self, let a = self.activity else { return }
            self.pending = nil
            a.userInfo = self.info()
            a.needsSave = true
        }
        pending = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.5, execute: work)
    }
}

// MARK: - scene delegate

/// Handoff arrives through the scene: when a window is created for it, or
/// into a window that is already open. SwiftUI keeps its own scene handling.
final class AppDelegate: NSObject, UIApplicationDelegate {
    func application(_ app: UIApplication, configurationForConnecting session: UISceneSession,
                     options: UIScene.ConnectionOptions) -> UISceneConfiguration {
        let config = UISceneConfiguration(name: nil, sessionRole: session.role)
        config.delegateClass = SceneDelegate.self
        return config
    }
}

final class SceneDelegate: NSObject, UIWindowSceneDelegate {
    func scene(_ scene: UIScene, willConnectTo session: UISceneSession, options: UIScene.ConnectionOptions) {
        guard let ws = scene as? UIWindowScene else { return }
        for a in options.userActivities { MainActor.assumeIsolated { Handoff.shared.receive(a, in: ws) } }
    }

    func scene(_ scene: UIScene, continue userActivity: NSUserActivity) {
        guard let ws = scene as? UIWindowScene else { return }
        MainActor.assumeIsolated { Handoff.shared.receive(userActivity, in: ws) }
    }
}
