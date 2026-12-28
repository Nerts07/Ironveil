import AppKit
import IronveilCore
import Observation

/// The state behind the window. Everything here runs on the main thread. Slow work happens in the core library.
@MainActor @Observable
final class AppModel {
    enum Setup: Equatable {
        case ready
        case needed
        case downloading(Double)
        case installing
    }

    struct Problem: Identifiable {
        let id = UUID()
        let title: String
        let message: String
        var log: URL?
    }

    /// A game the player opened for the first time and has not yet agreed to run.
    struct Request: Identifiable {
        let game: Game
        let icon: Data?
        var id: UUID { game.id }
    }

    /// New programs that a setup program left behind.
    struct Choice: Identifiable {
        let game: Game
        let programs: [URL]
        var id: UUID { game.id }
    }

    /// The old Mac games that Steam has installed, while their list is open.
    struct SteamGames: Identifiable {
        let id = UUID()
        let apps: [URL]
    }

    private(set) var games: [Game] = []
    private(set) var running: Set<UUID> = []
    /// The download for Windows games.
    private(set) var setup = Setup.needed
    /// What a game waits for before it starts. The share goes from 0 to 1, and is nil when nobody knows it.
    struct Wait {
        let text: String
        var share: Double?
    }

    private(set) var waits: [UUID: Wait] = [:]
    var problem: Problem?
    var request: Request?
    var choice: Choice?
    var steamGames: SteamGames?
    /// The question before Steam for Windows is added.
    var asksForSteam = false

    /// Called when the last game has ended.
    @ObservationIgnored var onIdle: () -> Void = {}

    @ObservationIgnored let paths: AppPaths
    @ObservationIgnored private let store: LibraryStore
    @ObservationIgnored private let prefixes: PrefixManager
    @ObservationIgnored private let shortcuts: ShortcutBuilder
    @ObservationIgnored private var manager: RuntimeManager?
    @ObservationIgnored private var oldMac: OldMacRuntime?
    @ObservationIgnored private var stopped: Set<UUID> = []
    @ObservationIgnored private var tasks: [UUID: Task<Void, Never>] = [:]
    @ObservationIgnored private var icons: [UUID: NSImage] = [:]

    init(paths: AppPaths = .standard(), shortcuts: ShortcutBuilder = ShortcutBuilder()) {
        self.paths = paths
        self.shortcuts = shortcuts
        store = LibraryStore(url: paths.library)
        prefixes = PrefixManager(paths: paths)
        do {
            games = try store.load()
            let manager = RuntimeManager(paths: paths, manifest: try .bundled())
            self.manager = manager
            oldMac = OldMacRuntime(paths: paths, part: try OldMacRuntime.bundledPart())
            if let runtime = manager.installed {
                // Everything is downloaded, but an earlier setup may have been interrupted before its last step.
                if prefixes.hasTemplate(for: runtime) { setup = .ready } else { installRuntime() }
            }
        } catch {
            report("Ironveil could not start properly", error)
        }
    }

    // MARK: Setup

    func installRuntime() {
        guard setup == .needed, let manager else { return }
        setup = manager.installed == nil ? .downloading(0) : .installing
        Task {
            do {
                let runtime = try await manager.install { progress in
                    Task { @MainActor in self.show(progress) }
                }
                setup = .installing
                try await prefixes.prepareTemplate(for: runtime)
                setup = .ready
            } catch {
                setup = .needed
                report("Setup did not finish", error)
            }
        }
    }

    private func show(_ progress: RuntimeManager.Progress) {
        // Reports arrive late and out of order, so never move backwards.
        switch (setup, progress) {
        case (.downloading(let old), .downloading(let new)): setup = .downloading(max(old, new))
        case (.downloading, .installing): setup = .installing
        default: break
        }
    }

    // MARK: Opening and playing

    /// Whether Ironveil opens this kind of file.
    static func canOpen(_ url: URL) -> Bool { ["exe", "app"].contains(url.pathExtension.lowercased()) }

    /// Opens an .exe or an old Mac app from Finder, the Open panel or a drop.
    func open(_ url: URL) {
        // Compared as text, because a Mac app is a folder, whose URL may end with a slash.
        if let known = games.first(where: { $0.executable.path == url.standardizedFileURL.path }) { return play(known) }
        do {
            let (game, icon) = try Game.open(url)
            request = Request(game: game, icon: icon)
        } catch {
            report("\(url.lastPathComponent) cannot be opened", error)
        }
    }

    var steam: Game? { games.first { $0.kind == .steam } }

    /// Starts Steam for Windows, or asks before it is added.
    func openSteam() {
        if let steam { play(steam) } else { asksForSteam = true }
    }

    /// The player agreed to add Steam. Its icon comes with it, so there is none until it is installed.
    func addSteam() {
        asksForSteam = false
        guard steam == nil else { return }
        do {
            let game = SteamRunner.game(in: paths)
            games.append(game)
            try store.save(games)
            play(game)
        } catch {
            report("Steam could not be added", error)
        }
    }

    private func addIconOfSteam(_ game: Game) {
        let icon = paths.folder(for: game.id).icon
        guard !FileManager.default.fileExists(atPath: icon.path),
              let data = try? ExeInspector.inspect(game.executable).icon
        else { return }
        try? data.write(to: icon)
    }

    /// The player agreed to run a new program.
    func accept(_ request: Request) {
        self.request = nil
        let folder = paths.folder(for: request.game.id)
        do {
            try FileManager.default.createDirectory(at: folder.url, withIntermediateDirectories: true)
            try request.icon?.write(to: folder.icon)
            games.append(request.game)
            try store.save(games)
            play(request.game)
        } catch {
            report("\(request.game.name) could not be added", error)
        }
    }

    /// Starts a game by id, as a shortcut does. Only games already in the library can start this way.
    func play(id: UUID) {
        if let game = games.first(where: { $0.id == id }) {
            play(game)
        } else {
            problem = Problem(title: "This game is no longer in Ironveil", message: "Open it in Ironveil again to add it.")
        }
    }

    /// Nil while the download that this kind of game needs is missing. Old Mac games fetch theirs by themselves.
    private func runner(for game: Game) -> (any Runner)? {
        switch game.kind {
        case .windows:
            guard setup == .ready, let runtime = manager?.installed else { return nil }
            return GameRunner(paths: paths, runtime: runtime, prefixes: prefixes)
        case .oldMac:
            return oldMac.map { runtime in
                OldMacRunner(paths: paths, runtime: runtime) { value in
                    Task { @MainActor in self.wait(game, value < 1 ? Wait(text: "Getting 32Silicon", share: value) : nil) }
                }
            }
        case .steam:
            guard setup == .ready, let runtime = manager?.installed, let parts = try? SteamRunner.Parts.bundled() else { return nil }
            return SteamRunner(paths: paths, runtime: runtime, prefixes: prefixes, parts: parts) { stage in
                Task { @MainActor in
                    switch stage {
                    case .downloading(let value): self.wait(game, Wait(text: "Getting Steam", share: value))
                    case .installing: self.wait(game, Wait(text: "Setting up Steam"))
                    case .running:
                        self.wait(game, nil)
                        self.addIconOfSteam(game)
                    }
                }
            }
        }
    }

    private func wait(_ game: Game, _ wait: Wait?) {
        // Reports arrive late, so one may come after the game has ended.
        guard running.contains(game.id) else { return }
        waits[game.id] = wait
    }

    func play(_ game: Game) {
        guard let runner = runner(for: game) else {
            problem = Problem(
                title: "One download is needed first", message: IronveilError.runtimeMissing.localizedDescription)
            return
        }
        guard running.insert(game.id).inserted else { return }
        stopped.remove(game.id)
        let log = paths.folder(for: game.id).log(for: game.kind)
        tasks[game.id] = Task {
            let started = Date.now
            do {
                let outcome = try await runner.run(game, extraEnvironment: [:])
                // Many games end with a strange status, so only a quick exit the player did not ask for is reported.
                if outcome.status != 0, !stopped.contains(game.id), Date.now.timeIntervalSince(started) < 15 {
                    problem = Problem(
                        title: "\(game.name) closed right after starting",
                        message: "It ended with code \(outcome.status). The log may say why.", log: log)
                }
                if !outcome.newPrograms.isEmpty {
                    choice = Choice(game: game, programs: outcome.newPrograms.sorted { $0.path < $1.path })
                }
            } catch {
                if !stopped.contains(game.id) { report("\(game.name) could not start", error) }
            }
            tasks[game.id] = nil
            waits[game.id] = nil
            running.remove(game.id)
            if running.isEmpty { onIdle() }
        }
    }

    func stop(_ game: Game) {
        guard let runner = runner(for: game) else { return }
        stopped.insert(game.id)
        tasks[game.id]?.cancel()  // for a game that still waits for its download
        Task {
            do { try await runner.stop(game) } catch { report("\(game.name) could not be stopped", error) }
        }
    }

    func stopAll() async {
        for game in games where running.contains(game.id) {
            stopped.insert(game.id)
            try? await runner(for: game)?.stop(game)
        }
    }

    // MARK: Changing games

    func update(_ game: Game) {
        guard let index = games.firstIndex(where: { $0.id == game.id }), games[index] != game else { return }
        games[index] = game
        save()
    }

    /// Points a game at the program its setup installed.
    func use(_ program: URL, for game: Game) {
        choice = nil
        guard var changed = games.first(where: { $0.id == game.id }) else { return }
        do {
            let (installed, icon) = try Game.open(program)
            changed.name = installed.name
            changed.executable = installed.executable
            changed.sharedFolder = installed.sharedFolder
            icons[game.id] = nil
            if let icon { try icon.write(to: paths.folder(for: game.id).icon) }
            update(changed)
        } catch {
            report("\(program.lastPathComponent) cannot be opened", error)
        }
    }

    /// Removes the game from Ironveil with its Windows drive or home folder, saves and shortcut. The game itself stays.
    func remove(_ game: Game) {
        guard !running.contains(game.id) else { return }
        do {
            try shortcuts.remove(for: game)
            let folder = paths.folder(for: game.id).url
            if FileManager.default.fileExists(atPath: folder.path) { try FileManager.default.removeItem(at: folder) }
            try deleteCaches(of: game)
            if game.kind == .oldMac, let oldMac { OldMacRunner(paths: paths, runtime: oldMac).removeSettings(of: game) }
            games.removeAll { $0.id == game.id }
            icons[game.id] = nil
            try store.save(games)
        } catch {
            report("\(game.name) could not be removed", error)
        }
    }

    func clearShaderCache(_ game: Game) {
        guard !running.contains(game.id) else { return }
        do {
            try deleteCaches(of: game)
        } catch {
            report("The shader cache could not be cleared", error)
        }
    }

    nonisolated private func caches(of game: Game) -> [URL] {
        let folder = paths.folder(for: game.id)
        return switch game.kind {
        case .windows, .steam: [folder.shaderCache, paths.pipelineCache(for: game)]
        case .oldMac: [folder.homeCaches]
        }
    }

    private func deleteCaches(of game: Game) throws {
        for cache in caches(of: game)
        where FileManager.default.fileExists(atPath: cache.path) {
            try FileManager.default.removeItem(at: cache)
        }
    }

    func showInFinder(_ game: Game) {
        NSWorkspace.shared.activateFileViewerSelecting([game.executable])
    }

    func makeShortcut(_ game: Game) {
        let icon = try? Data(contentsOf: paths.folder(for: game.id).icon)
        Task {
            do {
                NSWorkspace.shared.activateFileViewerSelecting([try await shortcuts.make(for: game, icon: icon)])
            } catch {
                report("The Mac app could not be made", error)
            }
        }
    }

    struct Storage: Sendable {
        /// The Windows drive, or the home folder of an old Mac game without its caches. For Steam, also its games.
        var saves: Int64
        var shaderCache: Int64
    }

    nonisolated func storage(of game: Game) async -> Storage {
        let folder = paths.folder(for: game.id)
        let cached = caches(of: game).reduce(0) { $0 + DiskUsage.privateBytes(below: $1) }
        return switch game.kind {
        case .windows, .steam: Storage(saves: DiskUsage.privateBytes(below: folder.prefix), shaderCache: cached)
        case .oldMac: Storage(saves: DiskUsage.privateBytes(below: folder.home) - cached, shaderCache: cached)
        }
    }

    func icon(for game: Game) -> NSImage? {
        if let icon = icons[game.id] { return icon }
        guard let icon = NSImage(contentsOf: paths.folder(for: game.id).icon) else { return nil }
        icons[game.id] = icon
        return icon
    }

    private func save() {
        do { try store.save(games) } catch { report("The library could not be saved", error) }
    }

    private func report(_ title: String, _ error: Error) {
        problem = Problem(title: title, message: error.localizedDescription)
    }
}
