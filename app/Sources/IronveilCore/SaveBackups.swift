import Foundation

/// Copies the saves of a game after it ends, and puts an older copy back. See `docs/DECISIONS.md`, 63.
///
/// On APFS a copy shares its data with the original, so only saves that change later take space.
public struct SaveBackups: Sendable {
    public struct Backup: Codable, Identifiable, Equatable, Sendable {
        public let id: String
        /// The game in Steam that these saves belong to. Other games have one group with their own name.
        public let name: String
        public let date: Date
        /// Made by a restore, to keep the saves that it replaced.
        public let beforeRestore: Bool
        /// Where the game was. A setup program and the game that it installed share an entry, but not their saves.
        let gameFolder: String
        let files: [SaveFile]
    }

    /// All backups of one game, newest first.
    public struct Group: Identifiable, Equatable, Sendable {
        public let name: String
        public let backups: [Backup]
        public var id: String { name }
    }

    /// Backups kept for each game. The oldest go first.
    static let limit = 20

    private let game: Game
    private let folder: GameFolder

    public init(paths: AppPaths, game: Game) {
        self.game = game
        folder = paths.folder(for: game.id)
    }

    // MARK: Backing up

    /// Copies the saves that differ from their newest backup. Returns the names of the games that got a new one.
    @discardableResult
    public func backUp() throws -> [String] {
        let known = groups()
        var saved: [String] = []
        for (name, files) in currentSaves() {
            let newest = known.first { Self.same($0.name, name) }?.backups.first
            guard try store(files, as: name, unlike: newest, beforeRestore: false) else { continue }
            prune(name)
            saved.append(name)
        }
        return saved.sorted()
    }

    private func store(_ files: [SaveFile], as name: String, unlike newest: Backup?, beforeRestore: Bool) throws -> Bool {
        // Saves that are gone are no reason for a backup. The older ones are what the player needs then.
        guard !files.isEmpty, Set(files) != newest.map({ Set($0.files) }) else { return false }
        let manager = FileManager.default
        let now = Date.now
        let stamp = now.formatted(.verbatim(
            "\(year: .defaultDigits)-\(month: .twoDigits)-\(day: .twoDigits) \(hour: .twoDigits(clock: .twentyFourHour, hourCycle: .zeroBased)).\(minute: .twoDigits).\(second: .twoDigits)",
            locale: Locale(identifier: "en_US_POSIX"), timeZone: .current, calendar: Calendar(identifier: .gregorian)))
        let backup = Backup(
            id: "\(stamp) \(UUID().uuidString.prefix(4))", name: name, date: now, beforeRestore: beforeRestore,
            gameFolder: gameFolder.path, files: files)
        // Moved into place whole, so that an interrupted backup is never offered.
        let partial = folder.backups.appending(path: ".partial-\(UUID().uuidString)", directoryHint: .isDirectory)
        defer { try? manager.removeItem(at: partial) }
        for file in files {
            let copy = partial.appending(path: file.placeInBackup)
            try manager.createDirectory(at: copy.deletingLastPathComponent(), withIntermediateDirectories: true)
            try manager.copyItem(at: url(of: file), to: copy)
        }
        try JSONEncoder().encode(backup).write(to: partial.appending(path: Self.list))
        let place = place(of: backup)
        try manager.createDirectory(at: place.deletingLastPathComponent(), withIntermediateDirectories: true)
        try manager.moveItem(at: partial, to: place)
        return true
    }

    private func prune(_ name: String) {
        let backups = groups().first { Self.same($0.name, name) }?.backups ?? []
        for old in backups.dropFirst(Self.limit) { try? FileManager.default.removeItem(at: place(of: old)) }
    }

    // MARK: Restoring

    /// The backups that can be restored, by name.
    public func groups() -> [Group] {
        var found: [String: [Backup]] = [:]
        for group in Self.children(of: folder.backups) where !group.lastPathComponent.hasPrefix(".partial-") {
            for place in Self.children(of: group) {
                guard let data = try? Data(contentsOf: place.appending(path: Self.list)),
                      let backup = try? JSONDecoder().decode(Backup.self, from: data),
                      backup.id == place.lastPathComponent, backup.gameFolder == gameFolder.path
                else { continue }
                found[group.lastPathComponent, default: []].append(backup)
            }
        }
        return found.map { Group(name: $0, backups: $1.sorted { $0.date > $1.date }) }
            .sorted { $0.name.localizedStandardCompare($1.name) == .orderedAscending }
    }

    /// Makes the saves of one game what they were. The game must not be running. The present saves are backed up first.
    public func restore(_ backup: Backup) throws {
        let manager = FileManager.default
        let source = place(of: backup)
        // Looked at before anything changes, because half a restore is worse than none.
        guard backup.files.allSatisfy({ manager.fileExists(atPath: source.appending(path: $0.placeInBackup).path) }) else {
            throw IronveilError.backupIncomplete
        }
        let present = currentSaves().first { Self.same($0.key, backup.name) }?.value ?? []
        let newest = groups().first { Self.same($0.name, backup.name) }?.backups.first
        _ = try store(present, as: backup.name, unlike: newest, beforeRestore: true)

        for file in backup.files {
            let target = url(of: file), parent = target.deletingLastPathComponent()
            try manager.createDirectory(at: parent, withIntermediateDirectories: true)
            // A game could have put a link in the place of its folder. Never write to where that leads.
            guard Self.isInside(parent, base(of: file.root)) else { throw IronveilError.fileMissing(path: target.path) }
            let copy = parent.appending(path: ".ironveil-restore-\(UUID().uuidString)")
            defer { try? manager.removeItem(at: copy) }
            try manager.copyItem(at: source.appending(path: file.placeInBackup), to: copy)
            guard rename(copy.path, target.path) == 0 else { throw CocoaError(.fileWriteUnknown) }
        }
        // Saves from after the backup go last. macOS takes "SAVE" and "save" for the same folder, so this does, too.
        let restored = Set(backup.files.map(\.key))
        for file in present where !restored.contains(file.key) { try manager.removeItem(at: url(of: file)) }
        prune(backup.name)
    }

    // MARK: Finding saves

    /// Folders of Windows, of Steam's browser, and of parts that many games share. They hold no saves, and mod.io's holds
    /// the player's sign-in.
    private static let ignoredInAppData: Set = [
        "local/temp", "local/microsoft", "locallow/microsoft", "roaming/microsoft", "local/steam", "local/crashdumps",
        "local/d3dscache", "local/nvidia corporation", "local/unrealengine", "local/mod.io", "local/epicgameslauncher",
        "local/unrealenginelauncher",
    ]
    private static let ignoredInUser: Set = [
        "desktop", "downloads", "contacts", "favorites", "links", "searches", "music", "pictures", "videos",
    ]
    /// Names of folders for saves inside a game's own folder. Half-Life has "SAVE", Unreal Engine "SaveGames".
    private static let saveFolders: Set = [
        "save", "saves", "savegame", "savegames", "savedgames", "savedata", "save games", "saved games", "save data",
    ]
    /// How deep to look for them. Unreal Engine's lie three folders deep, and a whole game has too many files.
    private static let depth = 5
    private static let steamGames = "Program Files (x86)/Steam/steamapps/common"
    private static let epicGames = "Program Files/Epic Games"
    private static let list = "backup.json"

    /// The saves as they are now. For Steam, by game, so that restoring one leaves the others alone.
    func currentSaves() -> [String: [SaveFile]] {
        var files: [SaveFile] = []
        switch game.kind {
        case .windows:
            files = userFiles() + saveFolderFiles(.game, "")
        case .steam:
            files = userFiles() + saveFolderFiles(.drive, Self.steamGames)
        case .epic:
            files = userFiles() + saveFolderFiles(.drive, Self.epicGames)
        case .mac:
            break  // it keeps them where its makers want, and Ironveil does not know where
        case .oldMac:
            files = scan(.home, "") { $0.map { $0.lowercased() }.starts(with: ["library", "caches"]) ? .skip : .take }
                + saveFolderFiles(.game, "")
        }
        guard game.kind == .steam else { return files.isEmpty ? [:] : ["Saves": files] }
        var names: [String: String] = [:]
        return Dictionary(grouping: files) { file in
            let name = Self.nameInSteam(of: file)
            return names[name.lowercased()] ?? { names[name.lowercased()] = name; return name }()
        }
    }

    private func userFiles() -> [SaveFile] {
        scan(.drive, "users") { path in
            let parts = path.map { $0.lowercased() }
            if parts[0] == "default" { return .skip }  // Windows copies it for new users
            guard parts.count > 1 else { return .take }
            if parts[0] == "public" { return parts[1] == "documents" ? .take : .skip }
            if Self.ignoredInUser.contains(parts[1]) { return .skip }
            if parts[1] == "appdata", parts.count >= 4, Self.ignoredInAppData.contains("\(parts[2])/\(parts[3])") { return .skip }
            return .take
        }
    }

    private func saveFolderFiles(_ root: SaveFile.Root, _ start: String) -> [SaveFile] {
        guard root != .game || holdsOnlyThisGame else { return [] }
        return scan(root, start) { path in
            if path.dropLast().contains(where: { Self.saveFolders.contains($0.lowercased()) }) { return .take }
            if Self.saveFolders.contains(path.last!.lowercased()) { return .look }
            return path.count > Self.depth ? .skip : .look
        }
    }

    /// The folder where the game itself lies.
    private var gameFolder: URL {
        guard game.kind == .oldMac, !game.startsThroughScript, !SteamLibrary.contains(game.executable) else { return game.sharedFolder }
        return game.executable  // apps lie side by side, so only what is inside this one is its own
    }

    /// Someone may open an .exe right in Downloads. The saves of other games there are none of its business.
    private var holdsOnlyThisGame: Bool {
        let path = gameFolder.standardizedFileURL.path
        let home = URL.homeDirectory.standardizedFileURL
        let shared = [home] + ["Desktop", "Downloads", "Documents", "Applications", "Games"].map { home.appending(path: $0) }
        return !shared.contains { $0.path == path } && !["/", "/Applications", folder.driveC.standardizedFileURL.path].contains(path)
            && gameFolder.deletingLastPathComponent().path != "/Volumes"
    }

    private enum Decision { case take, look, skip }

    /// All files below a folder. `decide` gets the way to each file or folder. `look` goes into a folder without taking files.
    /// Symbolic links are left out: an old Mac game's home has one to the player's own Steam.
    private func scan(_ root: SaveFile.Root, _ start: String, _ decide: ([String]) -> Decision) -> [SaveFile] {
        let top = start.isEmpty ? base(of: root) : base(of: root).appending(path: start)
        guard let entries = FileManager.default.enumerator(atPath: top.path) else { return [] }
        var files: [SaveFile] = []
        while let path = entries.nextObject() as? String {
            guard let attributes = entries.fileAttributes else { continue }
            let decision = decide(path.split(separator: "/").map(String.init))
            switch attributes[.type] as? FileAttributeType {
            case .typeDirectory?:
                if decision == .skip { entries.skipDescendants() }
            case .typeRegular?:
                // Steam's own note in folders that it copies to its cloud is not a save.
                guard decision == .take, !path.lowercased().hasSuffix("steam_autocloud.vdf"), !path.hasSuffix(".DS_Store") else { continue }
                files.append(SaveFile(
                    root: root, path: start.isEmpty ? path : start + "/" + path,
                    size: (attributes[.size] as? NSNumber)?.int64Value ?? 0,
                    modified: (attributes[.modificationDate] as? Date)?.timeIntervalSince1970 ?? 0))
            default: break
            }
        }
        return files
    }

    /// Steam's games share one Windows drive. Which game a file belongs to shows in the folder that the game made for itself.
    static func nameInSteam(of file: SaveFile) -> String {
        let parts = file.path.split(separator: "/").map(String.init)
        let common = steamGames.split(separator: "/").count
        if file.path.hasPrefix(steamGames + "/"), parts.count > common { return parts[common] }
        let own = Array(parts.dropFirst(2))  // without "users" and the user's name
        let shared = [["appdata", "local"], ["appdata", "locallow"], ["appdata", "roaming"], ["documents", "my games"], ["documents"], ["saved games"], []]
        let depth = shared.first { own.map { $0.lowercased() }.starts(with: $0) }!.count
        return own.count > depth + 1 ? own[depth] : "Other saves"
    }

    // MARK: Places

    private func base(of root: SaveFile.Root) -> URL {
        switch root {
        case .drive: folder.driveC
        case .home: folder.home
        case .game: gameFolder
        }
    }

    private func url(of file: SaveFile) -> URL { base(of: file.root).appending(path: file.path) }

    private func place(of backup: Backup) -> URL {
        folder.backups.appending(path: backup.name).appending(path: backup.id, directoryHint: .isDirectory)
    }

    private static func same(_ one: String, _ other: String) -> Bool { one.lowercased() == other.lowercased() }

    private static func isInside(_ url: URL, _ base: URL) -> Bool {
        guard let place = realpath(url.path, nil), let top = realpath(base.path, nil) else { return false }
        defer { free(place); free(top) }
        return (String(cString: place) + "/").hasPrefix(String(cString: top) + "/")
    }

    private static func children(of folder: URL) -> [URL] {
        (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)) ?? []
    }
}

/// One file of a save, with what shows whether it has changed.
struct SaveFile: Codable, Hashable, Sendable {
    enum Root: String, Codable, Sendable {
        /// The game's Windows drive.
        case drive
        /// The home folder of an old Mac game.
        case home
        /// The game's own folder.
        case game
    }

    let root: Root
    let path: String
    let size: Int64
    let modified: Double

    var placeInBackup: String { root.rawValue + "/" + path }
    /// The same for two names that macOS takes for one file.
    var key: String { placeInBackup.lowercased() }
}
