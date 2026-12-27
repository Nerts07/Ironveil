import Foundation

/// Finds the game after a setup program has installed it into the prefix.
public enum InstalledPrograms {
    private static let helpers = [
        "unins", "setup", "vcredist", "vc_redist", "dxsetup", "dxwebsetup", "dotnet", "crash", "redist", "updater",
    ]

    /// Every .exe on the game's C: drive outside Windows itself, without uninstallers and similar helpers.
    public static func find(in folder: GameFolder) -> Set<URL> {
        let windows = folder.driveC.appending(path: "windows").standardizedFileURL.path + "/"
        guard let files = FileManager.default.enumerator(at: folder.driveC, includingPropertiesForKeys: nil) else {
            return []
        }
        var found: Set<URL> = []
        for case let file as URL in files where file.pathExtension.lowercased() == "exe" {
            let url = file.standardizedFileURL
            let name = url.lastPathComponent.lowercased()
            if url.path.hasPrefix(windows) || helpers.contains(where: name.contains) { continue }
            found.insert(url)
        }
        return found
    }
}
