import Foundation

/// Makes Wine prefixes. A prefix is the folder a Windows program sees as its C: drive and registry.
/// An actor, so that two games starting together share one template instead of building two.
public actor PrefixManager {
    private let paths: AppPaths
    private var building: [String: Task<URL, Error>] = [:]

    public init(paths: AppPaths) {
        self.paths = paths
    }

    /// Prepares the game's prefix, which is a clone of the template and so takes almost no space.
    public func prepare(_ game: Game, runtime: Runtime) async throws {
        let manager = FileManager.default
        let folder = paths.folder(for: game.id)
        let template = try await template(for: runtime)
        if !manager.fileExists(atPath: folder.prefix.path) {
            try manager.createDirectory(at: folder.url, withIntermediateDirectories: true)
            let partial = folder.url.appending(path: ".prefix-\(UUID().uuidString)", directoryHint: .isDirectory)
            do {
                try manager.copyItem(at: template, to: partial)
                try WindowsDrive.mark(folder, as: runtime.kind)
                try manager.moveItem(at: partial, to: folder.prefix)
            } catch {
                try? manager.removeItem(at: partial)
                throw error
            }
        }
        try WindowsDrive.use(runtime.kind, in: folder, template: template)
        try WindowsFonts.add(to: folder.prefix, fromTemplate: template)
        try WindowsFonts.correctEntries(in: folder.prefix)
        try RetinaMode.set(game.settings.sharpPicture, in: folder.prefix, wine: runtime.kind)
        if runtime.isARM { try ArmDriver.prepare(folder.prefix) }
        for url in [folder.shaderCache, folder.shaderCache.appending(path: "arm64"), folder.logs, folder.driveC.appending(path: "ironveil/logs")] {
            try manager.createDirectory(at: url, withIntermediateDirectories: true)
        }
        // Steam needs nothing from the Mac's disk. Its games are on its own Windows drive.
        if game.kind == .windows { try share(game.sharedFolder, with: folder) }
        try GraphicsConfig(settings: game.settings).text
            .write(to: folder.driveC.appending(path: "ironveil/mullion.conf"), atomically: true, encoding: .utf8)
    }

    /// Maps the game's folder as G:. The rest of the disk stays unmapped.
    private func share(_ shared: URL, with folder: GameFolder) throws {
        let link = folder.prefix.appending(path: "dosdevices/g:")
        let current = try? FileManager.default.destinationOfSymbolicLink(atPath: link.path)
        if current == shared.path { return }
        if current != nil { try FileManager.default.removeItem(at: link) }
        try FileManager.default.createSymbolicLink(atPath: link.path, withDestinationPath: shared.path)
    }

    /// Building the template takes half a minute, so setup does it once and no game start has to wait for it.
    public func prepareTemplate(for runtime: Runtime) async throws {
        _ = try await template(for: runtime)
    }

    public nonisolated func hasTemplate(for runtime: Runtime) -> Bool {
        FileManager.default.fileExists(atPath: templateURL(for: runtime).path)
    }

    private nonisolated func templateURL(for runtime: Runtime) -> URL {
        paths.templates.appending(path: runtime.id, directoryHint: .isDirectory)
    }

    private func template(for runtime: Runtime) async throws -> URL {
        let url = templateURL(for: runtime)
        if FileManager.default.fileExists(atPath: url.path) {
            // For a template made before Ironveil added fonts, or corrected their entries.
            try WindowsFonts.add(to: url)
            try WindowsFonts.correctEntries(in: url)
            return url
        }
        if let task = building[runtime.id] { return try await task.value }
        let task = Task { try await Self.buildTemplate(at: url, runtime: runtime) }
        building[runtime.id] = task
        defer { building[runtime.id] = nil }
        return try await task.value
    }

    private static func buildTemplate(at url: URL, runtime: Runtime) async throws -> URL {
        let manager = FileManager.default
        let templates = url.deletingLastPathComponent()
        let staging = templates.appending(path: ".staging-\(UUID().uuidString)", directoryHint: .isDirectory)
        try manager.createDirectory(at: staging, withIntermediateDirectories: true)
        defer { try? manager.removeItem(at: staging) }

        let environment = WineEnvironment.base(prefix: staging)
        try await Tool.check(runtime.wine, ["wineboot", "--init"], environment: environment)
        try await Tool.check(runtime.wineserver, ["-w"], environment: environment)

        let windows = staging.appending(path: "drive_c/windows")
        guard manager.fileExists(atPath: windows.appending(path: "system32/kernel32.dll").path) else {
            throw IronveilError.prefixFailed
        }
        try closeOff(staging)
        try WindowsFonts.add(to: staging)
        try WindowsFonts.correctEntries(in: staging)
        for (folder, libraries) in [("system32", runtime.isARM ? "aarch64-windows" : "x86_64-windows"), ("syswow64", "i386-windows")] {
            try FileCloning.shareIdenticalFiles(
                below: windows.appending(path: folder), with: runtime.libraries.appending(path: libraries))
        }
        // Another copy of Ironveil may have finished first. Its template is just as good.
        if !manager.fileExists(atPath: url.path) { try manager.moveItem(at: staging, to: url) }
        return url
    }

    /// Wine maps the whole Mac disk as Z: and links Documents, Desktop and others to the Mac home folder.
    /// Remove the first and make the second ordinary folders inside the prefix, so saves stay with the game.
    static func closeOff(_ prefix: URL) throws {
        let manager = FileManager.default
        let devices = prefix.appending(path: "dosdevices")
        for device in try manager.contentsOfDirectory(atPath: devices.path) where device != "c:" {
            try manager.removeItem(at: devices.appending(path: device))
        }
        let users = prefix.appending(path: "drive_c/users")
        let keys: [URLResourceKey] = [.isSymbolicLinkKey]
        let links = manager.enumerator(at: users, includingPropertiesForKeys: keys)?.compactMap { $0 as? URL } ?? []
        for link in links where try link.resourceValues(forKeys: Set(keys)).isSymbolicLink == true {
            try manager.removeItem(at: link)
            try manager.createDirectory(at: link, withIntermediateDirectories: false)
        }
    }
}

/// The settings file Mullion reads for one game.
struct GraphicsConfig {
    let settings: GameSettings

    var text: String {
        var lines = ["# Written by Ironveil before every start. Changes made here are lost."]
        if let cap = settings.frameCap {
            lines += ["d3d11.preferredMaxFrameRate = \(cap)", "d3d12.preferredMaxFrameRate = \(cap)"]
        }
        if settings.fasterLights { lines.append("d3d12.emulateDepthBounds = False") }
        return lines.joined(separator: "\n") + "\n"
    }

    /// Every setting with its value, also those that are as usual. A game uses them to differ from what stands before.
    var allLines: [String] {
        [
            "d3d11.preferredMaxFrameRate = \(settings.frameCap ?? 0)", "d3d12.preferredMaxFrameRate = \(settings.frameCap ?? 0)",
            "d3d12.emulateDepthBounds = \(settings.fasterLights ? "False" : "True")",
        ]
    }
}

enum WineEnvironment {
    static func base(
        prefix: URL, inherited: [String: String] = ProcessInfo.processInfo.environment
    ) -> [String: String] {
        var environment = CleanEnvironment.base(inherited: inherited)
        environment["WINEPREFIX"] = prefix.path
        environment["WINEDEBUG"] = "-all"  // Wine's debug output costs CPU time
        environment["MVK_CONFIG_LOG_LEVEL"] = "1"  // errors only
        return environment
    }
}

enum CleanEnvironment {
    /// Built from nothing instead of inherited, so a developer's own Wine or Metal variables cannot change a game.
    static func base(inherited: [String: String] = ProcessInfo.processInfo.environment) -> [String: String] {
        var environment = ["PATH": "/usr/bin:/bin:/usr/sbin:/sbin", "LANG": "en_US.UTF-8"]
        for key in ["HOME", "USER", "LOGNAME", "TMPDIR", "SHELL"] { environment[key] = inherited[key] }
        return environment
    }
}
