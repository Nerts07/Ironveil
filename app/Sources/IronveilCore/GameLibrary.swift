import Foundation

/// Which Wine runs a Windows game.
public enum Wine: String, Codable, CaseIterable, Sendable {
    /// Made for Apple chips. It needs no Rosetta, but macOS 27.
    case native
    /// Made for Intel Macs. Rosetta translates it, which macOS 28 will no longer do for it.
    case rosetta

    /// The one that this Mac can run.
    public var usable: Wine {
        if #available(macOS 27, *) { return self }
        return .rosetta
    }
}

/// The two ways to play on a Retina display, see `RetinaMode`.
public enum PictureSize: CaseIterable, Sendable {
    /// Every pixel of the display.
    case sharp
    /// The size that macOS shows, which it enlarges to the pixels. Works with every game and costs the least.
    case original

    /// On other displays, both are the same.
    public static var hasChoice: Bool { RetinaMode.mainDisplayIsRetina() }
}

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
    /// Shows the frame rate and the frame times while the game runs, see `PerformanceDisplay`.
    public var performance = false
    public var wine = Wine.native

    public var picture: PictureSize {
        get { sharpPicture ? .sharp : .original }
        set { sharpPicture = newValue == .sharp }
    }

    public init(
        frameCap: Int? = 60, arguments: [String] = [], fasterLights: Bool = false, sharpPicture: Bool = false, lessLag: Bool = true,
        performance: Bool = false, wine: Wine = .native
    ) {
        self.frameCap = frameCap
        self.arguments = arguments
        self.fasterLights = fasterLights
        self.sharpPicture = sharpPicture
        self.lessLag = lessLag
        self.performance = performance
        self.wine = wine
    }

    public init(from decoder: any Decoder) throws {
        let values = try decoder.container(keyedBy: CodingKeys.self)
        frameCap = try values.decodeIfPresent(Int.self, forKey: .frameCap)  // a missing cap means none
        arguments = try values.decode([String].self, forKey: .arguments)
        // Libraries from before these settings do not name them.
        fasterLights = try values.decodeIfPresent(Bool.self, forKey: .fasterLights) ?? false
        sharpPicture = try values.decodeIfPresent(Bool.self, forKey: .sharpPicture) ?? false
        lessLag = try values.decodeIfPresent(Bool.self, forKey: .lessLag) ?? true
        performance = try values.decodeIfPresent(Bool.self, forKey: .performance) ?? false
        wine = try values.decodeIfPresent(Wine.self, forKey: .wine) ?? .native
    }
}

public struct Game: Codable, Identifiable, Equatable, Sendable {
    public enum Kind: String, Codable, Sendable {
        case windows
        /// An app for 32-bit Intel Macs, which macOS has refused to start since version 10.15.
        case oldMac
        /// An app for today's Macs. macOS runs it itself, see `MacRunner`.
        case mac
        /// Steam for Windows, on a Windows drive of its own.
        case steam
        /// The Epic Games launcher for Windows, in the same way. See `EpicRunner`.
        case epic

        /// Whether it runs on a Windows drive, with the engines, saves and settings that belong to that.
        public var usesWine: Bool { self == .windows || isStore }
        /// Whether it is no game itself, but installs and starts games.
        public var isStore: Bool { self == .steam || self == .epic }
        /// Older versions of Ironveil do not know these.
        static let newer: [Kind] = [.mac, .epic]
    }

    public let id: UUID
    public let kind: Kind
    public var name: String
    /// The .exe, or the whole .app of a Mac game. Valve's old ones have no .app, so theirs is the script that starts them.
    public var executable: URL
    /// The only Mac folder a Windows game can see, apart from its own Windows drive.
    public var sharedFolder: URL
    public var added: Date
    public var settings: GameSettings
    /// For Steam: the games in it that have settings of their own, by Steam's number for them. See `SteamGames`.
    public var steamGames: [String: GameSettings] = [:]
    public var lastPlayed: Date?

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
        steamGames = try values.decodeIfPresent([String: GameSettings].self, forKey: .steamGames) ?? [:]
        lastPlayed = try values.decodeIfPresent(Date.self, forKey: .lastPlayed)
    }

    /// Reads an .exe, a Mac app or a start script, and refuses one that cannot work.
    public static func open(_ executable: URL) throws -> (game: Game, icon: Data?) {
        let fileName = executable.deletingPathExtension().lastPathComponent
        if executable.pathExtension.lowercased() == "app" {
            let info = try MachOInspector.inspect(executable), entry = SteamLibrary.entry(for: executable)
            let kind = try MachOInspector.kind(of: info, name: executable.lastPathComponent)
            return (Game(kind: kind, name: kind == .mac ? entry?.name ?? fileName : fileName, executable: executable), info.icon)
        }
        if executable.pathExtension.lowercased() == "sh" {
            _ = try StartScript(executable)
            // The script is only called "hl", so the name comes from Steam, or from the game's folder.
            let entry = SteamLibrary.entry(for: executable)
            let folder = executable.standardizedFileURL.deletingLastPathComponent().lastPathComponent
            return (Game(kind: .oldMac, name: entry?.name ?? folder, executable: executable), entry.flatMap { SteamLibrary.icon(of: $0) })
        }
        let info = try ExeInspector.inspect(executable)
        try ExeInspector.checkSupported(info, name: executable.lastPathComponent)
        return (Game(name: info.productName ?? fileName, executable: executable), info.icon)
    }

    /// Whether a script starts this old Mac game, see `StartScript`.
    var startsThroughScript: Bool { kind == .oldMac && executable.pathExtension.lowercased() == "sh" }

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
        let folder = executable.deletingLastPathComponent(), root = Game.rootFolder(for: executable)
        if root.path != folder.standardizedFileURL.path { return FileManager.default.fileExists(atPath: root.appending(path: "Engine").path) }
        return Game.holdsUnrealEngine(root)
    }

    /// The same for the whole folder of a game.
    static func holdsUnrealEngine(_ root: URL) -> Bool {
        let manager = FileManager.default
        guard manager.fileExists(atPath: root.appending(path: "Engine").path) else { return false }
        let projects = (try? manager.contentsOfDirectory(at: root, includingPropertiesForKeys: nil)) ?? []
        return projects.contains { project in
            project.lastPathComponent.lowercased() != "engine" && ["Win64", "Win32", "WinGDK"].contains {
                manager.fileExists(atPath: project.appending(path: "Binaries/\($0)").path)
            }
        }
    }

    /// The player's start options, and for Unreal Engine the one that leaves out its loading picture. While that window
    /// appears, two threads can lock each other out in Wine, and the game freezes. See `docs/STATUS.md`.
    var startArguments: [String] { Game.startArguments(settings.arguments, unreal: usesUnrealEngine) }

    static func startArguments(_ own: [String], unreal: Bool) -> [String] {
        guard unreal, !own.contains(where: { $0.lowercased() == "-nosplash" }) else { return own }
        return own + ["-nosplash"]
    }
}

/// Reads and writes the list of games.
public struct LibraryStore: Sendable {
    private struct File: Codable {
        /// 2: Ironveil 0.2.2 turned "Sharp picture" off for Steam, because a game was twice as large as the display with it.
        /// 3: It is on again, since `RetinaMode` keeps such games in their size.
        var version = 3
        var games: [Game]

        /// Takes back once what 0.2.2 did. In older libraries, "off" was the player's own choice, and so it is from now on.
        /// Before 3, a game in Steam had no say in this. What stands in its own settings never counted, so it follows Steam.
        var current: [Game] {
            guard version < 3 else { return games }
            return games.map { game in
                var game = game
                if version == 2, game.kind == .steam { game.settings.sharpPicture = true }
                for id in game.steamGames.keys { game.steamGames[id]?.sharpPicture = game.settings.sharpPicture }
                return game
            }
        }
    }

    public let url: URL
    public init(url: URL) { self.url = url }

    /// Each kind that came later has a file of its own, such as `library.mac.json`. An older Ironveil does not know it, and would put the
    /// whole library aside as damaged. So it can still be opened, and simply does not show these.
    private func file(for kind: Game.Kind) -> URL { url.deletingPathExtension().appendingPathExtension("\(kind.rawValue).json") }

    /// A list that cannot be read is kept beside the new one, never overwritten.
    public func load() throws -> [Game] { try Self.load(url) + Game.Kind.newer.flatMap { try Self.load(file(for: $0)) } }

    private static func load(_ url: URL) throws -> [Game] {
        guard FileManager.default.fileExists(atPath: url.path) else { return [] }
        let data = try Data(contentsOf: url)
        do {
            return try JSONDecoder().decode(File.self, from: data).current
        } catch {
            let stamp = Int(Date.now.timeIntervalSince1970)
            let copy = url.deletingLastPathComponent().appending(path: "\(url.deletingPathExtension().lastPathComponent)-damaged-\(stamp).json")
            try FileManager.default.moveItem(at: url, to: copy)
            return []
        }
    }

    public func save(_ games: [Game]) throws {
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys, .withoutEscapingSlashes]
        try encoder.encode(File(games: games.filter { !Game.Kind.newer.contains($0.kind) })).write(to: url, options: .atomic)
        for kind in Game.Kind.newer {
            let those = games.filter { $0.kind == kind }, file = file(for: kind)
            guard !those.isEmpty || FileManager.default.fileExists(atPath: file.path) else { continue }
            try encoder.encode(File(games: those)).write(to: file, options: .atomic)
        }
    }
}
