import CryptoKit
import Foundation

/// The pinned Wine and graphics builds. Changing this file is how Ironveil moves to a new runtime.
public struct RuntimeManifest: Codable, Equatable, Sendable {
    public struct Part: Codable, Equatable, Sendable {
        public let version: String
        public let file: String
        public let url: URL
        public let sha256: String
        public let license: String
    }

    public let id: String
    public let arch: String
    public let wine: Part
    /// Nil when Wine already brings its graphics along.
    public let graphics: Part?

    public init(id: String, arch: String, wine: Part, graphics: Part?) {
        self.id = id
        self.arch = arch
        self.wine = wine
        self.graphics = graphics
    }

    public static func load(from url: URL) throws -> RuntimeManifest {
        try JSONDecoder().decode(RuntimeManifest.self, from: Data(contentsOf: url))
    }

    /// The one that the app carries for this Wine.
    public static func bundled(for wine: Wine) throws -> RuntimeManifest {
        let name = wine == .native ? "manifest-arm64" : "manifest"
        guard let url = Bundle.main.url(forResource: name, withExtension: "json") else { throw IronveilError.manifestMissing }
        return try load(from: url)
    }

    /// The app carries the manifest as a resource. Command-line tools name it with `IRONVEIL_MANIFEST`.
    public static func bundled(
        environment: [String: String] = ProcessInfo.processInfo.environment
    ) throws -> RuntimeManifest {
        if let path = environment["IRONVEIL_MANIFEST"] { return try load(from: URL(filePath: path)) }
        guard let url = Bundle.main.url(forResource: "manifest", withExtension: "json") else {
            throw IronveilError.manifestMissing
        }
        return try load(from: url)
    }
}

/// An installed runtime.
public struct Runtime: Sendable {
    public let id: String
    public let url: URL
    /// Wine for ARM64 needs no Rosetta. It takes our additions as a driver, see `ArmDriver`, and not as inserted libraries.
    var isARM: Bool { id.hasSuffix("-arm64") }
    var kind: Wine { isARM ? .native : .rosetta }

    var wineRoot: URL { url.appending(path: "wine") }
    var wine: URL { wineRoot.appending(path: "bin/wine") }
    var wineserver: URL { wineRoot.appending(path: "bin/wineserver") }
    var libraries: URL { wineRoot.appending(path: "lib/wine") }
}

public struct RuntimeManager: Sendable {
    /// Saves `url` as `destination` and reports progress from 0 to 1.
    public typealias Downloader =
        @Sendable (_ url: URL, _ destination: URL, _ progress: @escaping @Sendable (Double) -> Void) async throws -> Void

    public enum Progress: Sendable, Equatable {
        case downloading(Double)
        case installing
    }

    public let paths: AppPaths
    public let manifest: RuntimeManifest
    private let download: Downloader
    /// Here only once Rosetta is installed.
    var rosetta = "/Library/Apple/usr/libexec/oah/libRosettaRuntime"

    public init(paths: AppPaths, manifest: RuntimeManifest, download: @escaping Downloader = RuntimeManager.urlSession) {
        self.paths = paths
        self.manifest = manifest
        self.download = download
    }

    /// The runtime, or nil when it still has to be installed. The manifest is written last, so it marks a whole install.
    public var installed: Runtime? {
        let runtime = Runtime(id: manifest.id, url: paths.runtimes.appending(path: manifest.id, directoryHint: .isDirectory))
        let marker = runtime.url.appending(path: "manifest.json")
        let ready = FileManager.default.fileExists(atPath: marker.path)
            && FileManager.default.isExecutableFile(atPath: runtime.wine.path)
        return ready ? runtime : nil
    }

    public func install(progress: @escaping @Sendable (Progress) -> Void = { _ in }) async throws -> Runtime {
        if let installed { return installed }
        // Asked before the download, because a new Mac has no Rosetta, and Wine would only fail after it.
        guard manifest.arch != "x86_64" || FileManager.default.fileExists(atPath: rosetta) else { throw IronveilError.rosettaMissing }
        let manager = FileManager.default
        try manager.createDirectory(at: paths.downloads, withIntermediateDirectories: true)
        try manager.createDirectory(at: paths.runtimes, withIntermediateDirectories: true)

        guard let graphics = manifest.graphics else { return try await installWhole(progress: progress) }

        // Wine is about five times larger than the graphics layer, so it counts for that share of the bar.
        let meter = ProgressMeter(weights: [0.84, 0.16]) { progress(.downloading($0)) }
        async let wineArchive = fetch(manifest.wine) { meter.update(0, $0) }
        async let graphicsArchive = fetch(graphics) { meter.update(1, $0) }
        let archives = try await (wine: wineArchive, graphics: graphicsArchive)

        progress(.installing)
        // Built in a folder of this run's own and moved into place whole, so a failure leaves nothing half installed.
        let staging = paths.runtimes.appending(path: ".staging-\(UUID().uuidString)", directoryHint: .isDirectory)
        try manager.createDirectory(at: staging, withIntermediateDirectories: true)
        defer { try? manager.removeItem(at: staging) }

        async let wineFiles = unpack(archives.wine, into: staging.appending(path: "wine-archive"))
        async let graphicsFiles = unpack(archives.graphics, into: staging.appending(path: "graphics-archive"))
        let unpacked = try await (wine: wineFiles, graphics: graphicsFiles)

        guard let wineBinary = find("wine", inFolderNamed: "bin", below: unpacked.wine) else {
            throw IronveilError.damagedArchive(file: manifest.wine.file)
        }
        guard let installer = find("install.sh", inFolderNamed: nil, below: unpacked.graphics) else {
            throw IronveilError.damagedArchive(file: graphics.file)
        }
        let result = staging.appending(path: "runtime", directoryHint: .isDirectory)
        try manager.createDirectory(at: result, withIntermediateDirectories: true)
        let wineRoot = result.appending(path: "wine", directoryHint: .isDirectory)
        let graphicsRoot = result.appending(path: "graphics", directoryHint: .isDirectory)
        try manager.moveItem(at: wineBinary.deletingLastPathComponent().deletingLastPathComponent(), to: wineRoot)
        try manager.moveItem(at: installer.deletingLastPathComponent(), to: graphicsRoot)
        try await Tool.check(graphicsRoot.appending(path: "install.sh"), [wineRoot.path])
        try saveSpace(graphics: graphicsRoot, libraries: wineRoot.appending(path: "lib/wine"))

        let installed = try finish(result)

        // The archives are not needed again.
        try? manager.removeItem(at: archives.wine)
        try? manager.removeItem(at: archives.graphics)
        return installed
    }

    // MARK: Steps

    /// Wine for ARM64 is signed as a whole, so its folder is used as it comes.
    private func installWhole(progress: @escaping @Sendable (Progress) -> Void) async throws -> Runtime {
        let archive = try await fetch(manifest.wine) { progress(.downloading($0)) }
        progress(.installing)
        let manager = FileManager.default
        let staging = paths.runtimes.appending(path: ".staging-\(UUID().uuidString)", directoryHint: .isDirectory)
        defer { try? manager.removeItem(at: staging) }
        _ = try await unpack(archive, into: staging)
        guard manager.fileExists(atPath: staging.appending(path: "wine/wine.app").path) else {
            throw IronveilError.damagedArchive(file: manifest.wine.file)
        }
        let installed = try finish(staging)
        try? manager.removeItem(at: archive)
        return installed
    }

    /// Writes the manifest last, and moves everything into place whole.
    private func finish(_ folder: URL) throws -> Runtime {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys, .withoutEscapingSlashes]
        try encoder.encode(manifest).write(to: folder.appending(path: "manifest.json"))
        try FileManager.default.moveItem(at: folder, to: paths.runtimes.appending(path: manifest.id, directoryHint: .isDirectory))
        guard let installed else { throw IronveilError.damagedArchive(file: manifest.wine.file) }
        return installed
    }

    private func fetch(
        _ part: RuntimeManifest.Part, progress: @escaping @Sendable (Double) -> Void
    ) async throws -> URL {
        try await PartFetcher(folder: paths.downloads, download: download).fetch(part, progress: progress)
    }

    private func unpack(_ archive: URL, into folder: URL) async throws -> URL {
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let status = try await Tool.run(URL(filePath: "/usr/bin/tar"), ["-xf", archive.path, "-C", folder.path])
        guard status == 0 else { throw IronveilError.damagedArchive(file: archive.lastPathComponent) }
        return folder
    }

    private func find(_ name: String, inFolderNamed parent: String?, below folder: URL) -> URL? {
        let files = FileManager.default.enumerator(at: folder, includingPropertiesForKeys: nil)
        while let file = files?.nextObject() as? URL {
            guard file.lastPathComponent == name else { continue }
            if parent == nil || file.deletingLastPathComponent().lastPathComponent == parent { return file }
        }
        return nil
    }

    /// The installer copies the graphics files into Wine. Share the two copies, and drop those for other processors.
    private func saveSpace(graphics: URL, libraries: URL) throws {
        let manager = FileManager.default
        for folder in try manager.contentsOfDirectory(at: graphics, includingPropertiesForKeys: nil) {
            let name = folder.lastPathComponent
            guard name.hasSuffix("-windows") || name.hasSuffix("-unix") else { continue }
            let installed = libraries.appending(path: name, directoryHint: .isDirectory)
            if manager.fileExists(atPath: installed.path) {
                try FileCloning.shareIdenticalFiles(below: folder, with: installed)
            } else {
                try manager.removeItem(at: folder)
            }
        }
    }

    static func sha256(of file: URL) throws -> String {
        let handle = try FileHandle(forReadingFrom: file)
        defer { try? handle.close() }
        var hash = SHA256()
        while let chunk = try handle.read(upToCount: 1 << 20), !chunk.isEmpty { hash.update(data: chunk) }
        return hash.finalize().map { String(format: "%02x", $0) }.joined()
    }

    public static let urlSession: Downloader = { url, destination, progress in
        let observation = ObservationBox()
        defer { observation.clear() }
        try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, Error>) in
            // The temporary file is deleted when this closure returns, so it has to be moved inside it.
            let task = URLSession.shared.downloadTask(with: url) { file, response, error in
                do {
                    if let error { throw error }
                    guard let file, let http = response as? HTTPURLResponse, http.statusCode == 200 else {
                        throw URLError(.badServerResponse)
                    }
                    try FileManager.default.moveItem(at: file, to: destination)
                    continuation.resume()
                } catch {
                    continuation.resume(throwing: error)
                }
            }
            observation.set(task.progress.observe(\.fractionCompleted) { value, _ in progress(value.fractionCompleted) })
            task.resume()
        }
    }
}

/// Downloads one pinned file, and deletes it when it is not the expected one.
struct PartFetcher: Sendable {
    let folder: URL
    let download: RuntimeManager.Downloader

    func fetch(_ part: RuntimeManifest.Part, progress: @escaping @Sendable (Double) -> Void) async throws -> URL {
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let file = folder.appending(path: part.file)
        if FileManager.default.fileExists(atPath: file.path) {
            if try RuntimeManager.sha256(of: file) == part.sha256 {
                progress(1)
                return file
            }
            try FileManager.default.removeItem(at: file)
        }
        do {
            try await download(part.url, file, progress)
        } catch {
            throw IronveilError.downloadFailed(file: part.file, reason: error.localizedDescription)
        }
        guard try RuntimeManager.sha256(of: file) == part.sha256 else {
            try FileManager.default.removeItem(at: file)
            throw IronveilError.hashMismatch(file: part.file)
        }
        return file
    }
}

/// Joins the progress of several downloads. Protected by a lock, because each download reports from its own thread.
private final class ProgressMeter: @unchecked Sendable {
    private let lock = NSLock()
    private let weights: [Double]
    private var values: [Double]
    private let report: @Sendable (Double) -> Void

    init(weights: [Double], report: @escaping @Sendable (Double) -> Void) {
        self.weights = weights
        self.values = weights.map { _ in 0 }
        self.report = report
    }

    func update(_ index: Int, _ value: Double) {
        let total = lock.withLock {
            values[index] = value
            return zip(weights, values).reduce(0) { $0 + $1.0 * $1.1 }
        }
        report(total)
    }
}

/// Keeps a progress observation alive until the download ends. Protected by a lock.
private final class ObservationBox: @unchecked Sendable {
    private let lock = NSLock()
    private var observation: NSKeyValueObservation?

    func set(_ value: NSKeyValueObservation) { lock.withLock { observation = value } }
    func clear() { lock.withLock { observation?.invalidate(); observation = nil } }
}
