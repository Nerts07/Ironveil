import Foundation

/// Finds the Mac games that are installed already. Reading an app never runs any of its code.
public enum MacGames {
    public struct Found: Identifiable, Sendable {
        public let game: Game
        /// Where it is, in a word or two.
        public let place: String
        public var id: URL { game.executable }
    }

    /// Games from Steam for Mac, and those in the Applications folders that say they are games.
    public static func find() -> [Found] {
        find(steam: SteamLibrary.standardRoot, applications: [URL(filePath: "/Applications"), .homeDirectory.appending(path: "Applications")])
    }

    static func find(steam: URL, applications: [URL]) -> [Found] {
        let fromSteam = SteamLibrary.macGames(root: steam).map { Found(game: $0, place: $0.kind == .oldMac ? "Steam, 32-bit" : "Steam") }
        // Some makers have a folder of their own there.
        let apps = applications.flatMap { folder in
            let inside = children(of: folder)
            return inside.filter { $0.pathExtension == "app" } + inside.filter { $0.pathExtension != "app" }.flatMap(children).filter { $0.pathExtension == "app" }
        }
        let others = apps.filter(isGame).compactMap { try? Game.open($0).game }.map { Found(game: $0, place: $0.kind == .oldMac ? "Applications, 32-bit" : "Applications") }
        var seen: Set<String> = []
        return (fromSteam + others).filter { seen.insert($0.game.executable.path).inserted }
            .sorted { $0.game.name.localizedStandardCompare($1.game.name) == .orderedAscending }
    }

    static func isGame(_ app: URL) -> Bool {
        guard let info = NSDictionary(contentsOf: app.appending(path: "Contents/Info.plist")) else { return false }
        let identifier = (info["CFBundleIdentifier"] as? String ?? "").lowercased()
        // Our own apps, and those that Ironveil has made for the games in its library. Steam calls itself a game, too.
        if identifier.hasPrefix("app.ironveil.") || identifier.hasPrefix("com.valvesoftware.steam") { return false }
        if (info["LSApplicationCategoryType"] as? String)?.contains("games") == true { return true }
        return ["LSSupportsGameMode", "GCSupportsGameMode"].contains { info[$0] as? Bool == true }
    }

    private static func children(of folder: URL) -> [URL] {
        (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil, options: .skipsHiddenFiles)) ?? []
    }
}
