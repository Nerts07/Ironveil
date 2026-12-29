import Foundation

/// Lets the Dock and the menu bar show a Windows game's own name. Without this, macOS calls every game "wine".
enum AppName {
    /// What Wine's programs need for it, or nothing. The library is built from tools/app_name.c.
    static func environment(
        for game: Game, in paths: AppPaths, library: URL? = InsertedLibrary.appName.bundled()
    ) -> [String: String] {
        guard let path = InsertedLibrary.appName.install(from: library, in: paths) else { return [:] }
        let folder = paths.appNames
        guard (try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)) != nil else { return [:] }
        return [
            "DYLD_INSERT_LIBRARIES": path, "IRONVEIL_APP_NAME_FOLDER": folder.path,
            "IRONVEIL_APP_NAME": ShortcutBuilder.fileName(for: game.name),  // it becomes the name of a file
        ]
    }
}
