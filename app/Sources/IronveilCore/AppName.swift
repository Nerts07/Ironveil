import Foundation

/// Lets the Dock and the menu bar show a Windows game's own name. Without this, macOS calls every game "wine".
enum AppName {
    /// Built from tools/app_name.c. From the app, or for command-line tools from `IRONVEIL_APP_NAME_LIBRARY`.
    static func bundled(environment: [String: String] = ProcessInfo.processInfo.environment) -> URL? {
        environment["IRONVEIL_APP_NAME_LIBRARY"].map { URL(filePath: $0) }
            ?? Bundle.main.url(forResource: "app_name", withExtension: "dylib")
    }

    /// What Wine's programs need for it, or nothing. A name is not worth a game that does not start, so no error here.
    ///
    /// macOS ends a program whose library is missing, and a game may start another program at any time. So the library is
    /// used from Ironveil's own folder, which stays when the app is moved or replaced.
    static func environment(for game: Game, in paths: AppPaths, library: URL? = bundled()) -> [String: String] {
        let copy = paths.root.appending(path: "app_name.dylib")
        // A colon separates two libraries, and nothing can hide it.
        guard let library, !copy.path.contains(":"), let wanted = try? Data(contentsOf: library) else { return [:] }
        if (try? Data(contentsOf: copy)) != wanted {
            guard (try? wanted.write(to: copy, options: .atomic)) != nil else { return [:] }
        }
        let folder = paths.appNames
        guard (try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)) != nil else { return [:] }
        return [
            "DYLD_INSERT_LIBRARIES": copy.path, "IRONVEIL_APP_NAME_FOLDER": folder.path,
            "IRONVEIL_APP_NAME": ShortcutBuilder.fileName(for: game.name),  // it becomes the name of a file
        ]
    }
}
