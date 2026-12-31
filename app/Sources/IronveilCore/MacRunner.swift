import AppKit
import Foundation

/// Plays games that are made for today's Macs. macOS runs them itself, with all of its protections. Ironveil only starts them with
/// the player's options, and knows when they run, so that the mouse is right and the library says "Playing".
public final class MacRunner: Runner {
    private let paths: AppPaths
    /// Hears which programs belong to the game now. A launcher may start a game that lies somewhere else.
    private let report: @Sendable (Set<pid_t>) -> Void
    private let programs = Programs()

    public init(paths: AppPaths, report: @escaping @Sendable (Set<pid_t>) -> Void = { _ in }) {
        (self.paths, self.report) = (paths, report)
    }

    public func run(_ game: Game, extraEnvironment: [String: String] = [:]) async throws -> Outcome {
        guard FileManager.default.fileExists(atPath: game.executable.path) else { throw IronveilError.fileMissing(path: game.executable.path) }
        let environment = Self.environment(for: game, in: paths).merging(extraEnvironment) { _, extra in extra }
        // macOS starts it, as with a double-click. So the game has its own name and its own permissions, and not those of Ironveil.
        let status = try await Tool.run(URL(filePath: "/usr/bin/open"), Self.words(for: game, environment: environment))
        guard status == 0 else { throw IronveilError.macAppRefused(name: game.name) }
        await wait(for: game)
        return Outcome(status: 0, newPrograms: [])
    }

    static func environment(for game: Game, in paths: AppPaths) -> [String: String] {
        var environment = PerformanceDisplay.environment(for: game, in: paths)
        // A game from Steam would otherwise close and let Steam start it again, without the options. It still asks the Steam that is
        // open whether the player owns it.
        if let entry = SteamLibrary.entry(for: game.executable) {
            environment["SteamAppId"] = entry.id
            environment["SteamGameId"] = entry.id
        }
        return environment
    }

    static func words(for game: Game, environment: [String: String]) -> [String] {
        ["-a", game.executable.path] + environment.sorted { $0.key < $1.key }.flatMap { ["--env", "\($0.key)=\($0.value)"] }
            + (game.settings.arguments.isEmpty ? [] : ["--args"] + game.settings.arguments)
    }

    /// Returns when the last program of the game has ended. `patience`: how long one may be missing. macOS may still check the app, and
    /// some games close and come back.
    func wait(for game: Game, patience: Double = 8, pause: Double = 1) async {
        var missing = 0.0
        while missing < patience {
            if programs.look(below: game.executable) { report(programs.now) }
            missing = programs.now.isEmpty ? missing + pause : 0
            // Not Task.sleep, which returns at once after the player has pressed Stop.
            await withCheckedContinuation { done in DispatchQueue.global(qos: .utility).asyncAfter(deadline: .now() + pause) { done.resume() } }
            if programs.isStopped, programs.now.isEmpty { return }
        }
    }

    /// Asks as "Quit" in the menu does, so that the game can save. One that does not answer is ended.
    public func stop(_ game: Game) async throws { await stop(game, patience: 9) }

    func stop(_ game: Game, patience: Double) async {
        _ = programs.look(below: game.executable)
        programs.isStopped = true
        let asked = programs.now
        for pid in asked where NSRunningApplication(processIdentifier: pid)?.terminate() != true { kill(pid, SIGTERM) }
        let steps = Int(patience * 10)
        for step in 0..<(steps + 30) {
            _ = programs.look(below: game.executable)
            let left = programs.now
            if left.isEmpty { return }
            if step == steps { for pid in left { kill(pid, SIGTERM) } }
            if step >= steps + 20 { for pid in left { kill(pid, SIGKILL) } }
            try? await Task.sleep(for: .milliseconds(100))
        }
    }
}

/// The programs of one game: those in its app, and all that they have started. A number can be given to another program later, so the
/// time of the start belongs to it.
private final class Programs: @unchecked Sendable {
    private let lock = NSLock()  // protects everything here. The game's task and the one that stops it both look
    private var known: [pid_t: UInt64] = [:]
    private var stopped = false

    var now: Set<pid_t> { lock.withLock { Set(known.keys) } }
    var isStopped: Bool {
        get { lock.withLock { stopped } }
        set { lock.withLock { stopped = newValue } }
    }

    /// Returns whether something changed.
    func look(below app: URL) -> Bool {
        let inside = Set(GameProcesses.running(below: app)), all = GameProcesses.all()
        return lock.withLock {
            let before = Set(known.keys)
            known = known.filter { all[$0.key]?.started == $0.value }
            for pid in inside { known[pid] = all[pid]?.started }
            // Children of children, too. Each round finds one more step, and there are never many.
            var found = true
            while found {
                found = false
                for (pid, process) in all where known[pid] == nil && known[process.parent] != nil {
                    known[pid] = process.started
                    found = true
                }
            }
            return Set(known.keys) != before
        }
    }
}

extension GameProcesses {
    /// Every program of this user, with the one that started it and the time of its start.
    static func all() -> [pid_t: (parent: pid_t, started: UInt64)] {
        var pids = [pid_t](repeating: 0, count: Int(proc_listallpids(nil, 0)) + 64)
        let count = proc_listallpids(&pids, Int32(pids.count * MemoryLayout<pid_t>.stride)), size = Int32(MemoryLayout<proc_bsdinfo>.size)
        var all: [pid_t: (parent: pid_t, started: UInt64)] = [:]
        for pid in pids.prefix(max(0, Int(count))) where pid > 0 {
            var info = proc_bsdinfo()
            guard proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, size) == size, info.pbi_status != UInt32(SZOMB) else { continue }
            all[pid] = (pid_t(info.pbi_ppid), info.pbi_start_tvsec * 1_000_000 + info.pbi_start_tvusec)
        }
        return all
    }
}
