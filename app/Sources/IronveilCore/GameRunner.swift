import Foundation

/// Starts and stops one kind of game.
public protocol Runner: Sendable {
    /// Returns once every process of the game has ended, also when a launcher started the real game and closed.
    func run(_ game: Game, extraEnvironment: [String: String]) async throws -> Outcome
    /// Ends every process of this game, and of no other.
    func stop(_ game: Game) async throws
}

public struct Outcome: Sendable {
    public let status: Int32
    /// Programs that appeared on the game's C: drive while it ran, which means it was a setup program.
    public let newPrograms: Set<URL>
}

/// Runs Windows games with Wine.
public struct GameRunner: Runner {
    /// Metal's pipeline cache for all games together, in MB. Mullion's own default is 8192, too much for a 256 GB Mac.
    static let metalCacheLimit = 1024

    private let paths: AppPaths
    private let runtime: Runtime
    private let prefixes: PrefixManager

    public init(paths: AppPaths, runtime: Runtime, prefixes: PrefixManager) {
        self.paths = paths
        self.runtime = runtime
        self.prefixes = prefixes
    }

    public func run(_ game: Game, extraEnvironment: [String: String] = [:]) async throws -> Outcome {
        guard FileManager.default.fileExists(atPath: game.executable.path) else {
            throw IronveilError.fileMissing(path: game.executable.path)
        }
        try await prefixes.prepare(game, runtime: runtime)
        runtime.showFunctionKeysOnTouchBar()
        let folder = paths.folder(for: game.id)
        // Looked up after the prefix exists, because Wine's own programs are not new.
        let before = InstalledPrograms.find(in: folder)
        FileManager.default.createFile(atPath: folder.wineLog.path, contents: nil)
        let log = try FileHandle(forWritingTo: folder.wineLog)
        defer { try? log.close() }

        let environment = environment(for: game)
            .merging(await ControllerStore(paths: paths).environment(for: runtime)) { _, new in new }
            .merging(extraEnvironment) { _, extra in extra }
        let status = try await Tool.run(
            starter(for: game), [try windowsPath(of: game)] + game.startArguments, environment: environment,
            currentDirectory: game.executable.deletingLastPathComponent(), output: log)
        // A launcher may start the real game and close. The server ends only after the last Windows process.
        _ = try await Tool.run(runtime.wineserver, ["-w"], environment: WineEnvironment.base(prefix: folder.prefix))
        return Outcome(status: status, newPrograms: InstalledPrograms.find(in: folder).subtracting(before))
    }

    public func stop(_ game: Game) async throws {
        let environment = WineEnvironment.base(prefix: paths.folder(for: game.id).prefix)
        _ = try await Tool.run(runtime.wineserver, ["-k"], environment: environment)
    }

    func environment(for game: Game) -> [String: String] {
        let folder = paths.folder(for: game.id)
        var environment = WineEnvironment.base(prefix: folder.prefix)
        environment["MULLION_CONFIG_FILE"] = #"C:\ironveil\mullion.conf"#
        environment["MULLION_LOG_PATH"] = #"C:\ironveil\logs"#
        environment["MULLION_LOG_LEVEL"] = "warn"
        environment["MULLION_SHADER_CACHE_PATH"] = folder.shaderCache.path
        environment["MULLION_METAL_CACHE_LIMIT"] = String(Self.metalCacheLimit)
        environment["ROSETTA_ADVERTISE_AVX"] = "1"  // many recent games refuse to start without AVX
        environment.merge(PerformanceDisplay.environment(for: game, in: paths)) { own, _ in own }
        environment["IRONVEIL_GAME_KEYS"] = InsertedLibrary.gameKeys.install(from: InsertedLibrary.gameKeys.bundled(), in: paths)
        environment["IRONVEIL_GL_PACE"] = InsertedLibrary.glPace.install(from: InsertedLibrary.glPace.bundled(), in: paths)
        environment["IRONVEIL_FRAME_RATE"] = game.settings.frameCap.map(String.init)
        if runtime.isARM {
            // Two programs draw here, one for DirectX 10 and 11 and one for 12. Both understand the same settings.
            for (name, value) in [
                ("CONFIG_FILE", #"C:\ironveil\mullion.conf"#), ("SHADER_CACHE_PATH", folder.shaderCache.appending(path: "arm64").path),
            ] {
                environment["DXMT_\(name)"] = value
                environment["MULLION_\(name)"] = value
            }
            environment.merge(ArmDriver.environment(for: game, in: paths, runtime: runtime.id)) { own, _ in own }
            return environment
        }
        environment.merge(AppName.environment(for: game, in: paths)) { own, _ in own }
        KeepMode.add(to: &environment, in: paths)
        LessLag.add(to: &environment, for: game, in: paths)
        return environment
    }

    /// The program that runs the game's first process.
    func starter(for game: Game) -> URL { runtime.isARM ? ArmDriver.starter(runtime.wine, for: game, in: paths, runtime: runtime.id) : runtime.wine }

    /// The path as the game sees it: C: for files inside its prefix, G: for its folder on the Mac.
    func windowsPath(of game: Game) throws -> String {
        let executable = game.executable.standardizedFileURL.path
        let drives = [
            ("C:", paths.folder(for: game.id).driveC.standardizedFileURL.path),
            ("G:", game.sharedFolder.standardizedFileURL.path),
        ]
        for (drive, folder) in drives {
            let start = folder.hasSuffix("/") ? folder : folder + "/"
            guard executable.hasPrefix(start) else { continue }
            return drive + "\\" + executable.dropFirst(start.count).replacingOccurrences(of: "/", with: "\\")
        }
        throw IronveilError.fileMissing(path: executable)
    }
}
