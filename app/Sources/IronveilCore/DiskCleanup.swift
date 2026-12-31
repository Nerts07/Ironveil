import Foundation

/// Finds what Ironveil can remove without a loss: everything here is made or downloaded again when a game needs it. Saves, games
/// and their settings are never among it. See docs/DECISIONS.md, 70.
public struct DiskCleanup: Sendable {
    public struct Item: Identifiable, Sendable {
        public enum Kind: Hashable, Sendable {
            case shaderCache(UUID)
            /// Caches of programs that belong to no game any more.
            case otherCaches
            /// A Wine that no game uses.
            case wine(Wine)
            /// 32Silicon, when there is no old Mac game.
            case oldMac
            case oldVersions
            case downloads
            case steamReports
        }

        public let id: Kind
        /// For a cache, the game that it belongs to.
        public let game: String?
        public let files: DiskUsage.Files
        let places: [URL]
    }

    /// What one game takes up. Only to look at.
    public struct GameSize: Identifiable, Sendable {
        public let id: String
        public let name: String
        public let inSteam: Bool
        public let size: Int64
    }

    private let paths: AppPaths
    private let games: [Game]
    private let runtimes: [Wine: String]
    private let oldMac: String?
    private let usual: Wine
    /// Where Mullion keeps the pipelines of all programs.
    private let pipelines: URL

    /// `runtimes` and `oldMac` are the names of the folders with the versions that this Ironveil uses.
    public init(
        paths: AppPaths, games: [Game], runtimes: [Wine: String], oldMac: String?, usual: Wine = Wine.native.usable,
        pipelines: URL = AppPaths.pipelineCaches
    ) {
        self.paths = paths
        self.games = games
        self.runtimes = runtimes
        self.oldMac = oldMac
        self.usual = usual
        self.pipelines = pipelines
    }

    /// Everything that can go, the largest first. Takes about a second.
    public func items() -> [Item] {
        found().map { kind, game, places in
            Item(id: kind, game: game, files: places.reduce(DiskUsage.Files()) { $0 + DiskUsage.files(below: $1) }, places: places)
        }
        .filter { $0.files.full > 0 }
        .sorted { $0.files.freed > $1.files.freed }
    }

    /// Call this only while no game runs and nothing is being downloaded. What it removes is looked up again, so a list that has
    /// been open for a while cannot take away what a game needs by now.
    public func remove(_ kinds: Set<Item.Kind>) throws {
        for (kind, _, places) in found() where kinds.contains(kind) {
            for place in places {
                guard isOurs(place) else { throw IronveilError.fileMissing(path: place.path) }
                try FileManager.default.removeItem(at: place)
            }
        }
    }

    public func sizes() -> [GameSize] {
        // Games for today's Macs have nothing in Ironveil.
        games.filter { $0.kind != .mac }.flatMap { game -> [GameSize] in
            let folder = paths.folder(for: game.id)
            guard game.kind == .steam else {
                let place = game.kind == .oldMac ? folder.home : folder.prefix
                return [GameSize(id: game.id.uuidString, name: game.name, inSteam: false, size: DiskUsage.files(below: place).freed)]
            }
            return SteamGames.installed(in: folder).map {
                GameSize(id: $0.id, name: $0.name, inSteam: true, size: DiskUsage.files(below: $0.folder).full)
            }
        }
        .sorted { $0.size > $1.size }
    }

    // MARK: Finding

    private func found() -> [(kind: Item.Kind, game: String?, places: [URL])] {
        var found: [(Item.Kind, String?, [URL])] = []
        for game in games { found.append((.shaderCache(game.id), game.name, paths.caches(of: game, pipelines: pipelines))) }

        let known = Set(games.flatMap { paths.caches(of: $0, pipelines: pipelines) }.map(\.lastPathComponent))
        found.append((.otherCaches, nil, children(of: pipelines).filter { !known.contains($0.lastPathComponent) }))

        for wine in Wine.allCases where wine != usual && !games.contains(where: { uses(wine, $0) }) {
            guard let id = runtimes[wine] else { continue }
            var places = [paths.runtimes.appending(path: id), paths.templates.appending(path: id)]
            // The part of it that waits beside a game's drive for the way back, see `WindowsDrive`. A new one is made then.
            places += games.map { paths.folder(for: $0.id).url }
                .filter { !exists($0.appending(path: "wine-next")) }.map { $0.appending(path: "wine-\(wine.rawValue)") }
            found.append((.wine(wine), nil, places))
        }
        if let oldMac, !games.contains(where: { $0.kind == .oldMac }) { found.append((.oldMac, nil, [paths.runtimes.appending(path: oldMac)])) }

        let current = Set(runtimes.values + [oldMac].compactMap { $0 })
        // The names of games lie in one folder for each version. Those of the older Wine have none and are tiny.
        let old = [paths.runtimes, paths.templates].flatMap(children)
            + children(of: paths.appNames).filter { $0.lastPathComponent.hasPrefix("wine-") }
        // Without knowing the current ones, all would look old.
        if runtimes.count == Wine.allCases.count, oldMac != nil {
            found.append((.oldVersions, nil, old.filter { !current.contains($0.lastPathComponent) }))
        }
        found.append((.downloads, nil, children(of: paths.downloads)))
        if let steam = games.first(where: { $0.kind == .steam }) {
            let dumps = paths.folder(for: steam.id).driveC.appending(path: "Program Files (x86)/Steam/dumps")
            found.append((.steamReports, nil, children(of: dumps).filter { ["dmp", "mdmp"].contains($0.pathExtension.lowercased()) }))
        }
        return found.map { ($0, $1, $2.filter(exists)) }.filter { !$0.places.isEmpty }
    }

    private func uses(_ wine: Wine, _ game: Game) -> Bool {
        game.kind.usesWine && ([game.settings] + game.steamGames.values).contains { $0.wine.usable == wine }
    }

    /// Whether this lies in one of our folders, also when a part of the path is a link to somewhere else.
    private func isOurs(_ place: URL) -> Bool {
        guard let folder = realpath(place.deletingLastPathComponent().path, nil) else { return false }
        defer { free(folder) }
        return [paths.root, pipelines].contains { root in
            guard let real = realpath(root.path, nil) else { return false }
            defer { free(real) }
            return (String(cString: folder) + "/").hasPrefix(String(cString: real) + "/")
        }
    }

    /// Also for a link that leads nowhere.
    private func exists(_ url: URL) -> Bool { (try? FileManager.default.attributesOfItem(atPath: url.path)) != nil }

    private func children(of folder: URL) -> [URL] {
        (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)) ?? []
    }
}

extension AppPaths {
    /// Metal's compiled pipelines. Mullion keeps them in the Mac's cache folder, in a folder for each .exe.
    public static var pipelineCaches: URL {
        var path = [CChar](repeating: 0, count: Int(PATH_MAX))
        confstr(_CS_DARWIN_USER_CACHE_DIR, &path, path.count)
        let caches = path.withUnsafeBufferPointer { String(cString: $0.baseAddress!) }
        return URL(filePath: caches, directoryHint: .isDirectory).appending(path: "mullion", directoryHint: .isDirectory)
    }

    /// All shader caches of a game. For Steam, also those of the games in it.
    public func caches(of game: Game, pipelines: URL = AppPaths.pipelineCaches) -> [URL] {
        let folder = folder(for: game.id)
        func cache(_ program: String) -> URL { pipelines.appending(path: program, directoryHint: .isDirectory) }
        switch game.kind {
        case .oldMac: return [folder.homeCaches]
        case .mac: return []
        case .epic: return [folder.shaderCache, cache(game.executable.lastPathComponent)]
        case .windows: return [folder.shaderCache, cache(game.executable.lastPathComponent)]
        case .steam:
            let own = ["steam.exe", "steamwebhelper.exe", "steamwebhelper_real.exe", "steamsysinfo.exe", "gameoverlayui64.exe"]
            return [folder.shaderCache] + (own + SteamGames.installed(in: folder).flatMap(\.programs)).map(cache)
        }
    }
}
