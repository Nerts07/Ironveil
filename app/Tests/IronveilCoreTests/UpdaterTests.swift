import Foundation
import Testing
@testable import IronveilCore

@Suite struct UpdaterTests {
    private let identifier = "app.ironveil.test"

    /// A small signed app. Its program is a script, and nothing starts it.
    @discardableResult
    private func makeApp(_ scratch: Scratch, _ path: String, version: String, identifier: String? = nil, system: String = "15.0") async throws -> URL {
        let info: [String: Any] = [
            "CFBundleIdentifier": identifier ?? self.identifier, "CFBundleExecutable": "run", "CFBundlePackageType": "APPL",
            "CFBundleShortVersionString": version, "LSMinimumSystemVersion": system,
        ]
        try scratch.write(path + "/Contents/Info.plist", PropertyListSerialization.data(fromPropertyList: info, format: .xml, options: 0))
        try scratch.write(path + "/Contents/Resources/note.txt", "from \(version)")
        let program = try scratch.write(path + "/Contents/MacOS/run", "#!/bin/sh\n")
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: program.path)
        let app = scratch.url.appending(path: path)
        try await Tool.check(URL(filePath: "/usr/bin/codesign"), ["--force", "--sign", "-", app.path])
        return app
    }

    /// What GitHub answers, with only the parts that matter here and one that does not.
    private func answer(tag: String, hash: String?, name: String = "Ironveil.zip", url: String = "https://example.com/Ironveil.zip") -> Data {
        let digest = hash.map { "\"sha256:\($0)\"" } ?? "null"
        return Data("""
            {"tag_name": "\(tag)", "draft": false, "body": " Faster.\\r\\n", "assets": [
              {"name": "notes.txt", "browser_download_url": "https://example.com/notes.txt", "digest": "sha256:1"},
              {"name": "\(name)", "browser_download_url": "\(url)", "digest": \(digest)}]}
            """.utf8)
    }

    /// Version 0.1 in a folder, and the release that `new` makes of the app that is handed to it.
    private func setUp(
        _ scratch: Scratch, tag: String = "v0.2", hash: String? = nil, new: (String) async throws -> Void
    ) async throws -> (Updater, Release) {
        let app = try await makeApp(scratch, "Applications/Ironveil.app", version: "0.1")
        try await new("new/Ironveil.app")
        let zip = scratch.url.appending(path: "server.zip")
        try await Tool.check(URL(filePath: "/usr/bin/ditto"), ["-c", "-k", "--keepParent", scratch.url.path + "/new/Ironveil.app", zip.path])
        let release = try #require(try Release(answer: answer(tag: tag, hash: hash ?? RuntimeManager.sha256(of: zip))))
        let updater = Updater(
            paths: AppPaths(root: scratch.url.appending(path: "home")), app: app, identifier: identifier, current: try #require(AppVersion("0.1"))
        ) { _, file, progress in
            try FileManager.default.copyItem(at: zip, to: file)
            progress(1)
        }
        return (updater, release)
    }

    private func note(_ updater: Updater) throws -> String {
        try String(contentsOf: updater.app.appending(path: "Contents/Resources/note.txt"), encoding: .utf8)
    }

    @Test func comparesVersionsByNumber() throws {
        func version(_ text: String) throws -> AppVersion { try #require(AppVersion(text)) }
        #expect(try version("0.10") > version("0.9"))
        #expect(try version("v1.0") > version("0.9.9"))
        #expect(try version("0.2.1") > version("0.2"))
        #expect(try version("0.2.0") == version("v0.2"))
        #expect(try version("v0.2").description == "0.2")
        for text in ["", "v", "1.", ".1", "1..2", "0.2-beta", "-1", "99999999999999999999"] { #expect(AppVersion(text) == nil, "\(text)") }
    }

    @Test func readsAReleaseFromGitHub() throws {
        let release = try #require(try Release(answer: answer(tag: "v0.2", hash: "abc")))
        #expect(release.version == AppVersion("0.2") && release.notes == "Faster.")
        #expect(release.archive.sha256 == "abc" && release.archive.file == "Ironveil.zip")
        // Without a checksum, the right file or a safe address, there is nothing to offer.
        #expect(try Release(answer: answer(tag: "v0.2", hash: nil)) == nil)
        #expect(try Release(answer: answer(tag: "v0.2", hash: "abc", name: "Other.zip")) == nil)
        #expect(try Release(answer: answer(tag: "v0.2", hash: "abc", url: "http://example.com/Ironveil.zip")) == nil)
        #expect(try Release(answer: answer(tag: "nightly", hash: "abc")) == nil)
    }

    @Test func putsTheNewAppInPlaceOfTheOldOne() async throws {
        let scratch = try Scratch()
        let (updater, release) = try await setUp(scratch) { try await makeApp(scratch, $0, version: "0.2") }
        try await updater.install(release)
        #expect(try note(updater) == "from 0.2")
        try await Tool.check(URL(filePath: "/usr/bin/codesign"), ["--verify", "--strict", updater.app.path])
        // Neither the old app nor the download is left.
        #expect(try FileManager.default.contentsOfDirectory(atPath: updater.app.deletingLastPathComponent().path) == ["Ironveil.app"])
        #expect(try FileManager.default.contentsOfDirectory(atPath: updater.paths.downloads.path).isEmpty)
    }

    @Test func keepsTheOldAppWhenTheDownloadIsDamaged() async throws {
        let scratch = try Scratch()
        let (updater, release) = try await setUp(scratch, hash: String(repeating: "0", count: 64)) { try await makeApp(scratch, $0, version: "0.2") }
        await #expect(throws: IronveilError.hashMismatch(file: "Ironveil.zip")) { try await updater.install(release) }
        #expect(try note(updater) == "from 0.1")
    }

    @Test func keepsTheOldAppWhenTheNewOneIsNotRight() async throws {
        let damaged = IronveilError.damagedArchive(file: "Ironveil.zip")
        func refuses(_ error: IronveilError, _ new: (Scratch, String) async throws -> Void) async throws {
            let scratch = try Scratch()
            let (updater, release) = try await setUp(scratch) { try await new(scratch, $0) }
            await #expect(throws: error) { try await updater.install(release) }
            #expect(try note(updater) == "from 0.1")
        }
        try await refuses(damaged) { try await makeApp($0, $1, version: "0.2", identifier: "com.example.other") }
        try await refuses(damaged) { try await makeApp($0, $1, version: "0.3") }
        try await refuses(damaged) {  // changed after it was signed
            try await makeApp($0, $1, version: "0.2")
            try $0.write($1 + "/Contents/Resources/note.txt", "changed")
        }
        try await refuses(.updateNeedsMacOS(version: "99.0")) { try await makeApp($0, $1, version: "0.2", system: "99.0") }
    }

    @Test func bringsIronveilMouse() async throws {
        let scratch = try Scratch(), manager = FileManager.default, file = MouseInstaller.file
        let app = try await makeApp(scratch, "new/Ironveil Mouse.app", version: "0.2"), zip = scratch.url.appending(path: "server.zip")
        try await Tool.check(URL(filePath: "/usr/bin/ditto"), ["-c", "-k", "--keepParent", app.path, zip.path])
        let release = try #require(try Release(answer: answer(tag: "v0.2", hash: RuntimeManager.sha256(of: zip), name: file), file: file))
        let locked = scratch.url.appending(path: "locked"), open = scratch.url.appending(path: "home/Applications")
        try manager.createDirectory(at: locked, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o555])
        func installer(_ identifier: String) -> MouseInstaller {
            MouseInstaller(paths: AppPaths(root: scratch.url.appending(path: "root")), identifier: identifier, folders: [locked, open], latest: { release }) { _, file, progress in
                try FileManager.default.copyItem(at: zip, to: file)
                progress(1)
            }
        }
        await #expect(throws: IronveilError.damagedArchive(file: file)) { try await installer("com.example.other").install() }
        #expect(try manager.contentsOfDirectory(atPath: open.path).isEmpty)
        let place = try await installer(identifier).install()
        #expect(place.path == open.path + "/Ironveil Mouse.app" && manager.fileExists(atPath: place.path + "/Contents/MacOS/run"))
        // One that is there already stays.
        try scratch.write("home/Applications/Ironveil Mouse.app/own.txt")
        #expect(try await installer(identifier).install() == place && manager.fileExists(atPath: place.path + "/own.txt"))
        // Without a release, there is a clear word.
        let none = MouseInstaller(paths: AppPaths(root: scratch.url), identifier: identifier, folders: [open], latest: { nil })
        await #expect(throws: IronveilError.self) { try await none.install() }
    }

    @Test func saysWhenItMayNotChangeItself() async throws {
        let scratch = try Scratch()
        let (updater, release) = try await setUp(scratch) { try await makeApp(scratch, $0, version: "0.2") }
        let folder = updater.app.deletingLastPathComponent().path
        try FileManager.default.setAttributes([.posixPermissions: 0o555], ofItemAtPath: folder)
        defer { try? FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: folder) }
        await #expect(throws: IronveilError.updateBlocked) { try await updater.install(release) }
        #expect(try note(updater) == "from 0.1")
    }

    @Test func opensTheAppOnlyAfterTheOldOneHasEnded() async throws {
        let scratch = try Scratch()
        let old = Process()
        old.executableURL = URL(filePath: "/bin/sleep")
        old.arguments = ["1"]
        try old.run()
        // `touch` stands for `open`: it leaves a file, and starts nothing.
        let mark = scratch.url.appending(path: "it's \"opened\"")
        try Updater.open(mark, after: old.processIdentifier, with: "/usr/bin/touch")
        try await Task.sleep(for: .milliseconds(400))
        #expect(old.isRunning && !FileManager.default.fileExists(atPath: mark.path))
        let latest = Date.now.addingTimeInterval(10)
        while !FileManager.default.fileExists(atPath: mark.path), Date.now < latest { try await Task.sleep(for: .milliseconds(50)) }
        #expect(!old.isRunning && FileManager.default.fileExists(atPath: mark.path))
    }
}
