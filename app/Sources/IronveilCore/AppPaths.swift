import Foundation

/// Where Ironveil keeps its files. Everything is inside one folder, so removing that folder removes every trace.
public struct AppPaths: Sendable {
    public let root: URL

    public init(root: URL) {
        self.root = root
    }

    /// `IRONVEIL_HOME` moves everything, which keeps tests away from the real library.
    public static func standard(environment: [String: String] = ProcessInfo.processInfo.environment) -> AppPaths {
        if let home = environment["IRONVEIL_HOME"], !home.isEmpty {
            return AppPaths(root: URL(filePath: home, directoryHint: .isDirectory))
        }
        return AppPaths(root: .applicationSupportDirectory.appending(path: "Ironveil", directoryHint: .isDirectory))
    }

    public var downloads: URL { root.appending(path: "downloads", directoryHint: .isDirectory) }
    public var runtimes: URL { root.appending(path: "runtimes", directoryHint: .isDirectory) }
    public var templates: URL { root.appending(path: "templates", directoryHint: .isDirectory) }
    /// Copies of Wine's starter with the names of games, about 10 KB each. See tools/app_name.c.
    var appNames: URL { root.appending(path: "names", directoryHint: .isDirectory) }
    public var games: URL { root.appending(path: "games", directoryHint: .isDirectory) }
    /// Metal's compiled pipelines for one game. Mullion keeps them in the Mac's cache folder, by the name of the .exe.
    public func pipelineCache(for game: Game) -> URL {
        var path = [CChar](repeating: 0, count: Int(PATH_MAX))
        confstr(_CS_DARWIN_USER_CACHE_DIR, &path, path.count)
        let caches = path.withUnsafeBufferPointer { String(cString: $0.baseAddress!) }
        return URL(filePath: caches, directoryHint: .isDirectory)
            .appending(path: "mullion/\(game.executable.lastPathComponent)", directoryHint: .isDirectory)
    }

    public var library: URL { root.appending(path: "library.json") }

    public func folder(for id: UUID) -> GameFolder {
        GameFolder(url: games.appending(path: id.uuidString, directoryHint: .isDirectory))
    }
}

/// One game's private files: its Windows drive or Mac home folder, shader cache and log.
public struct GameFolder: Sendable {
    public let url: URL

    public var prefix: URL { url.appending(path: "prefix", directoryHint: .isDirectory) }
    public var driveC: URL { prefix.appending(path: "drive_c", directoryHint: .isDirectory) }
    public var shaderCache: URL { url.appending(path: "shader-cache", directoryHint: .isDirectory) }
    public var logs: URL { url.appending(path: "logs", directoryHint: .isDirectory) }
    public var icon: URL { url.appending(path: "icon.ico") }
    public var wineLog: URL { logs.appending(path: "wine.log") }

    /// An old Mac game sees this as the user's home folder, so its saves and settings stay with it.
    public var home: URL { url.appending(path: "home", directoryHint: .isDirectory) }
    public var homeCaches: URL { home.appending(path: "Library/Caches", directoryHint: .isDirectory) }
    /// Holds the game's own copy of 32Silicon.
    var player: URL { url.appending(path: "player", directoryHint: .isDirectory) }
    var macLog: URL { logs.appending(path: "mac.log") }

    /// What the game itself wrote while it ran.
    public func log(for kind: Game.Kind) -> URL { kind == .oldMac ? macLog : wineLog }
}
