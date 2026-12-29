import Foundation

/// Installs and runs Steam for Windows, which then downloads and starts the player's Windows games itself.
public struct SteamRunner: Runner {
    public enum Stage: Sendable, Equatable {
        case downloading(Double)
        /// Steam loads the rest of itself and shows its own progress in a small window.
        case installing
        case running
    }

    /// What Ironveil brings along for Steam: Valve's installer, and our stand-in for Steam's browser program.
    public struct Parts: Sendable {
        let installer: RuntimeManifest.Part
        /// Built from tools/steam_webhelper.cpp.
        let helper: URL

        public init(installer: RuntimeManifest.Part, helper: URL) {
            self.installer = installer
            self.helper = helper
        }

        /// From the app, or for command-line tools from beside `IRONVEIL_MANIFEST` and from `IRONVEIL_STEAM_HELPER`.
        public static func bundled(environment: [String: String] = ProcessInfo.processInfo.environment) throws -> Parts {
            let manifest = environment["IRONVEIL_MANIFEST"].map {
                URL(filePath: $0).deletingLastPathComponent().appending(path: "steam.json")
            } ?? Bundle.main.url(forResource: "steam", withExtension: "json")
            let helper = environment["IRONVEIL_STEAM_HELPER"].map { URL(filePath: $0) }
                ?? Bundle.main.url(forResource: "steam_webhelper", withExtension: "exe")
            guard let manifest, let helper else { throw IronveilError.manifestMissing }
            return Parts(installer: try JSONDecoder().decode(RuntimeManifest.Part.self, from: Data(contentsOf: manifest)), helper: helper)
        }
    }

    /// Seconds without a word from Steam's updater. Its longest silence was 11 seconds, while it unpacked itself.
    private static let patience = 60.0
    private static let place = "Program Files (x86)/Steam"
    private static let program = #"C:\Program Files (x86)\Steam\steam.exe"#

    private let paths: AppPaths
    private let runtime: Runtime
    private let prefixes: PrefixManager
    private let parts: Parts
    private let download: RuntimeManager.Downloader
    private let stage: @Sendable (Stage) -> Void

    public init(
        paths: AppPaths, runtime: Runtime, prefixes: PrefixManager, parts: Parts,
        stage: @escaping @Sendable (Stage) -> Void = { _ in },
        download: @escaping RuntimeManager.Downloader = RuntimeManager.urlSession
    ) {
        self.paths = paths
        self.runtime = runtime
        self.prefixes = prefixes
        self.parts = parts
        self.download = download
        self.stage = stage
    }

    /// The library entry. Steam lives on a Windows drive of its own, so its place is known before it is installed.
    public static func game(in paths: AppPaths) -> Game {
        let id = UUID()
        return Game(
            id: id, kind: .steam, name: "Steam", executable: paths.folder(for: id).driveC.appending(path: "\(place)/steam.exe"),
            settings: GameSettings(sharpPicture: true))  // Steam is mostly text, and its games keep their own resolution
    }

    public func run(_ game: Game, extraEnvironment: [String: String] = [:]) async throws -> Outcome {
        try await prefixes.prepare(game, runtime: runtime)
        let folder = paths.folder(for: game.id)
        let steam = folder.driveC.appending(path: Self.place, directoryHint: .isDirectory)
        FileManager.default.createFile(atPath: folder.wineLog.path, contents: nil)
        let log = try FileHandle(forWritingTo: folder.wineLog)
        defer { try? log.close() }
        let environment = GameRunner(paths: paths, runtime: runtime, prefixes: prefixes).environment(for: game)
            .merging(extraEnvironment) { _, extra in extra }
        let base = WineEnvironment.base(prefix: folder.prefix)

        if !FileManager.default.fileExists(atPath: game.executable.path) {
            try await install(into: folder, environment: environment, log: log)
        }
        // Steam ends for its updates and does not always come back. A new Steam needs two of them, one after another.
        for _ in 0..<10 {
            try Task.checkCancellation()
            let ready = try placeHelper(in: steam)
            stage(ready ? .running : .installing)
            let begin = SteamLog(steam).length
            // Without this option, Steam puts its own browser program back. It would also skip the first updates.
            let options = (ready ? ["-noverifyfiles"] : []) + game.settings.arguments
            let watcher = Task { try await endWhenStuck(steam, installing: !ready, since: begin, base: base) }
            let status = try await Tool.run(
                runtime.wine, [Self.program] + options, environment: environment, currentDirectory: steam, output: log)
            _ = try await Tool.run(runtime.wineserver, ["-w"], environment: base)
            watcher.cancel()
            let interrupted = (try? await watcher.value) ?? false
            if interrupted || SteamLog(steam).endsWithUpdate(since: begin) { continue }
            // The old Steam of the installer may crash, see `endWhenStuck`. Without an error, the player has closed it.
            if !ready && status != 0 { continue }
            // Programs on this drive are games that Steam has installed, so there is no question to ask about them.
            return Outcome(status: status, newPrograms: [])
        }
        throw IronveilError.steamDidNotStart
    }

    /// Asks Steam to end, so that it can finish what it writes, and ends what is left after a quarter of a minute.
    public func stop(_ game: Game) async throws {
        let folder = paths.folder(for: game.id), base = WineEnvironment.base(prefix: folder.prefix)
        let steam = folder.driveC.appending(path: Self.place, directoryHint: .isDirectory)
        if FileManager.default.fileExists(atPath: browser(of: steam, "steamwebhelper_real.exe").path) {
            await withTaskGroup(of: Void.self) { group in
                group.addTask {
                    _ = try? await Tool.run(runtime.wine, [Self.program, "-shutdown"], environment: base)
                    _ = try? await Tool.run(runtime.wineserver, ["-w"], environment: base)
                }
                group.addTask { try? await Task.sleep(for: .seconds(15)) }
                await group.next()
                _ = try? await Tool.run(runtime.wineserver, ["-k"], environment: base)
                group.cancelAll()
            }
        }
        _ = try await Tool.run(runtime.wineserver, ["-k"], environment: base)
    }

    // MARK: Steps

    private func install(into folder: GameFolder, environment: [String: String], log: FileHandle) async throws {
        let manager = FileManager.default
        stage(.downloading(0))
        let installer = try await PartFetcher(folder: paths.downloads, download: download)
            .fetch(parts.installer) { stage(.downloading($0)) }
        try Task.checkCancellation()
        stage(.installing)
        let copy = folder.driveC.appending(path: "ironveil/SteamSetup.exe")
        try? manager.removeItem(at: copy)
        try manager.copyItem(at: installer, to: copy)
        defer {
            try? manager.removeItem(at: copy)
            try? manager.removeItem(at: installer)
        }
        _ = try await Tool.run(runtime.wine, [#"C:\ironveil\SteamSetup.exe"#, "/S"], environment: environment, output: log)
        _ = try await Tool.run(runtime.wineserver, ["-w"], environment: WineEnvironment.base(prefix: folder.prefix))
        guard manager.fileExists(atPath: folder.driveC.appending(path: "\(Self.place)/steam.exe").path) else {
            throw IronveilError.steamDidNotStart
        }
    }

    private func browser(of steam: URL, _ name: String) -> URL { steam.appending(path: "bin/cef/cef.win64/\(name)") }

    /// Puts our small program in the place of Steam's browser program, which it starts with one more option. Without it,
    /// Steam's windows are black. Returns false while Steam has not loaded its browser yet.
    func placeHelper(in steam: URL) throws -> Bool {
        let manager = FileManager.default
        let used = browser(of: steam, "steamwebhelper.exe"), real = browser(of: steam, "steamwebhelper_real.exe")
        guard manager.fileExists(atPath: used.path) else { return false }
        if manager.contentsEqual(atPath: used.path, andPath: parts.helper.path) { return true }
        // Steam's program has 10 MB. A small one is ours from an older Ironveil, and Steam's own is already beside it.
        let size = try manager.attributesOfItem(atPath: used.path)[.size] as? Int ?? 0
        if size > 5_000_000 {
            try? manager.removeItem(at: real)
            try manager.moveItem(at: used, to: real)
        } else {
            try manager.removeItem(at: used)
        }
        try manager.copyItem(at: parts.helper, to: used)
        return true
    }

    /// Ends Steam in two cases, so that `run` can start it again, and returns true then. Looking at two small files every
    /// three seconds costs nothing beside Steam.
    ///
    /// Steam replaces our program with an update and starts again by itself, with black windows.
    ///
    /// The installer brings an old Steam for 32 bits, which then loads the one for 64 bits. A fault in Rosetta stops such
    /// programs by chance, see docs/DECISIONS.md, 46. While it works, it writes to its log every second. It goes on from
    /// what it has already loaded.
    private func endWhenStuck(_ steam: URL, installing: Bool, since begin: Int, base: [String: String]) async throws -> Bool {
        let start = Date.now
        while true {
            try await Task.sleep(for: .seconds(3))
            if installing, Date.now.timeIntervalSince(max(start, SteamLog(steam).changed)) > Self.patience {
                _ = try await Tool.run(runtime.wineserver, ["-k"], environment: base)
                return true
            }
            let used = browser(of: steam, "steamwebhelper.exe")
            guard FileManager.default.fileExists(atPath: used.path),
                  !FileManager.default.contentsEqual(atPath: used.path, andPath: parts.helper.path),
                  SteamLog(steam).hasFinishedUpdate(since: begin)
            else { continue }
            _ = try await Tool.run(runtime.wineserver, ["-k"], environment: base)
            return true
        }
    }
}

/// Reads what Steam's updater says about itself.
struct SteamLog {
    private let url: URL

    init(_ steam: URL) { url = steam.appending(path: "logs/bootstrap_log.txt") }

    var changed: Date {
        // Made new for every question, because a URL keeps the first answer.
        (try? FileManager.default.attributesOfItem(atPath: url.path)[.modificationDate] as? Date) ?? .distantPast
    }

    var length: Int { (try? FileManager.default.attributesOfItem(atPath: url.path)[.size] as? Int) ?? 0 }

    private func text(since begin: Int) -> String {
        guard let file = try? FileHandle(forReadingFrom: url) else { return "" }
        defer { try? file.close() }
        // Steam begins a new file when the old one gets long.
        try? file.seek(toOffset: UInt64(length < begin ? 0 : begin))
        return String(decoding: (try? file.readToEnd()) ?? Data(), as: UTF8.self)
    }

    private static let finished = "Update complete, launching Steam", started = "Startup - Steam Client launched"

    func hasFinishedUpdate(since begin: Int) -> Bool { text(since: begin).contains(Self.finished) }

    /// Whether Steam ended for an update and did not start again.
    func endsWithUpdate(since begin: Int) -> Bool {
        let text = text(since: begin)
        guard let update = text.range(of: Self.finished, options: .backwards) else { return false }
        return text.range(of: Self.started, range: update.upperBound..<text.endIndex) == nil
    }
}
