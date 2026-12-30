import Foundation

/// A small Mac library of ours that macOS loads into Wine's programs (`DYLD_INSERT_LIBRARIES`). Wine's files stay as they are.
struct InsertedLibrary {
    /// The file name without its ending.
    let name: String

    static let appName = InsertedLibrary(name: "app_name")
    static let lessLag = InsertedLibrary(name: "less_lag")
    static let keepMode = InsertedLibrary(name: "keep_mode")
    static let bundleGL = InsertedLibrary(name: "bundle_gl")
    /// Only loaded by our other parts, and only when it is needed. See tools/late_load.h.
    static let glDisplay = InsertedLibrary(name: "gl_display")
    /// Loaded in the same way, by every Windows game. See tools/game_keys.mm.
    static let gameKeys = InsertedLibrary(name: "game_keys")
    /// The same, for the setting "Frame rate" in OpenGL games. See tools/gl_pace.mm.
    static let glPace = InsertedLibrary(name: "gl_pace")

    /// From the app, or for command-line tools from a variable such as `IRONVEIL_APP_NAME_LIBRARY`.
    func bundled(environment: [String: String] = ProcessInfo.processInfo.environment) -> URL? {
        environment["IRONVEIL_\(name.uppercased())_LIBRARY"].map { URL(filePath: $0) }
            ?? Bundle.main.url(forResource: name, withExtension: "dylib")
    }

    /// The path to load it from, or nil. No library is worth a game that does not start, so there is no error here.
    ///
    /// macOS ends a program whose library is missing, and a game may start another program at any time. So the library is
    /// used from Ironveil's own folder, which stays when the app is moved or replaced.
    func install(from library: URL?, in paths: AppPaths) -> String? {
        let copy = paths.root.appending(path: "\(name).dylib")
        // A colon separates two libraries, and nothing can hide it.
        guard let library, !copy.path.contains(":"), let wanted = try? Data(contentsOf: library) else { return nil }
        if (try? Data(contentsOf: copy)) != wanted {
            guard (try? wanted.write(to: copy, options: .atomic)) != nil else { return nil }
        }
        return copy.path
    }

    /// Adds it to those that a game gets already, and returns whether it is there.
    @discardableResult
    func add(to environment: inout [String: String], from library: URL?, in paths: AppPaths) -> Bool {
        guard let path = install(from: library, in: paths) else { return false }
        environment["DYLD_INSERT_LIBRARIES"] = [environment["DYLD_INSERT_LIBRARIES"], path].compactMap { $0 }.joined(separator: ":")
        return true
    }
}

/// Keeps 32-bit Windows programs from crashing in Rosetta. See tools/keep_mode.cpp.
enum KeepMode {
    /// For every game, because a 64-bit one may start a 32-bit helper. In a 64-bit program, the library does nothing.
    static func add(to environment: inout [String: String], in paths: AppPaths, library: URL? = InsertedLibrary.keepMode.bundled()) {
        InsertedLibrary.keepMode.add(to: &environment, from: library, in: paths)
    }
}

/// Lets a game wait just before it looks for input, instead of letting its pictures wait in a queue. See tools/less_lag.mm.
enum LessLag {
    /// Adds the library to those that a game gets already.
    static func add(
        to environment: inout [String: String], for game: Game, in paths: AppPaths,
        library: URL? = InsertedLibrary.lessLag.bundled(), openGL: URL? = InsertedLibrary.bundleGL.bundled()
    ) {
        let wanted = game.settings.lessLag
        // The libraries are there for all games in Steam. tools/app_name.c turns them on or off for each.
        guard wanted || game.steamGames.values.contains(where: \.lessLag) else { return }
        if !wanted { environment["IRONVEIL_LESS_LAG"] = "off" }
        let added = InsertedLibrary.lessLag.add(to: &environment, from: library, in: paths)
        guard game.kind == .oldMac else {
            // Old OpenGL games from Windows are slow for another reason, see tools/bundle_gl.cpp.
            InsertedLibrary.bundleGL.add(to: &environment, from: openGL, in: paths)
            return
        }
        guard added else { return }
        environment["IRONVEIL_LESS_LAG"] = "32silicon"
        // 32Silicon looks for input only every 4 ms, which saves some work. The library sees to that in its own way.
        environment["S32_EVENT_POLL_MS"] = "0"
    }
}
