import Foundation

/// The player's part of the registry of a Windows drive, as Wine keeps it in a text file. Wine reads it when it starts and
/// writes it when it ends, so change it only while no Wine uses the prefix.
struct Registry {
    private var lines: [String]

    static func change(in prefix: URL, _ changes: (inout Registry) -> Void) throws {
        let file = prefix.appending(path: "user.reg")
        // Every byte is one character here, so nothing else in the file can change.
        guard let data = try? Data(contentsOf: file), let text = String(data: data, encoding: .isoLatin1) else { return }
        var registry = Registry(lines: text.split(separator: "\n", omittingEmptySubsequences: false).map(String.init))
        changes(&registry)
        let new = registry.lines.joined(separator: "\n")
        guard new != text, let bytes = new.data(using: .isoLatin1) else { return }
        try bytes.write(to: file, options: .atomic)
    }

    /// The lines of a key, without its name: `[Control Panel\\Desktop] 1798405317`.
    private func body(of key: String) -> Range<Int>? {
        guard let head = lines.firstIndex(where: { $0.lowercased().hasPrefix("[\(key.lowercased())]") }) else { return nil }
        let end = lines[(head + 1)...].firstIndex { $0.hasPrefix("[") || $0.isEmpty } ?? lines.endIndex
        return head + 1..<end
    }

    /// How a line begins. A key has one value without a name, its default, and Wine writes that one as `@`.
    private static func start(_ name: String) -> String { name.isEmpty ? "@=" : "\"\(name)\"=" }

    private func line(_ name: String, in body: Range<Int>) -> Int? {
        body.first { lines[$0].lowercased().hasPrefix(Self.start(name).lowercased()) }
    }

    func value(_ name: String, in key: String) -> String? {
        guard let body = body(of: key), let line = line(name, in: body) else { return nil }
        return String(lines[line].dropFirst(Self.start(name).count))
    }

    mutating func remove(_ name: String, in key: String) {
        if let body = body(of: key), let line = line(name, in: body) { lines.remove(at: line) }
    }

    mutating func put(_ name: String, _ value: String, in key: String) {
        let new = Self.start(name) + value
        if let body = body(of: key) {
            if let line = line(name, in: body) { lines[line] = new } else { lines.insert(new, at: body.upperBound) }
        } else {
            // The file ends with a line break, and an empty line separates two keys.
            if lines.last == "" { lines.removeLast() }
            if lines.last != "" { lines.append("") }
            lines += ["[\(key)] \(Int(Date.now.timeIntervalSince1970))", new, ""]
        }
    }
}
