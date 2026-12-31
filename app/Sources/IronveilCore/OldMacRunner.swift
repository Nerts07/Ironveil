import Darwin
import Foundation

/// 32Silicon, a separate program that runs apps for 32-bit Intel Macs. It is downloaded with the first such game.
public struct OldMacRuntime: Sendable {
    public let paths: AppPaths
    let part: RuntimeManifest.Part
    private let downloader: RuntimeManager.Downloader
    private let installs = JoinedWork()

    public init(
        paths: AppPaths, part: RuntimeManifest.Part, download: @escaping RuntimeManager.Downloader = RuntimeManager.urlSession
    ) {
        self.paths = paths
        self.part = part
        downloader = download
    }

    /// The app carries the pinned version as a resource. Command-line tools find it beside `IRONVEIL_MANIFEST`.
    public static func bundledPart(
        environment: [String: String] = ProcessInfo.processInfo.environment
    ) throws -> RuntimeManifest.Part {
        let beside = environment["IRONVEIL_MANIFEST"].map {
            URL(filePath: $0).deletingLastPathComponent().appending(path: "mac32.json")
        }
        guard let url = beside ?? Bundle.main.url(forResource: "mac32", withExtension: "json") else {
            throw IronveilError.manifestMissing
        }
        return try JSONDecoder().decode(RuntimeManifest.Part.self, from: Data(contentsOf: url))
    }

    var version: String { part.version }
    public var folderName: String { "32silicon-\(part.version)" }
    private var url: URL { paths.runtimes.appending(path: folderName, directoryHint: .isDirectory) }
    private var programs: URL { url.appending(path: "32Silicon.app/Contents/Resources/Runtime", directoryHint: .isDirectory) }

    /// The folder with the program and its libraries, or nil when it still has to be downloaded.
    public var installed: URL? {
        // The folder is moved into place whole, so a file in it proves that all of it is there.
        FileManager.default.isExecutableFile(atPath: programs.appending(path: "32silicon").path) ? programs : nil
    }

    public func install(progress: @escaping @Sendable (Double) -> Void = { _ in }) async throws -> URL {
        if let installed { return installed }
        return try await installs.join(url) { try await download(progress: progress) }
    }

    private func download(progress: @escaping @Sendable (Double) -> Void) async throws -> URL {
        let manager = FileManager.default
        let archive = try await PartFetcher(folder: paths.downloads, download: downloader).fetch(part, progress: progress)
        let staging = paths.runtimes.appending(path: ".staging-\(UUID().uuidString)", directoryHint: .isDirectory)
        try manager.createDirectory(at: staging, withIntermediateDirectories: true)
        defer { try? manager.removeItem(at: staging) }
        let status = try await Tool.run(URL(filePath: "/usr/bin/ditto"), ["-x", "-k", archive.path, staging.path])
        // Another copy of Ironveil may have finished first. Its files are just as good.
        if status == 0, !manager.fileExists(atPath: url.path) { try manager.moveItem(at: staging, to: url) }
        guard let installed else { throw IronveilError.damagedArchive(file: part.file) }
        try? manager.removeItem(at: archive)
        return installed
    }
}

/// Lets two games that start together wait for one download instead of making two. An actor, because each starts on its own.
private actor JoinedWork {
    private var running: [URL: Task<URL, Error>] = [:]

    func join(_ key: URL, _ work: @escaping @Sendable () async throws -> URL) async throws -> URL {
        if let task = running[key] { return try await task.value }
        let task = Task { try await work() }
        running[key] = task
        defer { running[key] = nil }
        return try await task.value
    }
}

/// Runs old Mac games with 32Silicon.
public struct OldMacRunner: Runner {
    private let paths: AppPaths
    private let runtime: OldMacRuntime
    private let progress: @Sendable (Double) -> Void
    private let configure: @Sendable (String) -> Void

    /// `progress` reports the download of 32Silicon from 0 to 1. `configure` gets the name of the game's program before a
    /// start. It writes into the player's own Library, so tests replace it.
    public init(
        paths: AppPaths, runtime: OldMacRuntime, progress: @escaping @Sendable (Double) -> Void = { _ in },
        configure: @escaping @Sendable (String) -> Void = OldMacRunner.turnOffAccentMenu
    ) {
        self.paths = paths
        self.runtime = runtime
        self.progress = progress
        self.configure = configure
    }

    public func run(_ game: Game, extraEnvironment: [String: String] = [:]) async throws -> Outcome {
        guard FileManager.default.fileExists(atPath: game.executable.path) else {
            throw IronveilError.fileMissing(path: game.executable.path)
        }
        let script = game.startsThroughScript ? try StartScript(game.executable) : nil
        let programs = try await runtime.install(progress: progress)
        try Task.checkCancellation()  // the player may have changed their mind during the download
        let folder = paths.folder(for: game.id)
        let player = try preparePlayer(for: game, from: programs)
        try prepareHome(for: game)
        configure(player.lastPathComponent)
        try FileManager.default.createDirectory(at: folder.logs, withIntermediateDirectories: true)
        FileManager.default.createFile(atPath: folder.macLog.path, contents: nil)
        let log = try FileHandle(forWritingTo: folder.macLog)
        defer { try? log.close() }

        var environment = environment(for: game)
        LessLag.add(to: &environment, for: game, in: paths)
        environment.merge(PerformanceDisplay.environment(for: game, in: paths)) { own, _ in own }
        environment.merge(extraEnvironment) { _, extra in extra }
        var program = player, arguments = [game.executable.path] + game.settings.arguments
        if let script {
            environment[StartScript.playerVariable] = player.path
            environment[StartScript.librariesVariable] = environment.removeValue(forKey: "DYLD_INSERT_LIBRARIES")
            // After its text, the shell expects the name of the script. The script finds the game's folder with it.
            program = URL(filePath: "/bin/bash")
            arguments = ["-c", script.text] + arguments
        }
        let status = try await Tool.run(
            program, arguments, environment: environment,
            currentDirectory: game.executable.deletingLastPathComponent(), output: log)
        await GameProcesses.waitUntilGone(below: folder.player)
        return Outcome(status: status, newPrograms: [])
    }

    public func stop(_ game: Game) async throws {
        await GameProcesses.end(below: paths.folder(for: game.id).player)
    }

    /// macOS offers letters with accents while a letter key is held. In a game, that key means to walk. Many games turn the
    /// menu off themselves, but 32Silicon keeps their request to itself. macOS reads it under the name of the program, so
    /// this changes nothing for other apps.
    public static func turnOffAccentMenu(for program: String) {
        CFPreferencesSetAppValue("ApplePressAndHoldEnabled" as CFString, kCFBooleanFalse, program as CFString)
        CFPreferencesAppSynchronize(program as CFString)
    }

    /// Settings that macOS keeps outside the game's own home folder, because it asks no program where its home is.
    public func removeSettings(of game: Game, in preferences: URL = .libraryDirectory.appending(path: "Preferences")) {
        // Only the file. macOS answers `removePersistentDomain` by writing an empty file a moment later. What it still
        // remembers does not matter, because no other game ever gets this name.
        try? FileManager.default.removeItem(at: preferences.appending(path: Self.playerName(for: game) + ".plist"))
    }

    /// Gives the game a copy of 32Silicon under a name of its own. The copy shares its data with the original, so it
    /// takes almost no space. It serves two purposes. macOS files some settings under the name of the running program, so
    /// two games would share them. And a launcher may start the real game as a process with no other sign of where it
    /// came from, so Ironveil finds the processes of a game by the path of their program.
    func preparePlayer(for game: Game, from programs: URL) throws -> URL {
        let manager = FileManager.default
        let folder = paths.folder(for: game.id).player.appending(path: runtime.version, directoryHint: .isDirectory)
        let player = folder.appending(path: Self.playerName(for: game))
        if manager.isExecutableFile(atPath: player.path) { return player }
        try? manager.removeItem(at: folder.deletingLastPathComponent())  // a copy of an older version
        let partial = paths.folder(for: game.id).url
            .appending(path: ".player-\(UUID().uuidString)/\(runtime.version)", directoryHint: .isDirectory)
        defer { try? manager.removeItem(at: partial.deletingLastPathComponent()) }
        try manager.createDirectory(at: partial, withIntermediateDirectories: true)
        try manager.copyItem(at: programs.appending(path: "i386"), to: partial.appending(path: "i386"))
        try manager.copyItem(at: programs.appending(path: "32silicon"), to: partial.appending(path: player.lastPathComponent))
        try manager.moveItem(at: partial.deletingLastPathComponent(), to: folder.deletingLastPathComponent())
        return player
    }

    /// Whether a Mac program is an old Mac game. Each of them runs from its own copy of 32Silicon.
    public static func isGame(_ program: URL, in paths: AppPaths) -> Bool {
        let games = paths.games.resolvingSymlinksInPath().pathComponents, program = program.resolvingSymlinksInPath().pathComponents
        // games/<id>/player/<version>/<name>
        guard program.count > games.count + 2, program.starts(with: games) else { return false }
        return program[games.count + 1] == paths.folder(for: UUID()).player.lastPathComponent
    }

    /// Activity Monitor shows this name. It comes from the file, because the player may rename the game in Ironveil.
    static func playerName(for game: Game) -> String {
        // Every start script of an engine has the same name, so there the game's folder tells more.
        let source = game.startsThroughScript ? game.executable.deletingLastPathComponent() : game.executable.deletingPathExtension()
        let file = ShortcutBuilder.fileName(for: source.lastPathComponent)
        return "\(file.prefix(40)) (\(game.id.uuidString.prefix(8)))"
    }

    /// Old games expect the folders of a real home. Theirs is empty at first, so nothing of the player's own is in it.
    private func prepareHome(for game: Game) throws {
        let manager = FileManager.default
        let home = paths.folder(for: game.id).home
        for path in ["Documents", "Desktop", "Library/Application Support", "Library/Caches", "Library/Preferences"] {
            try manager.createDirectory(at: home.appending(path: path), withIntermediateDirectories: true)
        }
        // A game from Steam talks to the Steam that the player is signed in to, and looks for it in its home.
        guard SteamLibrary.contains(game.executable) else { return }
        let link = home.appending(path: "Library/Application Support/Steam")
        if (try? manager.destinationOfSymbolicLink(atPath: link.path)) == nil {
            try manager.createSymbolicLink(at: link, withDestinationURL: SteamLibrary.standardRoot)
        }
    }

    func environment(for game: Game) -> [String: String] {
        var environment = CleanEnvironment.base()
        environment["HOME"] = paths.folder(for: game.id).home.path
        if game.startsThroughScript, let entry = SteamLibrary.entry(for: game.executable) {
            // Steam sets these when it starts a game. The game tells Steam with them which one it is, and Steam then
            // checks that the player owns it.
            environment["SteamAppId"] = entry.id
            environment["SteamGameId"] = entry.id
        }
        return environment
    }
}

/// Finds running programs by the folder that their file is in.
enum GameProcesses {
    static func running(below folder: URL) -> [pid_t] {
        // The system reports real paths, without symbolic links.
        guard let real = realpath(folder.path, nil) else { return [] }
        defer { free(real) }
        let start = String(cString: real) + "/"
        var pids = [pid_t](repeating: 0, count: Int(proc_listallpids(nil, 0)) + 64)
        let count = proc_listallpids(&pids, Int32(pids.count * MemoryLayout<pid_t>.stride))
        return pids.prefix(max(0, Int(count))).filter { pid in
            var path = [CChar](repeating: 0, count: 4 * Int(MAXPATHLEN))
            guard pid > 0, proc_pidpath(pid, &path, UInt32(path.count)) > 0 else { return false }
            return path.withUnsafeBufferPointer { String(cString: $0.baseAddress!) }.hasPrefix(start)
        }
    }

    static func waitUntilGone(below folder: URL) async {
        while let pid = running(below: folder).first { await exit(of: pid) }
    }

    /// Asks every program to end, which lets a game save its settings, and forces those that do not.
    static func end(below folder: URL) async {
        for attempt in 0..<50 {
            let pids = running(below: folder)
            if pids.isEmpty { return }
            if attempt == 0 { for pid in pids { kill(pid, SIGTERM) } }
            if attempt >= 30 { for pid in pids { kill(pid, SIGKILL) } }
            try? await Task.sleep(for: .milliseconds(100))
        }
    }

    /// The system reports the end, so waiting takes no CPU time. A look every ten seconds covers an end that came
    /// just before the system was asked.
    private static func exit(of pid: pid_t) async {
        await withCheckedContinuation { (continuation: CheckedContinuation<Void, Never>) in
            let source = DispatchSource.makeProcessSource(
                identifier: pid, eventMask: .exit, queue: .global(qos: .utility))
            source.setEventHandler { source.cancel() }
            source.setCancelHandler { continuation.resume() }  // runs once, however often it is cancelled
            source.activate()
            DispatchQueue.global(qos: .utility).asyncAfter(deadline: .now() + 10) { source.cancel() }
        }
    }
}

/// Reads which games Steam for Mac has installed. It never changes anything of Steam.
public enum SteamLibrary {
    static let standardRoot = URL.applicationSupportDirectory.appending(path: "Steam", directoryHint: .isDirectory)

    static func contains(_ app: URL) -> Bool {
        app.standardizedFileURL.path.contains("/steamapps/common/")
    }

    /// What Steam has noted about a game that it installed.
    struct Entry: Equatable {
        let id: String
        let name: String
    }

    /// Steam's entry for a file of a game. Several games can share a folder: Half-Life's also holds Blue Shift and
    /// Counter-Strike. Then it is the one that the folder is named after, because its script starts that one.
    static func entry(for file: URL) -> Entry? {
        let parts = file.standardizedFileURL.pathComponents
        guard let common = parts.indices.dropFirst().first(where: { parts[$0] == "common" && parts[$0 - 1] == "steamapps" }),
              common + 2 < parts.count else { return nil }
        let folder = parts[common + 1].lowercased()
        let entries = children(of: URL(filePath: NSString.path(withComponents: Array(parts[..<common])))).compactMap { note -> Entry? in
            guard note.pathExtension == "acf", let text = try? String(contentsOf: note, encoding: .utf8),
                  let id = text.firstMatch(of: /"appid"\s+"(\d+)"/), let name = text.firstMatch(of: /"name"\s+"([^"]+)"/),
                  let place = text.firstMatch(of: /"installdir"\s+"([^"]+)"/), place.1.lowercased() == folder
            else { return nil }
            return Entry(id: String(id.1), name: String(name.1))
        }
        return entries.first { $0.name.lowercased() == folder } ?? (entries.count == 1 ? entries[0] : nil)
    }

    /// The small picture that Steam shows in its list. Its name is a checksum, and the larger ones have real names.
    static func icon(of entry: Entry, root: URL = standardRoot) -> Data? {
        children(of: root.appending(path: "appcache/librarycache/\(entry.id)"))
            .first { $0.lastPathComponent.wholeMatch(of: /[0-9a-f]{40}\.jpg/) != nil }.flatMap { try? Data(contentsOf: $0) }
    }

    /// The games for 32-bit Macs in all of Steam's library folders, also on other disks.
    public static func oldMacGames() -> [Game] { oldMacGames(root: standardRoot) }

    static func oldMacGames(root: URL) -> [Game] {
        let list = (try? String(contentsOf: root.appending(path: "steamapps/libraryfolders.vdf"), encoding: .utf8)) ?? ""
        let folders = list.matches(of: /"path"\s+"((?:[^"\\]|\\.)*)"/).map {
            String($0.1).replacing("\\\\", with: "\\")
        }
        let roots = Set([root.standardizedFileURL.path] + folders)
        let games = roots.flatMap { path in
            children(of: URL(filePath: path).appending(path: "steamapps/common"))
        }
        // An app lies in the game's folder, or one folder deeper. A start script lies beside the program that it starts.
        let files = games.flatMap { game in
            let inside = children(of: game)
            return inside.filter { ["app", "sh"].contains($0.pathExtension) }
                + inside.filter { $0.pathExtension != "app" }.flatMap(children).filter { $0.pathExtension == "app" }
        }
        return files.compactMap { try? Game.open($0).game }.sorted { $0.executable.path < $1.executable.path }
    }

    private static func children(of folder: URL) -> [URL] {
        (try? FileManager.default.contentsOfDirectory(
            at: folder, includingPropertiesForKeys: nil, options: .skipsHiddenFiles)) ?? []
    }
}
