import Foundation

public struct GameSettings: Codable, Equatable, Sendable {
    /// Frames per second, or nil for the display's own rate. A cap is the best way to save heat and battery.
    public var frameCap: Int? = 60
    /// Extra words after the program's name, as in a Windows shortcut.
    public var arguments: [String] = []
    /// Turns off Mullion's imitation of the depth bounds test, which GPUs before Apple10 lack. It ends the render pass
    /// before every light of an Unreal Engine game. Off by default: a game that needs the test can look wrong without it.
    public var fasterLights = false
    /// Draws every pixel of a Retina display, see `RetinaMode`. Off by default: a game that fills the display then draws
    /// four times as many pixels, which costs speed, heat and battery.
    public var sharpPicture = false
    /// Lets the game wait before it looks for input instead of letting its pictures queue, see `LessLag`. On by default.
    public var lessLag = true

    public init(
        frameCap: Int? = 60, arguments: [String] = [], fasterLights: Bool = false, sharpPicture: Bool = false, lessLag: Bool = true
    ) {
        self.frameCap = frameCap
        self.arguments = arguments
        self.fasterLights = fasterLights
        self.sharpPicture = sharpPicture
        self.lessLag = lessLag
    }

    public init(from decoder: any Decoder) throws {
        let values = try decoder.container(keyedBy: CodingKeys.self)
        frameCap = try values.decodeIfPresent(Int.self, forKey: .frameCap)  // a missing cap means none
        arguments = try values.decode([String].self, forKey: .arguments)
        // Libraries from before these settings do not name them.
        fasterLights = try values.decodeIfPresent(Bool.self, forKey: .fasterLights) ?? false
        sharpPicture = try values.decodeIfPresent(Bool.self, forKey: .sharpPicture) ?? false
        lessLag = try values.decodeIfPresent(Bool.self, forKey: .lessLag) ?? true
    }
}

public struct Game: Codable, Identifiable, Equatable, Sendable {
    public enum Kind: String, Codable, Sendable {
        case windows
        /// An app for 32-bit Intel Macs, which macOS has refused to start since version 10.15.
        case oldMac
        /// Steam for Windows, on a Windows drive of its own.
        case steam
    }

    public let id: UUID
    public let kind: Kind
    public var name: String
    /// The .exe, or the whole .app of an old Mac game.
    public var executable: URL
    /// The only Mac folder a Windows game can see, apart from its own Windows drive.
    public var sharedFolder: URL
    public var added: Date
    public var settings: GameSettings

    public init(
        id: UUID = UUID(), kind: Kind = .windows, name: String, executable: URL, sharedFolder: URL? = nil,
        added: Date = .now, settings: GameSettings = GameSettings()
    ) {
        self.id = id
        self.kind = kind
        self.name = name
        self.executable = executable.standardizedFileURL
        self.sharedFolder = (sharedFolder ?? Game.rootFolder(for: executable)).standardizedFileURL
        self.added = added
        self.settings = settings
    }

    public init(from decoder: any Decoder) throws {
        let values = try decoder.container(keyedBy: CodingKeys.self)
        id = try values.decode(UUID.self, forKey: .id)
        // Libraries from before old Mac games do not name a kind.
        kind = try values.decodeIfPresent(Kind.self, forKey: .kind) ?? .windows
        name = try values.decode(String.self, forKey: .name)
        executable = try values.decode(URL.self, forKey: .executable)
        sharedFolder = try values.decode(URL.self, forKey: .sharedFolder)
        added = try values.decode(Date.self, forKey: .added)
        settings = try values.decode(GameSettings.self, forKey: .settings)
    }

    /// Reads an .exe or a Mac app, and refuses one that cannot work.
    public static func open(_ executable: URL) throws -> (game: Game, icon: Data?) {
        let fileName = executable.deletingPathExtension().lastPathComponent
        if executable.pathExtension.lowercased() == "app" {
            let info = try MachOInspector.inspect(executable)
            try MachOInspector.checkSupported(info, name: executable.lastPathComponent)
            return (Game(kind: .oldMac, name: fileName, executable: executable), info.icon)
        }
        let info = try ExeInspector.inspect(executable)
        try ExeInspector.checkSupported(info, name: executable.lastPathComponent)
        return (Game(name: info.productName ?? fileName, executable: executable), info.icon)
    }

    /// Unreal Engine keeps the real .exe in `Project/Binaries/Win64`, with its data in the folders above.
    /// Every other game is assumed to need only the folder the .exe is in.
    public static func rootFolder(for executable: URL) -> URL {
        let folder = executable.standardizedFileURL.deletingLastPathComponent()
        let binaries = folder.deletingLastPathComponent()
        guard ["win64", "win32", "wingdk"].contains(folder.lastPathComponent.lowercased()),
              binaries.lastPathComponent.lowercased() == "binaries"
        else { return folder }
        let project = binaries.deletingLastPathComponent()
        let root = project.deletingLastPathComponent()
        let engine = root.appending(path: "Engine", directoryHint: .isDirectory)
        return FileManager.default.fileExists(atPath: engine.path) ? root : project
    }

    /// Whether this looks like a packaged Unreal Engine game: `Engine` beside `Project/Binaries/Win64`. The program is the
    /// one in there, or the small one beside `Engine` that starts it and hands on its options.
    public var usesUnrealEngine: Bool {
        guard kind == .windows else { return false }
        let manager = FileManager.default
        let folder = executable.deletingLastPathComponent(), root = Game.rootFolder(for: executable)
        guard manager.fileExists(atPath: root.appending(path: "Engine").path) else { return false }
        if root.path != folder.standardizedFileURL.path { return true }
        let projects = (try? manager.contentsOfDirectory(at: root, includingPropertiesForKeys: nil)) ?? []
        return projects.contains { project in
            project.lastPathComponent.lowercased() != "engine" && ["Win64", "Win32", "WinGDK"].contains {
                manager.fileExists(atPath: project.appending(path: "Binaries/\($0)").path)
            }
        }
    }

    /// The player's start options, and for Unreal Engine the one that leaves out its loading picture. While that window
    /// appears, two threads can lock each other out in Wine, and the game freezes. See `docs/STATUS.md`.
    var startArguments: [String] {
        let own = settings.arguments
        guard usesUnrealEngine, !own.contains(where: { $0.lowercased() == "-nosplash" }) else { return own }
        return own + ["-nosplash"]
    }
}

/// Reads and writes the list of games.
public struct LibraryStore: Sendable {
    private struct File: Codable {
        var version = 1
        var games: [Game]
    }

    public let url: URL
    public init(url: URL) { self.url = url }

    /// A list that cannot be read is kept beside the new one, never overwritten.
    public func load() throws -> [Game] {
        guard FileManager.default.fileExists(atPath: url.path) else { return [] }
        let data = try Data(contentsOf: url)
        do {
            return try JSONDecoder().decode(File.self, from: data).games
        } catch {
            let stamp = Int(Date.now.timeIntervalSince1970)
            let copy = url.deletingLastPathComponent().appending(path: "library-damaged-\(stamp).json")
            try FileManager.default.moveItem(at: url, to: copy)
            return []
        }
    }

    public func save(_ games: [Game]) throws {
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys, .withoutEscapingSlashes]
        try encoder.encode(File(games: games)).write(to: url, options: .atomic)
    }
}
