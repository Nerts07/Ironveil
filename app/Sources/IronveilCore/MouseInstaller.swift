import Foundation

/// Brings the app Ironveil Mouse onto this Mac. It is a program of its own with its own page on GitHub, and updates itself.
public struct MouseInstaller: Sendable {
    static let feed = URL(string: "https://api.github.com/repos/Nerts07/Ironveil-Mouse/releases/latest")!
    static let file = "Ironveil-Mouse.zip", name = "Ironveil Mouse.app"

    let paths: AppPaths
    let identifier: String
    /// Where it may go, best first.
    let folders: [URL]
    let latest: @Sendable () async throws -> Release?
    let download: RuntimeManager.Downloader

    init(
        paths: AppPaths, identifier: String, folders: [URL], latest: @escaping @Sendable () async throws -> Release?,
        download: @escaping RuntimeManager.Downloader = RuntimeManager.urlSession
    ) {
        (self.paths, self.identifier, self.folders, self.latest, self.download) = (paths, identifier, folders, latest, download)
    }

    public init(paths: AppPaths, identifier: String) {
        // Not everybody may change the first one.
        let folders = [URL(filePath: "/Applications"), FileManager.default.homeDirectoryForCurrentUser.appending(path: "Applications")]
        self.init(paths: paths, identifier: identifier, folders: folders) { try await Release.latest(at: Self.feed, file: Self.file) }
    }

    /// Downloads and checks it, as Ironveil does with its own updates, and returns where it is now.
    public func install(progress: @escaping @Sendable (Double) -> Void = { _ in }) async throws -> URL {
        let manager = FileManager.default
        guard let release = try await latest() else { throw IronveilError.downloadFailed(file: Self.file, reason: "There is no version yet.") }
        let archive = try await PartFetcher(folder: paths.downloads, download: download).fetch(release.archive, progress: progress)
        defer { try? manager.removeItem(at: archive) }
        try? manager.createDirectory(at: folders[folders.count - 1], withIntermediateDirectories: true)
        guard let folder = folders.first(where: { manager.isWritableFile(atPath: $0.path) }) else { throw IronveilError.updateBlocked }

        let staging = try manager.url(for: .itemReplacementDirectory, in: .userDomainMask, appropriateFor: folder, create: true)
        defer { try? manager.removeItem(at: staging) }
        guard try await Tool.run(URL(filePath: "/usr/bin/ditto"), ["-x", "-k", archive.path, staging.path]) == 0 else {
            throw IronveilError.damagedArchive(file: Self.file)
        }
        let new = staging.appending(path: Self.name, directoryHint: .isDirectory), place = folder.appending(path: Self.name, directoryHint: .isDirectory)
        try await release.check(new, identifier: identifier)
        // Never over something that is there already, whatever it is.
        guard !manager.fileExists(atPath: place.path) else { return place }
        try manager.moveItem(at: new, to: place)
        return place
    }
}
