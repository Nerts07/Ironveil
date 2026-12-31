import Foundation

/// A version such as 0.2. Compared number by number, so 0.10 is newer than 0.9, and 0.2.0 is the same as 0.2.
public struct AppVersion: Comparable, CustomStringConvertible, Sendable {
    public let description: String
    private let numbers: [Int]

    /// Takes numbers with dots, also with the `v` of a tag on GitHub. Nil for everything else.
    public init?(_ text: String) {
        guard let match = text.wholeMatch(of: /v?([0-9]+(?:\.[0-9]+)*)/) else { return nil }
        let parts = match.1.split(separator: ".")
        var numbers = parts.compactMap { Int($0) }
        guard numbers.count == parts.count else { return nil }  // too large for a number
        while numbers.last == 0 { numbers.removeLast() }
        description = String(match.1)
        self.numbers = numbers
    }

    public static func == (a: AppVersion, b: AppVersion) -> Bool { a.numbers == b.numbers }
    public static func < (a: AppVersion, b: AppVersion) -> Bool { a.numbers.lexicographicallyPrecedes(b.numbers) }
}

/// A version of Ironveil on GitHub. scripts/release.sh makes them.
public struct Release: Equatable, Sendable {
    /// For the player who has to download it by hand.
    public static let page = URL(string: "https://github.com/Nerts07/Ironveil/releases/latest")!
    static let feed = URL(string: "https://api.github.com/repos/Nerts07/Ironveil/releases/latest")!
    static let file = "Ironveil.zip"

    public let version: AppVersion
    /// What is new, as written for the release.
    public let notes: String
    let archive: RuntimeManifest.Part

    private struct Answer: Decodable {
        struct Asset: Decodable {
            let name: String
            let browserDownloadUrl: URL
            /// GitHub's own checksum of the file, "sha256:…".
            let digest: String?
        }
        let tagName: String
        let body: String?
        let assets: [Asset]
    }

    /// Reads GitHub's answer. Nil for a release without a file that can be checked, or with another kind of tag.
    init?(answer: Data, file: String = Self.file) throws {
        let decoder = JSONDecoder()
        decoder.keyDecodingStrategy = .convertFromSnakeCase
        let answer = try decoder.decode(Answer.self, from: answer)
        guard let version = AppVersion(answer.tagName),
              let asset = answer.assets.first(where: { $0.name == file }), asset.browserDownloadUrl.scheme == "https",
              let digest = asset.digest, digest.hasPrefix("sha256:")
        else { return nil }
        self.version = version
        notes = (answer.body ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
        archive = .init(
            version: version.description, file: file, url: asset.browserDownloadUrl,
            sha256: String(digest.dropFirst("sha256:".count)), license: "")
    }

    /// Asks GitHub for the latest version. It leaves out drafts and previews by itself. Nil when nothing was released yet.
    static func latest(at feed: URL = feed, file: String = file) async throws -> Release? {
        var request = URLRequest(url: feed, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 20)
        request.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        let (answer, response) = try await URLSession.shared.data(for: request)
        switch (response as? HTTPURLResponse)?.statusCode {
        case 200: return try Release(answer: answer, file: file)
        case 404: return nil
        default: throw URLError(.badServerResponse)
        }
    }

    /// Whether `app` is the one that this release promises: whole, in this version, and made for this macOS.
    func check(_ app: URL, identifier: String) async throws {
        let info = NSDictionary(contentsOf: app.appending(path: "Contents/Info.plist"))
        guard info?["CFBundleIdentifier"] as? String == identifier,
              (info?["CFBundleShortVersionString"] as? String).flatMap(AppVersion.init) == version,
              try await Tool.run(URL(filePath: "/usr/bin/codesign"), ["--verify", "--deep", "--strict", app.path]) == 0
        else { throw IronveilError.damagedArchive(file: archive.file) }

        let system = ProcessInfo.processInfo.operatingSystemVersion
        if let needed = (info?["LSMinimumSystemVersion"] as? String).flatMap(AppVersion.init),
           let own = AppVersion("\(system.majorVersion).\(system.minorVersion).\(system.patchVersion)"), needed > own {
            throw IronveilError.updateNeedsMacOS(version: needed.description)
        }
    }
}

/// Replaces this Ironveil with a newer one from GitHub. See docs/DECISIONS.md, 77.
public struct Updater: Sendable {
    let paths: AppPaths
    let app: URL
    let identifier: String
    let current: AppVersion
    let download: RuntimeManager.Downloader

    init(
        paths: AppPaths, app: URL, identifier: String, current: AppVersion,
        download: @escaping RuntimeManager.Downloader = RuntimeManager.urlSession
    ) {
        self.paths = paths
        self.app = app
        self.identifier = identifier
        self.current = current
        self.download = download
    }

    /// Nil when this program is no app, such as with `swift run`.
    public init?(paths: AppPaths, bundle: Bundle = .main) {
        guard bundle.bundleURL.pathExtension == "app", let identifier = bundle.bundleIdentifier,
              let current = (bundle.infoDictionary?["CFBundleShortVersionString"] as? String).flatMap(AppVersion.init)
        else { return nil }
        self.init(paths: paths, app: bundle.bundleURL, identifier: identifier, current: current)
    }

    /// Nil when this one is as new.
    public func newest() async throws -> Release? { try await Release.latest().flatMap { $0.version > current ? $0 : nil } }

    /// Downloads the new app, checks it, and puts it in the place of this one. The program that runs is still the old one until
    /// `restart`. Call this only while no game runs, because games use files inside the app.
    public func install(_ release: Release, progress: @escaping @Sendable (RuntimeManager.Progress) -> Void = { _ in }) async throws {
        let manager = FileManager.default
        // An app from the internet that was never moved runs from a hidden copy, which cannot be changed.
        guard !app.path.contains("/AppTranslocation/"), manager.isWritableFile(atPath: app.deletingLastPathComponent().path) else {
            throw IronveilError.updateBlocked
        }
        let archive = try await PartFetcher(folder: paths.downloads, download: download).fetch(release.archive) { progress(.downloading($0)) }
        defer { try? manager.removeItem(at: archive) }
        progress(.installing)

        // On the same disk as the app, so that both change places in one step and there is never half an app.
        let staging = try manager.url(for: .itemReplacementDirectory, in: .userDomainMask, appropriateFor: app, create: true)
        defer { try? manager.removeItem(at: staging) }
        guard try await Tool.run(URL(filePath: "/usr/bin/ditto"), ["-x", "-k", archive.path, staging.path]) == 0 else {
            throw IronveilError.damagedArchive(file: Release.file)
        }
        let new = staging.appending(path: "Ironveil.app", directoryHint: .isDirectory)
        try await release.check(new, identifier: identifier)
        do {
            _ = try manager.replaceItemAt(app, withItemAt: new, options: .usingNewMetadataOnly)
        } catch {
            throw IronveilError.updateBlocked
        }
    }

    /// Opens the app again as soon as this program has ended. Quit right after this.
    public func restart() throws { try Self.open(app, after: getpid()) }

    static func open(_ app: URL, after process: pid_t, with opener: String = "/usr/bin/open") throws {
        let waiter = Process()
        waiter.executableURL = URL(filePath: "/bin/sh")
        // It tries again, because macOS may still count the old program as open for a moment. It gives up after about a minute.
        waiter.arguments = [
            "-c", #"for i in $(seq 600); do kill -0 "$1" 2>/dev/null || { "$2" "$3" && exit; }; sleep 0.1; done"#,
            "sh", "\(process)", opener, app.path,
        ]
        waiter.standardInput = FileHandle.nullDevice
        waiter.standardOutput = FileHandle.nullDevice
        waiter.standardError = FileHandle.nullDevice
        try waiter.run()
    }
}
