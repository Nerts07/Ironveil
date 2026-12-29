import Foundation

/// A small Mac library of ours that macOS loads into Wine's programs (`DYLD_INSERT_LIBRARIES`). Wine's files stay as they are.
struct InsertedLibrary {
    /// The file name without its ending.
    let name: String

    static let appName = InsertedLibrary(name: "app_name")
    static let lessLag = InsertedLibrary(name: "less_lag")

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
}

/// Lets a game wait just before it looks for input, instead of letting its pictures wait in a queue. See tools/less_lag.mm.
enum LessLag {
    /// Adds the library to those that a game gets already.
    static func add(
        to environment: inout [String: String], for game: Game, in paths: AppPaths,
        library: URL? = InsertedLibrary.lessLag.bundled()
    ) {
        guard game.settings.lessLag, let path = InsertedLibrary.lessLag.install(from: library, in: paths) else { return }
        environment["DYLD_INSERT_LIBRARIES"] = [environment["DYLD_INSERT_LIBRARIES"], path].compactMap { $0 }.joined(separator: ":")
    }
}
