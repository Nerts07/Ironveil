import Foundation

/// Brings our additions into Wine for ARM64, which does not let macOS insert libraries. See tools/driver and
/// docs/DECISIONS.md, 65.
///
/// It is a graphics driver that draws nothing itself. Wine loads it into every program with a window, and it loads Wine's own.
enum ArmDriver {
    private static let file = "wineironveil"
    private static let parts = ["aarch64-unix/\(file).so", "aarch64-windows/\(file).drv", "i386-windows/\(file).drv"]

    /// The folder in the app, or for command-line tools the one in `IRONVEIL_DRIVER`.
    static func bundled(environment: [String: String] = ProcessInfo.processInfo.environment) -> URL? {
        environment["IRONVEIL_DRIVER"].map { URL(filePath: $0) } ?? Bundle.main.url(forResource: "driver", withExtension: nil)
    }

    /// Tells the Windows drive to use the driver. Without its files, Wine goes on with its own.
    static func prepare(_ prefix: URL, from driver: URL? = bundled()) throws {
        guard let driver else { return }
        // Windows looks for it in its own folders, and Wine then takes the one of the same name from `WINEDLLPATH`.
        for (part, folder) in [(parts[1], "system32"), (parts[2], "syswow64")] {
            try copy(driver.appending(path: part), to: prefix.appending(path: "drive_c/windows/\(folder)/\(file).drv"))
        }
        try Registry.change(in: prefix) { $0.put("Graphics", #""ironveil,mac""#, in: #"Software\\Wine\\Drivers"#) }
    }

    static func environment(for game: Game, in paths: AppPaths, runtime: String, driver: URL? = bundled()) -> [String: String] {
        // Mach9 also has an OpenGL of its own, in which some colours are wrong, see docs/DECISIONS.md, 64. For DirectX 12, its
        // Mullion knows our settings, and its other way took minutes for the first start of a large game.
        var environment = ["WINE_COMPATDB": "exe=*;opengl=cgl;dxgi=dxmt-mullion"]
        if !game.settings.lessLag { environment["IRONVEIL_LESS_LAG"] = "off" }
        // Used from Ironveil's own folder, which stays when the app is moved or replaced. A colon separates two folders.
        let home = paths.root.appending(path: "driver", directoryHint: .isDirectory)
        guard let driver, !home.path.contains(":"),
              (try? parts.forEach { try copy(driver.appending(path: $0), to: home.appending(path: $0)) }) != nil
        else { return environment }
        environment["WINEDLLPATH"] = home.path
        environment["IRONVEIL_APP_NAME"] = ShortcutBuilder.fileName(for: game.name)
        environment["IRONVEIL_APP_NAME_FOLDER"] = names(in: paths, runtime: runtime).path
        return environment
    }

    /// What to start instead of Wine's own file, so that the Dock shows the name of the game. Wine for ARM64 is an app, and
    /// the Dock takes the name of its folder. So this is a copy of the app with the name of the game. Only the Mac parts are
    /// copied, and on APFS they share their data with the original. The driver makes the same ones for the games in Steam, and
    /// tools/driver/names.cpp says why the rest has to be links.
    static func starter(_ wine: URL, for game: Game, in paths: AppPaths, runtime: String) -> URL {
        let file = wine.resolvingSymlinksInPath(), inside = "Contents/MacOS/" + file.lastPathComponent
        guard file.path.hasSuffix(".app/" + inside) else { return wine }
        let app = file.deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let folder = names(in: paths, runtime: runtime), manager = FileManager.default
        let copy = folder.appending(path: ShortcutBuilder.fileName(for: game.name) + ".app", directoryHint: .isDirectory)
        if !manager.fileExists(atPath: copy.path) {
            // Moved into place whole, because another program may start at the same moment.
            let partial = folder.appending(path: ".partial-\(UUID().uuidString).app", directoryHint: .isDirectory)
            try? manager.createDirectory(at: folder, withIntermediateDirectories: true)
            do {
                try copyMacParts(app.appending(path: "Contents"), to: partial.appending(path: "Contents"))
                try manager.moveItem(at: partial, to: copy)
            } catch {
                try? manager.removeItem(at: partial)  // a name is not worth a game that does not start
            }
        }
        let starter = copy.appending(path: inside)
        return manager.isExecutableFile(atPath: starter.path) ? starter : wine
    }

    /// Copies a folder, but only links the folders for Windows in it.
    private static func copyMacParts(_ source: URL, to target: URL) throws {
        let manager = FileManager.default
        try manager.createDirectory(at: target, withIntermediateDirectories: true)
        for name in try manager.contentsOfDirectory(atPath: source.path) {
            let from = source.appending(path: name), to = target.appending(path: name)
            if name.hasSuffix("-windows") || name == "share" {
                try manager.createSymbolicLink(at: to, withDestinationURL: from.resolvingSymlinksInPath())
            } else if try manager.attributesOfItem(atPath: from.path)[.type] as? FileAttributeType == .typeDirectory {
                try copyMacParts(from, to: to)
            } else {
                try manager.copyItem(at: from, to: to)
            }
        }
    }

    /// Copies of an older Wine stay apart from those of a newer one.
    private static func names(in paths: AppPaths, runtime: String) -> URL {
        paths.appNames.appending(path: runtime, directoryHint: .isDirectory)
    }

    private static func copy(_ source: URL, to target: URL) throws {
        let wanted = try Data(contentsOf: source)
        guard (try? Data(contentsOf: target)) != wanted else { return }
        try FileManager.default.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
        try wanted.write(to: target, options: .atomic)
    }
}
