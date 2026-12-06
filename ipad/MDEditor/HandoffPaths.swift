// HandoffPaths.swift — where a file handed off from the Mac is on this iPad
// (Foundation only, so it is tested on the Mac with the edits).
//
// The Mac sends the file's path inside iCloud: the part after
// "Library/Mobile Documents/", e.g. "com~apple~CloudDocs/笔记/a.md". The same
// file lies under the same relative path on every device; the iPad app may
// only open it inside a folder the user has granted it.
import Foundation

enum HandoffPaths {
    static let root = "/Library/Mobile Documents/"

    /// The path of `path` inside iCloud, or nil for a file outside it.
    static func relative(_ path: String) -> String? {
        guard let r = path.range(of: root) else { return nil }
        let rel = normalized(String(path[r.upperBound...]))
        return rel.isEmpty ? nil : rel
    }

    /// File names may arrive decomposed (é as e + ´) from one device and
    /// composed from the other.
    static func normalized(_ path: String) -> String {
        path.precomposedStringWithCanonicalMapping
            .split(separator: "/", omittingEmptySubsequences: true).joined(separator: "/")
    }

    /// The file `rel` inside the granted folder whose iCloud path is `folder`
    /// (its relative path) and whose URL here is `url`, or nil if it is not inside it.
    static func resolve(_ rel: String, folder: String, url: URL) -> URL? {
        let file = normalized(rel).split(separator: "/").map(String.init)
        let dir = normalized(folder).split(separator: "/").map(String.init)
        guard file.count > dir.count, Array(file.prefix(dir.count)) == dir else { return nil }
        return file.dropFirst(dir.count).reduce(url) { $0.appendingPathComponent($1) }
    }

    /// The first of the granted folders (iCloud path, URL here) that holds `rel`;
    /// the deepest one wins, so a folder granted inside another is used as such.
    static func resolve(_ rel: String, in folders: [(path: String, url: URL)]) -> URL? {
        folders.sorted { $0.path.count > $1.path.count }
            .lazy.compactMap { resolve(rel, folder: $0.path, url: $0.url) }.first
    }
}
