import Foundation
import Testing
@testable import IronveilCore

@Suite struct LibraryTests {
    @Test func savesAndLoadsGames() throws {
        let scratch = try Scratch()
        let store = LibraryStore(url: scratch.url.appending(path: "home/library.json"))
        #expect(try store.load().isEmpty)
        let game = Game(
            name: "Ünïcode 冒険", executable: scratch.url.appending(path: "My Games/a b.exe"),
            added: Date(timeIntervalSinceReferenceDate: 1000), settings: GameSettings(frameCap: nil, arguments: ["-w", "a b"]))
        try store.save([game])
        #expect(try store.load() == [game])
    }

    @Test func keepsADamagedLibrary() throws {
        let scratch = try Scratch()
        let file = try scratch.write("library.json", "{ not json")
        #expect(try LibraryStore(url: file).load().isEmpty)
        let kept = try FileManager.default.contentsOfDirectory(atPath: scratch.url.path)
        #expect(kept.count == 1 && kept[0].hasPrefix("library-damaged-"))
    }

    @Test func namesAGameAfterItsProductOrItsFile() throws {
        let scratch = try Scratch()
        let named = try scratch.write("bg.exe", FakeExe(productName: "Big Game").data())
        let plain = try scratch.write("Little Game.exe", FakeExe().data())
        #expect(try Game.open(named).game.name == "Big Game")
        #expect(try Game.open(plain).game.name == "Little Game")
    }

    @Test func sharesOnlyTheFolderAGameNeeds() throws {
        let scratch = try Scratch()
        func root(_ path: String) -> String {
            Game.rootFolder(for: scratch.url.appending(path: path)).standardizedFileURL.path
        }
        let base = scratch.url.standardizedFileURL.path
        #expect(root("Plain/game.exe") == base + "/Plain")
        #expect(root("Unreal/Project/Binaries/Win64/game.exe") == base + "/Unreal/Project")
        try scratch.write("Unreal/Engine/file")
        #expect(root("Unreal/Project/Binaries/Win64/game.exe") == base + "/Unreal")
        #expect(root("Other/Win64/game.exe") == base + "/Other/Win64")
    }
}

@Suite struct RunnerTests {
    private func runner(_ scratch: Scratch) -> (GameRunner, AppPaths) {
        let paths = AppPaths(root: scratch.url)
        let runtime = Runtime(id: "test", url: scratch.url.appending(path: "runtimes/test"))
        return (GameRunner(paths: paths, runtime: runtime, prefixes: PrefixManager(paths: paths)), paths)
    }

    @Test func translatesPathsToWindows() throws {
        let scratch = try Scratch()
        let (runner, paths) = runner(scratch)
        let folder = scratch.url.appending(path: "My Gämes")
        let onDisk = Game(name: "a", executable: folder.appending(path: "bin/a b.exe"), sharedFolder: folder)
        #expect(try runner.windowsPath(of: onDisk) == #"G:\bin\a b.exe"#)

        var installed = onDisk
        installed.executable = paths.folder(for: onDisk.id).driveC.appending(path: "Program Files/Game/g.exe")
        #expect(try runner.windowsPath(of: installed) == #"C:\Program Files\Game\g.exe"#)

        // A folder whose name merely starts the same is not inside the shared folder.
        var outside = onDisk
        outside.executable = scratch.url.appending(path: "My Gämes 2/a.exe")
        #expect(throws: IronveilError.self) { try runner.windowsPath(of: outside) }
    }

    @Test func buildsItsOwnEnvironment() throws {
        let scratch = try Scratch()
        let environment = WineEnvironment.base(
            prefix: scratch.url, inherited: ["HOME": "/h", "WINEPREFIX": "/other", "DYLD_INSERT_LIBRARIES": "x"])
        #expect(environment["HOME"] == "/h")
        #expect(environment["WINEPREFIX"] == scratch.url.path)
        #expect(environment["DYLD_INSERT_LIBRARIES"] == nil)
    }

    @Test func writesTheFrameCap() {
        let capped = GraphicsConfig(settings: GameSettings(frameCap: 30)).text
        #expect(capped.contains("d3d11.preferredMaxFrameRate = 30\nd3d12.preferredMaxFrameRate = 30\n"))
        #expect(!GraphicsConfig(settings: GameSettings(frameCap: nil)).text.contains("preferredMaxFrameRate"))
    }

    @Test func closesOffTheRestOfTheDisk() throws {
        let scratch = try Scratch()
        let manager = FileManager.default
        let outside = try scratch.write("outside/keep.txt").deletingLastPathComponent()
        let prefix = scratch.url.appending(path: "prefix")
        let user = prefix.appending(path: "drive_c/users/me")
        let devices = prefix.appending(path: "dosdevices")
        try manager.createDirectory(at: user, withIntermediateDirectories: true)
        try manager.createDirectory(at: devices, withIntermediateDirectories: true)
        try manager.createSymbolicLink(atPath: devices.path + "/c:", withDestinationPath: "../drive_c")
        try manager.createSymbolicLink(atPath: devices.path + "/z:", withDestinationPath: "/")
        try manager.createSymbolicLink(at: user.appending(path: "Documents"), withDestinationURL: outside)

        try PrefixManager.closeOff(prefix)
        #expect(try manager.contentsOfDirectory(atPath: devices.path) == ["c:"])
        #expect(try manager.contentsOfDirectory(atPath: user.path + "/Documents").isEmpty)
        #expect(manager.fileExists(atPath: outside.path + "/keep.txt"))
    }
}
