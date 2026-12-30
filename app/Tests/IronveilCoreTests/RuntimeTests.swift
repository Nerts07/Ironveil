import Foundation
import Testing
@testable import IronveilCore

@Suite struct RuntimeTests {
    /// Two tiny archives with the same layout as the real ones.
    private func makeManager(
        _ scratch: Scratch, breakHash: Bool = false
    ) async throws -> RuntimeManager {
        try scratch.write("src/Wine.app/Contents/wine/bin/wine", "#!/bin/sh\n")
        try FileManager.default.setAttributes(
            [.posixPermissions: 0o755], ofItemAtPath: scratch.url.path + "/src/Wine.app/Contents/wine/bin/wine")
        try scratch.write("src/Wine.app/Contents/wine/lib/wine/x86_64-windows/d3d11.dll", "wine's own")
        try scratch.write("src/v1/x86_64-windows/d3d11.dll", "from graphics")
        try scratch.write("src/v1/aarch64-windows/d3d11.dll", "other processor")
        try scratch.write("src/v1/LICENSE", "terms")
        let installer = try scratch.write(
            "src/v1/install.sh", "#!/bin/sh\ncp \"$(dirname \"$0\")\"/x86_64-windows/* \"$1/lib/wine/x86_64-windows/\"\n")
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: installer.path)

        func part(_ name: String, _ folder: String) async throws -> RuntimeManifest.Part {
            let archive = scratch.url.appending(path: "server/\(name)")
            try FileManager.default.createDirectory(
                at: archive.deletingLastPathComponent(), withIntermediateDirectories: true)
            try await Tool.check(
                URL(filePath: "/usr/bin/tar"), ["-czf", archive.path, "-C", scratch.url.path + "/src", folder])
            let hash = breakHash ? String(repeating: "0", count: 64) : try RuntimeManager.sha256(of: archive)
            return .init(version: "1", file: name, url: archive, sha256: hash, license: "test")
        }
        let manifest = RuntimeManifest(
            id: "test", arch: "x86_64", wine: try await part("wine.tgz", "Wine.app"),
            graphics: try await part("graphics.tgz", "v1"))
        return RuntimeManager(paths: AppPaths(root: scratch.url.appending(path: "home")), manifest: manifest) {
            try FileManager.default.copyItem(at: $0, to: $1)
            $2(1)
        }
    }

    @Test func installsBothParts() async throws {
        let scratch = try Scratch()
        let manager = try await makeManager(scratch)
        #expect(manager.installed == nil)
        let runtime = try await manager.install()
        #expect(manager.installed != nil)
        let dll = runtime.libraries.appending(path: "x86_64-windows/d3d11.dll")
        #expect(try String(contentsOf: dll, encoding: .utf8) == "from graphics")
        let graphics = try FileManager.default.contentsOfDirectory(atPath: runtime.url.path + "/graphics")
        #expect(graphics.contains("LICENSE") && !graphics.contains("aarch64-windows"))
        // Nothing is left behind: no staging folder and no archives.
        #expect(try FileManager.default.contentsOfDirectory(atPath: manager.paths.runtimes.path) == ["test"])
        #expect(try FileManager.default.contentsOfDirectory(atPath: manager.paths.downloads.path).isEmpty)
    }

    @Test func asksForRosettaBeforeTheDownload() async throws {
        let scratch = try Scratch()
        var manager = try await makeManager(scratch)
        manager.rosetta = scratch.url.path + "/missing"
        await #expect(throws: IronveilError.rosettaMissing) { try await manager.install() }
        #expect(!FileManager.default.fileExists(atPath: manager.paths.downloads.path))
    }

    @Test func refusesAFileWithTheWrongHash() async throws {
        let scratch = try Scratch()
        let manager = try await makeManager(scratch, breakHash: true)
        await #expect(throws: IronveilError.self) { try await manager.install() }
        #expect(manager.installed == nil)
        #expect(try FileManager.default.contentsOfDirectory(atPath: manager.paths.downloads.path).isEmpty)
    }

    @Test(arguments: [("manifest", 2), ("manifest-arm64", 1)]) func theRealManifestIsValid(name: String, count: Int) throws {
        let file = URL(filePath: #filePath).deletingLastPathComponent().appending(path: "../../../runtime/\(name).json")
        let manifest = try RuntimeManifest.load(from: file.standardizedFileURL)
        let parts = [manifest.wine, manifest.graphics].compactMap { $0 }
        #expect(parts.count == count)  // Wine for ARM64 brings its graphics along
        for part in parts {
            #expect(part.sha256.count == 64 && part.url.scheme == "https" && part.url.lastPathComponent == part.file)
        }
    }
}

@Suite struct FileCloningTests {
    @Test func sharesOnlyIdenticalFiles() throws {
        let scratch = try Scratch()
        let block = String(repeating: "a", count: 100_000)
        try scratch.write("source/same.dll", block)
        try scratch.write("source/changed.dll", block)
        try scratch.write("target/sub/same.dll", block)
        let changed = try scratch.write("target/changed.dll", String(repeating: "b", count: 100_000))
        let alone = try scratch.write("target/alone.dll", block)
        let shared = try FileCloning.shareIdenticalFiles(
            below: scratch.url.appending(path: "target"), with: scratch.url.appending(path: "source"))
        #expect(shared == 100_000)
        #expect(try String(contentsOf: changed, encoding: .utf8).hasPrefix("b"))
        #expect(try String(contentsOf: alone, encoding: .utf8) == block)
        #expect(try String(contentsOf: scratch.url.appending(path: "target/sub/same.dll"), encoding: .utf8) == block)
    }
}
