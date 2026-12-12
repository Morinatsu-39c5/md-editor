// RemoteLinks.swift — Markdown files on the web: what the user typed into
// 打开网址…, and which links in the preview are Markdown files to read here
// (Foundation only, so it is tested on the Mac with the edits). The same rules
// as the Mac app's parse_remote / raw_url.
import Foundation

enum RemoteLinks {
    /// The extensions read as Markdown (the Mac app's MD_EXTS).
    static let markdownExtensions: Set<String> = ["md", "markdown", "mdown", "mkd", "mkdn", "mdwn", "mdtext"]

    static func isMarkdown(_ path: String) -> Bool {
        markdownExtensions.contains((path as NSString).pathExtension.lowercased())
    }

    /// What the user typed → an http(s) URL (https:// is added when there is
    /// no scheme), as its raw file, or nil.
    static func parse(_ text: String) -> URL? {
        let t = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !t.isEmpty else { return nil }
        let s = t.contains("://") ? t : "https://" + t
        let url = URL(string: s)
            ?? s.addingPercentEncoding(withAllowedCharacters: .urlFragmentAllowed).flatMap(URL.init(string:))
        guard let url, isWeb(url) else { return nil }
        return raw(url)
    }

    /// An http(s) URL with a host.
    static func isWeb(_ url: URL) -> Bool {
        ["http", "https"].contains(url.scheme?.lowercased() ?? "") && !(url.host ?? "").isEmpty
    }

    /// A GitHub or GitLab file page → the raw file it shows; other URLs as they are.
    static func raw(_ url: URL) -> URL {
        let u = url.absoluteString
        if url.host?.lowercased() == "github.com", url.scheme?.lowercased() == "https",
           url.user == nil, url.password == nil, url.port == nil,
           var parts = URLComponents(url: url, resolvingAgainstBaseURL: false) {
            var path = parts.percentEncodedPath.components(separatedBy: "/")
            // /owner/repo/blob/ref/path — "blob" can itself be an owner or repo.
            guard path.count >= 6, path[3] == "blob", !path.dropFirst().contains("") else { return url }
            path.remove(at: 3)
            parts.host = "raw.githubusercontent.com"
            parts.percentEncodedPath = path.joined(separator: "/")
            parts.query = nil
            return parts.url ?? url
        }
        if let blob = u.range(of: "/-/blob/"), // GitLab
           let r = URL(string: u[..<blob.lowerBound] + "/-/raw/" + u[blob.upperBound...]) {
            return r
        }
        return url
    }

    /// The name a downloaded file is shown under: its last path component, or the host.
    static func name(_ url: URL) -> String {
        let last = url.lastPathComponent.removingPercentEncoding ?? url.lastPathComponent
        return last.isEmpty || last == "/" ? (url.host ?? url.absoluteString) : last
    }
}
