import CoreGraphics
import Foundation

/// Lets Windows programs draw every pixel of a Retina display.
///
/// macOS counts in points, and a Retina display has four pixels for each. Wine takes a point for a pixel, so macOS enlarges
/// the picture, and it gets blurry. With Wine's own `RetinaMode`, programs see all pixels. Everything would then be half as
/// large, so Windows also gets a display scale of 200%, and programs that know such scales draw larger.
///
/// Wine reads both once for a whole Windows drive. Call this only while no Wine uses the prefix.
enum RetinaMode {
    private static let driver = #"Software\\Wine\\Mac Driver"#, desktop = #"Control Panel\\Desktop"#

    static func set(_ wanted: Bool, in prefix: URL, display: Bool = mainDisplayIsRetina()) throws {
        let file = prefix.appending(path: "user.reg")
        // Every byte is one character here, so nothing else in the file can change.
        guard let data = try? Data(contentsOf: file), let text = String(data: data, encoding: .isoLatin1) else { return }
        var lines = text.split(separator: "\n", omittingEmptySubsequences: false).map(String.init)
        let on = wanted && display
        // A prefix that never had it stays as it is, with a scale that the player may have chosen in Wine's settings.
        guard on || value("RetinaMode", in: driver, of: lines) == #""y""# else { return }
        put("RetinaMode", on ? #""y""# : #""n""#, in: driver, of: &lines)
        put("LogPixels", on ? "dword:000000c0" : "dword:00000060", in: desktop, of: &lines)
        let new = lines.joined(separator: "\n")
        guard new != text, let bytes = new.data(using: .isoLatin1) else { return }
        try bytes.write(to: file, options: .atomic)
    }

    static func mainDisplayIsRetina() -> Bool {
        guard let mode = CGDisplayCopyDisplayMode(CGMainDisplayID()) else { return false }
        return mode.pixelWidth >= 2 * mode.width
    }

    /// The lines of a key, without its name: `[Control Panel\\Desktop] 1798405317`.
    private static func body(of key: String, in lines: [String]) -> Range<Int>? {
        guard let head = lines.firstIndex(where: { $0.lowercased().hasPrefix("[\(key.lowercased())]") }) else { return nil }
        let end = lines[(head + 1)...].firstIndex { $0.hasPrefix("[") || $0.isEmpty } ?? lines.endIndex
        return head + 1..<end
    }

    private static func line(_ name: String, in body: Range<Int>, of lines: [String]) -> Int? {
        body.first { lines[$0].lowercased().hasPrefix("\"\(name.lowercased())\"=") }
    }

    private static func value(_ name: String, in key: String, of lines: [String]) -> String? {
        guard let body = body(of: key, in: lines), let line = line(name, in: body, of: lines) else { return nil }
        return String(lines[line].dropFirst(name.count + 3))
    }

    private static func put(_ name: String, _ value: String, in key: String, of lines: inout [String]) {
        let new = "\"\(name)\"=\(value)"
        if let body = body(of: key, in: lines) {
            if let line = line(name, in: body, of: lines) { lines[line] = new } else { lines.insert(new, at: body.upperBound) }
        } else {
            // The file ends with a line break, and an empty line separates two keys.
            if lines.last == "" { lines.removeLast() }
            if lines.last != "" { lines.append("") }
            lines += ["[\(key)] \(Int(Date.now.timeIntervalSince1970))", new, ""]
        }
    }
}
