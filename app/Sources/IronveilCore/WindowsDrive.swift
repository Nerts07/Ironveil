import Foundation

/// Changes the Wine that a game's Windows drive belongs to. See docs/DECISIONS.md, 66.
///
/// Only Wine's own part changes places: the folder `windows` and the registry. Everything else stays where it is, so saves,
/// installed games and Steam are the same with both. The part that is not used waits beside the drive, for the way back.
///
/// Files are only renamed or cloned. It can be interrupted at any point, and the next start then finishes it.
enum WindowsDrive {
    private static let parts = ["drive_c/windows", "system.reg", "user.reg", "userdef.reg", ".update-timestamp"]

    /// Notes which Wine a new drive is made for.
    static func mark(_ folder: GameFolder, as wine: Wine) throws {
        try Data(wine.rawValue.utf8).write(to: folder.url.appending(path: "wine"), options: .atomic)
    }

    /// Call this only while no Wine uses the drive.
    static func use(_ wine: Wine, in folder: GameFolder, template: URL) throws {
        let next = folder.url.appending(path: "wine-next")
        if let unfinished = read(next) { try exchange(for: unfinished, in: folder, note: next) }
        guard current(folder) != wine else { return }

        let manager = FileManager.default, incoming = waiting(wine, in: folder)
        if !manager.fileExists(atPath: incoming.path) {
            let partial = folder.url.appending(path: ".wine-\(UUID().uuidString)", directoryHint: .isDirectory)
            do {
                try manager.createDirectory(at: partial, withIntermediateDirectories: true)
                for part in parts where manager.fileExists(atPath: template.appending(path: part).path) {
                    try manager.copyItem(at: template.appending(path: part), to: partial.appending(path: name(of: part)))
                }
                try manager.moveItem(at: partial, to: incoming)
            } catch {
                try? manager.removeItem(at: partial)
                throw error
            }
        }
        for file in ["system.reg", "user.reg"] {
            try carryPrograms(from: folder.prefix.appending(path: file), to: incoming.appending(path: file))
        }
        try Data(wine.rawValue.utf8).write(to: next, options: .atomic)
        try exchange(for: wine, in: folder, note: next)
    }

    /// Every step can be done again: a part that is no longer in the waiting folder is already in its place.
    private static func exchange(for wine: Wine, in folder: GameFolder, note: URL) throws {
        let manager = FileManager.default
        let incoming = waiting(wine, in: folder), outgoing = waiting(wine == .native ? .rosetta : .native, in: folder)
        try manager.createDirectory(at: outgoing, withIntermediateDirectories: true)
        for part in parts {
            let place = folder.prefix.appending(path: part), new = incoming.appending(path: name(of: part))
            guard manager.fileExists(atPath: new.path) else { continue }
            if manager.fileExists(atPath: place.path) {
                try manager.moveItem(at: place, to: outgoing.appending(path: name(of: part)))
            }
            try manager.moveItem(at: new, to: place)
        }
        try mark(folder, as: wine)
        try manager.removeItem(at: note)
        try? manager.removeItem(at: incoming)  // empty now
    }

    private static func waiting(_ wine: Wine, in folder: GameFolder) -> URL {
        folder.url.appending(path: "wine-\(wine.rawValue)", directoryHint: .isDirectory)
    }

    private static func name(of part: String) -> String { String(part.split(separator: "/").last!) }

    private static func read(_ file: URL) -> Wine? {
        (try? String(contentsOf: file, encoding: .utf8)).flatMap(Wine.init(rawValue:))
    }

    /// Drives from before this choice have no note. They are for Rosetta, unless our driver for the other Wine is in them.
    private static func current(_ folder: GameFolder) -> Wine {
        if let noted = read(folder.url.appending(path: "wine")) { return noted }
        let driver = folder.driveC.appending(path: "windows/system32/wineironveil.drv")
        return FileManager.default.fileExists(atPath: driver.path) ? .native : .rosetta
    }

    // MARK: Registry

    /// Takes over what programs have written, and nothing of Wine or Windows. Some games keep settings and progress there.
    private static func carryPrograms(from source: URL, to target: URL) throws {
        // Every byte is one character here, so nothing in a key can change.
        guard let old = String(data: try Data(contentsOf: source), encoding: .isoLatin1),
              let new = String(data: try Data(contentsOf: target), encoding: .isoLatin1) else { return }
        // The first piece is the head of the file.
        let kept = new.components(separatedBy: "\n[").enumerated().filter { $0.offset == 0 || !belongsToProgram($0.element) }
        let taken = old.components(separatedBy: "\n[").dropFirst().filter(belongsToProgram)
        let pieces = (kept.map(\.element) + taken).map { $0.trimmingCharacters(in: .newlines) }
        guard let bytes = (pieces.joined(separator: "\n\n[") + "\n").data(using: .isoLatin1) else { return }
        try bytes.write(to: target, options: .atomic)
    }

    /// `section` begins with the name of its key: `Software\\Valve\\Steam] 1798574502`.
    static func belongsToProgram(_ section: String) -> Bool {
        let key = section.prefix { $0 != "]" }.lowercased().replacingOccurrences(of: #"\\"#, with: #"\"#)
        // Steam starts through a service, and opens its links.
        if [#"system\controlset001\services\steam"#, #"software\classes\steam"#].contains(where: key.hasPrefix) { return true }
        var words = key.split(separator: #"\"#).map(String.init)
        guard words.first == "software" else { return false }
        words.removeFirst()
        if words.first == "wow6432node" { words.removeFirst() }
        guard let maker = words.first else { return false }
        if words.count > 4, Array(words.prefix(4)) == ["microsoft", "windows", "currentversion", "uninstall"] { return true }
        return !["microsoft", "wine", "classes", "clients", "khronos", "policies", "registeredapplications"].contains(maker)
    }
}
