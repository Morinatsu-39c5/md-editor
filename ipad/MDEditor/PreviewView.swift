// PreviewView.swift — live preview in WKWebView, using the Mac app's preview.css / preview.js.
import SwiftUI
import WebKit

struct PreviewView: UIViewRepresentable {
    let html: String
    /// AppSettings.previewCSS: fonts, sizes and colors.
    let css: String
    let sync: SyncController
    /// Editor-only mode: kept alive off screen.
    let hidden: Bool
    /// The page's background (preview.css --bg), for whatever WebKit has not painted yet.
    let background: UIColor
    /// What relative links (and images) resolve against: the document's folder or address.
    var base: String = ""

    func makeCoordinator() -> Coordinator { Coordinator(sync: sync) }

    func makeUIView(context: Context) -> PreviewHost {
        let config = WKWebViewConfiguration()
        config.userContentController.add(WeakMessageHandler(context.coordinator), name: "md")
        config.dataDetectorTypes = []
        let web = WKWebView(frame: .zero, configuration: config)
        web.navigationDelegate = context.coordinator
        web.allowsLinkPreview = false
        web.isOpaque = false
        sync.webView = web
        web.addGestureRecognizer(PaneTouchRecognizer { [weak sync] in sync?.paneTouched(.preview) })
        web.loadHTMLString(Self.shell, baseURL: nil)
        context.coordinator.pending = (html, css, base)
        let host = PreviewHost(web: web)
        host.onResize = { [weak sync] in sync?.previewDidResize() }
        return host
    }

    func updateUIView(_ host: PreviewHost, context: Context) {
        // only the shown panes answer a tap on the status bar
        host.web.scrollView.scrollsToTop = !hidden
        host.setBackground(background)
        context.coordinator.show(html, css: css, base: base, in: host.web)
    }

    static func dismantleUIView(_ host: PreviewHost, coordinator: Coordinator) {
        host.web.configuration.userContentController.removeScriptMessageHandler(forName: "md")
    }

    /// The preview page: the shared CSS and JS around an empty article that
    /// mdUpdate() fills.
    static let shell: String = {
        func resource(_ name: String, _ ext: String) -> String {
            guard let url = Bundle.main.url(forResource: name, withExtension: ext),
                  let s = try? String(contentsOf: url, encoding: .utf8) else { return "" }
            return s
        }
        return """
        <!DOCTYPE html><html><head><meta charset="utf-8">
        <meta name="viewport" content="width=device-width, initial-scale=1">
        <base id="base" href="">
        <style>\(resource("preview", "css"))
        html { -webkit-text-size-adjust: 100%; }</style>
        <style id="fonts"></style>
        <script>\(resource("preview", "js"))</script>
        </head><body><article id="content" class="markdown-body"></article></body></html>
        """
    }()

    @MainActor
    final class Coordinator: NSObject, WKNavigationDelegate, WKScriptMessageHandler {
        let sync: SyncController
        var loaded = false
        var pending: (html: String, css: String, base: String)?
        private var shown: (html: String, base: String)?
        private var shownCSS: String?

        init(sync: SyncController) { self.sync = sync }

        func show(_ html: String, css: String, base: String, in web: WKWebView) {
            guard loaded else { pending = (html, css, base); return }
            if css != shownCSS {
                shownCSS = css
                web.evaluateJavaScript("mdSetFonts(\(jsString(css)))") // keeps the same line at the top
            }
            guard shown?.html != html || shown?.base != base else { return }
            shown = (html, base)
            web.evaluateJavaScript("mdUpdate(\(jsString(html)), \(jsString(base)))")
            sync.previewUpdated()
        }

        func webView(_ web: WKWebView, didFinish navigation: WKNavigation!) {
            loaded = true
            if let p = pending { pending = nil; show(p.html, css: p.css, base: p.base, in: web) }
        }

        func webView(_ web: WKWebView, decidePolicyFor action: WKNavigationAction,
                     decisionHandler: @escaping @MainActor (WKNavigationActionPolicy) -> Void) {
            // Only the shell itself loads here; links are posted by preview.js.
            decisionHandler(action.navigationType == .other ? .allow : .cancel)
        }

        func userContentController(_ ucc: WKUserContentController, didReceive message: WKScriptMessage) {
            guard let body = message.body as? [String: Any], let type = body["type"] as? String else { return }
            switch type {
            case "task":
                if let line = body["line"] as? Int { sync.toggleTask(line: line) }
            case "link":
                if let href = body["href"] as? String, let url = URL(string: href), let web = message.webView {
                    RemoteOpener.follow(url, from: web)
                }
            case "scroll":
                sync.previewScrolled(headingLine: (body["line"] as? Int) ?? -1,
                                     top: (body["top"] as? Double) ?? 0,
                                     bottom: (body["bottom"] as? Bool) ?? false)
            default:
                break
            }
        }
    }
}

/// Holds the preview's web view. WebKit lays the page out again a few frames
/// after a resize, so while the sidebar slides the old layout would ride along
/// (centred for the old width: overshooting, then jumping back) next to a
/// strip it has not painted yet. Until the new layout is on screen, a snapshot
/// stands in, placed where the new layout puts the text.
final class PreviewHost: UIView {
    let web: WKWebView
    /// The width changed: the page will re-wrap.
    var onResize: (() -> Void)?
    private var cover: UIView?
    private var coverWidth: CGFloat = 0
    private var laidOutWidth: CGFloat = 0
    private var resizes = 0

    init(web: WKWebView) {
        self.web = web
        super.init(frame: .zero)
        clipsToBounds = true
        addSubview(web)
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    func setBackground(_ color: UIColor) {
        guard backgroundColor != color else { return }
        backgroundColor = color
        web.backgroundColor = color
        web.scrollView.backgroundColor = color
        web.underPageBackgroundColor = color
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        let w = bounds.width
        UIView.performWithoutAnimation {
            if w != laidOutWidth, laidOutWidth > 0, onScreen { cover(from: laidOutWidth, to: w) }
            web.frame = bounds
        }
        if w != laidOutWidth, laidOutWidth > 0 { onResize?() }
        laidOutWidth = w
    }

    private var onScreen: Bool {
        guard let window else { return false }
        return window.bounds.intersects(convert(bounds, to: window))
    }

    /// The article's left margin at a page width: preview.css centres
    /// `.markdown-body` (max-width 860px plus 40px padding a side, content-box).
    private static func margin(_ width: CGFloat) -> CGFloat { max(0, (width - 940) / 2) }

    private func cover(from old: CGFloat, to new: CGFloat) {
        if cover == nil, let snap = web.snapshotView(afterScreenUpdates: false) {
            addSubview(snap)
            cover = snap
            coverWidth = old
            web.alpha = 0
        }
        cover?.frame = CGRect(x: Self.margin(new) - Self.margin(coverWidth), y: 0,
                              width: coverWidth, height: bounds.height)
        resizes += 1
        waitForLayout(resizes, tries: 0)
    }

    /// Uncovers once the page reports the new width and has drawn twice at it.
    private func waitForLayout(_ resize: Int, tries: Int) {
        let width = Int(bounds.width.rounded())
        web.callAsyncJavaScript(
            "await new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r))); return innerWidth",
            arguments: [:], in: nil, in: .page
        ) { [weak self] result in
            guard let self, resize == self.resizes else { return }
            let pageWidth = (try? result.get() as? NSNumber)?.intValue ?? -1
            if abs(pageWidth - width) <= 1 || tries >= 20 {
                // one more frame for WebKit to hand the drawing over
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.05) {
                    if resize == self.resizes { self.uncover() }
                }
            } else {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.03) { self.waitForLayout(resize, tries: tries + 1) }
            }
        }
    }

    private func uncover() {
        guard let snap = cover else { return }
        cover = nil
        web.alpha = 1
        UIView.animate(withDuration: 0.08, animations: { snap.alpha = 0 }, completion: { _ in snap.removeFromSuperview() })
    }
}

/// A JavaScript string literal for `s`.
func jsString(_ s: String) -> String {
    guard let data = try? JSONSerialization.data(withJSONObject: s, options: .fragmentsAllowed),
          let lit = String(data: data, encoding: .utf8) else { return "''" }
    return lit
}

/// WKUserContentController retains its handlers; this keeps the coordinator from leaking.
private final class WeakMessageHandler: NSObject, WKScriptMessageHandler {
    weak var target: WKScriptMessageHandler?
    init(_ target: WKScriptMessageHandler) { self.target = target }
    func userContentController(_ ucc: WKUserContentController, didReceive message: WKScriptMessage) {
        target?.userContentController(ucc, didReceive: message)
    }
}
