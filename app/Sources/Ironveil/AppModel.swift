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

    /// An .exe the player opened for the first time and has not yet agreed to run.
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

    private(set) var games: [Game] = []
    private(set) var running: Set<UUID> = []
    private(set) var setup = Setup.needed
    var problem: Problem?
    var request: Request?
    var choice: Choice?

    /// Called when the last game has ended.
    @ObservationIgnored var onIdle: () -> Void = {}

    @ObservationIgnored let paths: AppPaths
    @ObservationIgnored private let store: LibraryStore
    @ObservationIgnored private let prefixes: PrefixManager
    @ObservationIgnored private let shortcuts: ShortcutBuilder
    @ObservationIgnored private var manager: RuntimeManager?
    @ObservationIgnored private var stopped: Set<UUID> = []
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

    /// Opens an .exe from Finder, the Open panel or a drop.
    func open(_ url: URL) {
        if let known = games.first(where: { $0.executable == url.standardizedFileURL }) { return play(known) }
        do {
            let (game, info) = try Game.open(url)
            request = Request(game: game, icon: info.icon)
        } catch {
            report("\(url.lastPathComponent) cannot be opened", error)
        }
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
            problem = Problem(title: "This game is no longer in Ironveil", message: "Open its .exe again to add it.")
        }
    }

    func play(_ game: Game) {
        guard setup == .ready, let runtime = manager?.installed else {
            problem = Problem(
                title: "One download is needed first", message: IronveilError.runtimeMissing.localizedDescription)
            return
        }
        guard running.insert(game.id).inserted else { return }
        stopped.remove(game.id)
        let runner = GameRunner(paths: paths, runtime: runtime, prefixes: prefixes)
        let folder = paths.folder(for: game.id)
        Task {
            let started = Date.now
            do {
                let outcome = try await runner.run(game)
                // Many games end with a strange status, so only a quick exit the player did not ask for is reported.
                if outcome.status != 0, !stopped.contains(game.id), Date.now.timeIntervalSince(started) < 15 {
                    problem = Problem(
                        title: "\(game.name) closed right after starting",
                        message: "It ended with code \(outcome.status). The log may say why.", log: folder.wineLog)
                }
                if !outcome.newPrograms.isEmpty {
                    choice = Choice(game: game, programs: outcome.newPrograms.sorted { $0.path < $1.path })
                }
            } catch {
                report("\(game.name) could not start", error)
            }
            running.remove(game.id)
            if running.isEmpty { onIdle() }
        }
    }

    func stop(_ game: Game) {
        guard let runtime = manager?.installed else { return }
        stopped.insert(game.id)
        let runner = GameRunner(paths: paths, runtime: runtime, prefixes: prefixes)
        Task {
            do { try await runner.stop(game) } catch { report("\(game.name) could not be stopped", error) }
        }
    }

    func stopAll() async {
        guard let runtime = manager?.installed else { return }
        let runner = GameRunner(paths: paths, runtime: runtime, prefixes: prefixes)
        for game in games where running.contains(game.id) {
            stopped.insert(game.id)
            try? await runner.stop(game)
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
            let (installed, info) = try Game.open(program)
            changed.name = installed.name
            changed.executable = installed.executable
            changed.sharedFolder = installed.sharedFolder
            icons[game.id] = nil
            if let icon = info.icon { try icon.write(to: paths.folder(for: game.id).icon) }
            update(changed)
        } catch {
            report("\(program.lastPathComponent) cannot be opened", error)
        }
    }

    /// Removes the game from Ironveil with its Windows drive, saves and shortcut. The game's own folder stays.
    func remove(_ game: Game) {
        guard !running.contains(game.id) else { return }
        do {
            try shortcuts.remove(for: game)
            let folder = paths.folder(for: game.id).url
            if FileManager.default.fileExists(atPath: folder.path) { try FileManager.default.removeItem(at: folder) }
            try deleteCaches(of: game)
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

    private func deleteCaches(of game: Game) throws {
        for cache in [paths.folder(for: game.id).shaderCache, paths.pipelineCache(for: game)]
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
        var windowsDrive: Int64
        var shaderCache: Int64
    }

    nonisolated func storage(of game: Game) async -> Storage {
        let folder = paths.folder(for: game.id)
        return Storage(windowsDrive: DiskUsage.privateBytes(below: folder.prefix),
                       shaderCache: DiskUsage.privateBytes(below: folder.shaderCache)
                           + DiskUsage.privateBytes(below: paths.pipelineCache(for: game)))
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
