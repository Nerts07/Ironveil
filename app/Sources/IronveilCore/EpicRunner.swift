import Foundation

/// Installs and runs the Epic Games launcher for Windows, which then downloads and starts the player's games itself.
///
/// It needs none of the help that Steam needs: its windows are right from the start, and it opens again by itself after its updates.
public struct EpicRunner: Runner {
    public typealias Stage = SteamRunner.Stage

    private static let place = "Program Files/Epic Games/Launcher/Portal/Binaries/Win64"
    private static let program = "EpicGamesLauncher.exe"
    /// Seconds for its polite end. It needed 8 of them.
    private static let patience = 20.0

    private let paths: AppPaths
    private let runtime: Runtime
    private let prefixes: PrefixManager
    private let installer: RuntimeManifest.Part
    private let download: RuntimeManager.Downloader
    private let stage: @Sendable (Stage) -> Void

    public init(
        paths: AppPaths, runtime: Runtime, prefixes: PrefixManager, installer: RuntimeManifest.Part,
        stage: @escaping @Sendable (Stage) -> Void = { _ in }, download: @escaping RuntimeManager.Downloader = RuntimeManager.urlSession
    ) {
        (self.paths, self.runtime, self.prefixes) = (paths, runtime, prefixes)
        (self.installer, self.stage, self.download) = (installer, stage, download)
    }

    /// Epic's own installer in one fixed version. The launcher then brings itself up to date.
    public static func bundledInstaller(environment: [String: String] = ProcessInfo.processInfo.environment) throws -> RuntimeManifest.Part {
        let beside = environment["IRONVEIL_MANIFEST"].map { URL(filePath: $0).deletingLastPathComponent().appending(path: "epic.json") }
        guard let url = beside ?? Bundle.main.url(forResource: "epic", withExtension: "json") else { throw IronveilError.manifestMissing }
        return try JSONDecoder().decode(RuntimeManifest.Part.self, from: Data(contentsOf: url))
    }

    /// The library entry. Like Steam, it lives on a Windows drive of its own, so its place is known before it is installed.
    public static func game(in paths: AppPaths) -> Game {
        let id = UUID()
        return Game(
            id: id, kind: .epic, name: "Epic Games", executable: paths.folder(for: id).driveC.appending(path: "\(place)/\(program)"),
            settings: GameSettings(sharpPicture: true))  // it is mostly text, and its games keep their own resolution
    }

    public func run(_ game: Game, extraEnvironment: [String: String] = [:]) async throws -> Outcome {
        try await prefixes.prepare(game, runtime: runtime)
        runtime.showFunctionKeysOnTouchBar()
        let folder = paths.folder(for: game.id)
        FileManager.default.createFile(atPath: folder.wineLog.path, contents: nil)
        let log = try FileHandle(forWritingTo: folder.wineLog)
        defer { try? log.close() }
        let runner = GameRunner(paths: paths, runtime: runtime, prefixes: prefixes)
        let environment = runner.environment(for: game)
            .merging(await ControllerStore(paths: paths).environment(for: runtime)) { _, new in new }
            .merging(extraEnvironment) { _, extra in extra }
        if !FileManager.default.fileExists(atPath: game.executable.path) {
            try await install(game, into: folder, environment: environment, log: log)
        }
        try Task.checkCancellation()
        stage(.running)
        let status = try await Tool.run(
            runner.starter(for: game), [try runner.windowsPath(of: game)] + game.settings.arguments, environment: environment,
            currentDirectory: game.executable.deletingLastPathComponent(), output: log)
        // After an update, it ends and comes back. Wine's server only ends after the last program, so this waits for all of them.
        _ = try await Tool.run(runtime.wineserver, ["-w"], environment: WineEnvironment.base(prefix: folder.prefix))
        // Programs on this drive are games that Epic has installed, so there is no question to ask about them.
        return Outcome(status: status, newPrograms: [])
    }

    private func install(_ game: Game, into folder: GameFolder, environment: [String: String], log: FileHandle) async throws {
        let manager = FileManager.default
        stage(.downloading(0))
        let file = try await PartFetcher(folder: paths.downloads, download: download).fetch(installer) { stage(.downloading($0)) }
        try Task.checkCancellation()
        stage(.installing)
        let copy = folder.driveC.appending(path: "ironveil/\(installer.file)")
        try? manager.removeItem(at: copy)
        try manager.copyItem(at: file, to: copy)
        defer {
            try? manager.removeItem(at: copy)
            try? manager.removeItem(at: file)
        }
        // Without questions. It takes less than a minute.
        _ = try await Tool.run(runtime.wine, ["msiexec", "/i", #"C:\ironveil\"# + installer.file, "/qn"], environment: environment, output: log)
        _ = try await Tool.run(runtime.wineserver, ["-w"], environment: WineEnvironment.base(prefix: folder.prefix))
        guard manager.fileExists(atPath: game.executable.path) else { throw IronveilError.epicNotInstalled }
    }

    /// Asks the launcher to end, as with "Exit" in its own menu, and then ends what is left, such as a game.
    public func stop(_ game: Game) async throws {
        let base = WineEnvironment.base(prefix: paths.folder(for: game.id).prefix)
        if FileManager.default.fileExists(atPath: game.executable.path) {
            await withTaskGroup(of: Void.self) { group in
                group.addTask {
                    _ = try? await Tool.run(runtime.wine, ["taskkill", "/IM", Self.program], environment: base)
                    _ = try? await Tool.run(runtime.wineserver, ["-w"], environment: base)
                }
                group.addTask { try? await Task.sleep(for: .seconds(Self.patience)) }
                await group.next()
                _ = try? await Tool.run(runtime.wineserver, ["-k"], environment: base)
                group.cancelAll()
            }
        }
        _ = try await Tool.run(runtime.wineserver, ["-k"], environment: base)
    }
}
