import Foundation

public struct GameSettings: Codable, Equatable, Sendable {
    /// Frames per second, or nil for the display's own rate. A cap is the best way to save heat and battery.
    public var frameCap: Int? = 60
    /// Extra words after the program's name, as in a Windows shortcut.
    public var arguments: [String] = []

    public init(frameCap: Int? = 60, arguments: [String] = []) {
        self.frameCap = frameCap
        self.arguments = arguments
    }
}

public struct Game: Codable, Identifiable, Equatable, Sendable {
    public let id: UUID
    public var name: String
    public var executable: URL
    /// The only Mac folder the game can see, apart from its own Windows drive.
    public var sharedFolder: URL
    public var added: Date
    public var settings: GameSettings

    public init(
        id: UUID = UUID(), name: String, executable: URL, sharedFolder: URL? = nil, added: Date = .now,
        settings: GameSettings = GameSettings()
    ) {
        self.id = id
        self.name = name
        self.executable = executable.standardizedFileURL
        self.sharedFolder = (sharedFolder ?? Game.rootFolder(for: executable)).standardizedFileURL
        self.added = added
        self.settings = settings
    }

    /// Reads the .exe and refuses one that cannot work.
    public static func open(_ executable: URL) throws -> (game: Game, info: ExeInfo) {
        let info = try ExeInspector.inspect(executable)
        try ExeInspector.checkSupported(info, name: executable.lastPathComponent)
        let fileName = executable.deletingPathExtension().lastPathComponent
        return (Game(name: info.productName ?? fileName, executable: executable), info)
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
