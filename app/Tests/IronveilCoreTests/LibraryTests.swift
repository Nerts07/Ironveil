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
            added: Date(timeIntervalSinceReferenceDate: 1000), settings: GameSettings(frameCap: nil, arguments: ["-w", "a b"], fasterLights: true, sharpPicture: true, lessLag: false, performance: true))
        try store.save([game])
        #expect(try store.load() == [game])
    }

    @Test func readsALibraryFromBeforeNewSettings() throws {
        let scratch = try Scratch()
        let game = Game(
            name: "a", executable: scratch.url.appending(path: "a.exe"), settings: GameSettings(frameCap: 30, arguments: ["-w"]))
        let store = LibraryStore(url: scratch.url.appending(path: "library.json"))
        try store.save([game])
        let text = try String(contentsOf: store.url, encoding: .utf8)
        let lines = text.split(separator: "\n").filter { !$0.contains(/"(fasterLights|sharpPicture|lessLag|performance)"/) }
        let old = lines.joined(separator: "\n").replacing(/,(\s*})/) { $0.1 }
        #expect(old != text && !old.contains(/fasterLights|sharpPicture|lessLag|performance/))
        try old.write(to: store.url, atomically: true, encoding: .utf8)
        #expect(try store.load() == [game])
    }

    @Test func turnsSharpPictureOnAgainForSteamOnce() throws {
        let scratch = try Scratch()
        let store = LibraryStore(url: scratch.url.appending(path: "library.json"))
        var steam = SteamRunner.game(in: AppPaths(root: scratch.url))
        #expect(steam.settings.sharpPicture)
        steam.settings.sharpPicture = false
        steam.steamGames["70"] = GameSettings(frameCap: 30, sharpPicture: true)
        let game = Game(name: "a", executable: scratch.url.appending(path: "a.exe"))
        try store.save([steam, game])
        #expect(try store.load() == [steam, game])  // the player's own choice

        let text = try String(contentsOf: store.url, encoding: .utf8)
        for (version, sharp) in [(1, false), (2, true)] {
            let old = text.replacing("\"version\" : 3", with: "\"version\" : \(version)")
            #expect(old != text)
            try old.write(to: store.url, atomically: true, encoding: .utf8)
            let new = try store.load()
            #expect(new.map(\.settings.sharpPicture) == [sharp, false])
            // In these versions, the switch of Steam held for all of its games.
            #expect(new[0].steamGames["70"] == GameSettings(frameCap: 30, sharpPicture: sharp))
        }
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

    @Test func leavesOutTheLoadingPictureOfUnrealGames() throws {
        let scratch = try Scratch()
        for file in [
            "Unreal/Game.exe", "Unreal/Engine/Binaries/a", "Unreal/Project/Binaries/Win64/Game.exe",
            "NoEngine/Project/Binaries/Win64/Game.exe", "Other/Game.exe", "Other/Engine/a", "Other/Data/a",
        ] { try scratch.write(file) }
        func options(_ path: String, kind: Game.Kind = .windows, own: [String] = ["Map", "-w"]) -> [String] {
            Game(kind: kind, name: "a", executable: scratch.url.appending(path: path), settings: GameSettings(arguments: own))
                .startArguments
        }
        #expect(options("Unreal/Game.exe") == ["Map", "-w", "-nosplash"])
        #expect(options("Unreal/Project/Binaries/Win64/Game.exe") == ["Map", "-w", "-nosplash"])
        #expect(options("Unreal/Game.exe", own: ["-NoSplash"]) == ["-NoSplash"])
        #expect(options("Unreal/Game.exe", kind: .steam) == ["Map", "-w"])
        #expect(options("NoEngine/Project/Binaries/Win64/Game.exe") == ["Map", "-w"])
        #expect(options("Other/Game.exe") == ["Map", "-w"])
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

    @Test func namesTheProgramAfterTheGame() throws {
        let scratch = try Scratch()
        let paths = AppPaths(root: scratch.url)
        let game = Game(name: "Ünï: 冒険/2", executable: scratch.url.appending(path: "a.exe"))
        let library = try scratch.write("app/a.dylib", "one"), copy = scratch.url.appending(path: "app_name.dylib")
        let expected = [
            "DYLD_INSERT_LIBRARIES": copy.path, "IRONVEIL_APP_NAME_FOLDER": scratch.url.appending(path: "names").path,
            "IRONVEIL_APP_NAME": "Ünï- 冒険-2",
        ]
        #expect(AppName.environment(for: game, in: paths, library: library) == expected)
        // A new Ironveil brings a new library, and a game that still runs keeps its file when the app is gone.
        try scratch.write("app/a.dylib", "two")
        #expect(AppName.environment(for: game, in: paths, library: library) == expected)
        try FileManager.default.removeItem(at: library)
        #expect(try String(contentsOf: copy, encoding: .utf8) == "two")
        #expect(AppName.environment(for: game, in: paths, library: library).isEmpty)
        #expect(AppName.environment(for: game, in: paths, library: nil).isEmpty)
        // A colon would make two paths of one, and macOS would end the game for the missing file.
        let library2 = try scratch.write("app/a.dylib", "three")
        let colon = AppPaths(root: scratch.url.appending(path: "a:b"))
        #expect(AppName.environment(for: game, in: colon, library: library2).isEmpty)
    }

    @Test func showsThePerformanceOfGamesAndNotOfSteam() throws {
        let scratch = try Scratch()
        let paths = AppPaths(root: scratch.url), library = try scratch.write("app/a.dylib")
        func environment(_ kind: Game.Kind, _ wanted: Bool = true, inSteam: Bool = false) -> [String: String] {
            var game = Game(kind: kind, name: "a", executable: URL(filePath: "/a"), settings: GameSettings(performance: wanted))
            if inSteam { game.steamGames["70"] = GameSettings(performance: true) }
            return PerformanceDisplay.environment(for: game, in: paths, openGL: library)
        }
        let openGL = ["MTL_HUD_ELEMENTS": PerformanceDisplay.elements, "IRONVEIL_GL_DISPLAY": scratch.url.appending(path: "gl_display.dylib").path]
        #expect(environment(.windows, false).isEmpty && environment(.steam, false).isEmpty)
        #expect(environment(.windows) == openGL.merging(["MTL_HUD_ENABLED": "1"]) { $1 })
        #expect(environment(.steam) == openGL.merging(["IRONVEIL_PERFORMANCE": "1"]) { $1 })
        #expect(environment(.steam, false, inSteam: true) == openGL)  // the rules for this game do the rest
        #expect(environment(.oldMac) == ["MTL_HUD_ELEMENTS": PerformanceDisplay.elements, "MTL_HUD_ENABLED": "1"])
    }

    @Test func loadsTheLibraryForLessLagOnlyWhenAsked() throws {
        let scratch = try Scratch()
        let paths = AppPaths(root: scratch.url)
        let library = try scratch.write("app/a.dylib", "one"), copy = scratch.url.appending(path: "less_lag.dylib").path
        func libraries(_ wanted: Bool, _ before: [String: String], _ library: URL?) -> String? {
            var environment = before
            let game = Game(name: "a", executable: scratch.url.appending(path: "a.exe"), settings: GameSettings(lessLag: wanted))
            LessLag.add(to: &environment, for: game, in: paths, library: library)
            return environment["DYLD_INSERT_LIBRARIES"]
        }
        let name = ["DYLD_INSERT_LIBRARIES": "/n.dylib"]
        #expect(libraries(false, name, library) == "/n.dylib")
        #expect(!FileManager.default.fileExists(atPath: copy))
        #expect(libraries(true, name, library) == "/n.dylib:\(copy)")
        #expect(libraries(true, [:], library) == copy)
        #expect(libraries(true, name, nil) == "/n.dylib")

        // Old Mac games get the same library, which then has to know where it is.
        var environment = ["A": "1"]
        LessLag.add(to: &environment, for: Game(kind: .oldMac, name: "m", executable: scratch.url.appending(path: "m.app")), in: paths, library: library)
        #expect(environment == ["A": "1", "DYLD_INSERT_LIBRARIES": copy, "IRONVEIL_LESS_LAG": "32silicon", "S32_EVENT_POLL_MS": "0"])

        environment = name
        KeepMode.add(to: &environment, in: paths, library: library)
        #expect(environment == ["DYLD_INSERT_LIBRARIES": "/n.dylib:" + scratch.url.appending(path: "keep_mode.dylib").path])
        let game = Game(name: "a", executable: scratch.url.appending(path: "a.exe"))
        var both: [String: String] = [:]
        LessLag.add(to: &both, for: game, in: paths, library: library, openGL: library)
        #expect(both == ["DYLD_INSERT_LIBRARIES": copy + ":" + scratch.url.appending(path: "bundle_gl.dylib").path])
        KeepMode.add(to: &environment, in: paths, library: nil)
        #expect(environment["DYLD_INSERT_LIBRARIES"]?.split(separator: ":").count == 2)
    }

    @Test func turnsRetinaModeOnAndOff() throws {
        let scratch = try Scratch()
        let before = "WINE REGISTRY Version 2\n\n[Control Panel\\\\Desktop] 1\n#time=1\n\"A\"=\"\u{e9}\"\n\n[Software\\\\Wine\\\\Fonts] 2\n\"LogPixels\"=dword:00000060\n"
        let file = scratch.url.appending(path: "user.reg")
        func after(_ wanted: Bool, wine: Wine = .native, display: Bool = true) throws -> String {
            try RetinaMode.set(wanted, in: scratch.url, wine: wine, display: display)
            return try String(contentsOf: file, encoding: .isoLatin1)
        }
        try Data(before.data(using: .isoLatin1)!).write(to: file)
        #expect(try after(false) == before)
        #expect(try after(true, display: false) == before)
        let on = try after(true)
        #expect(on.contains("\"A\"=\"\u{e9}\"\n\"LogPixels\"=dword:000000c0\n\n[Software"))
        #expect(on.contains(/\n\n\[Software\\\\Wine\\\\Mac Driver\] \d+\n"RetinaMode"="y"\n$/))
        #expect(on.contains("Fonts] 2\n\"LogPixels\"=dword:00000060"))
        #expect(try after(true) == on)
        let off = try after(false)
        #expect(off.contains("\"LogPixels\"=dword:00000060\n\n[Software") && off.contains("\"RetinaMode\"=\"n\""))
        #expect(!on.contains("AppCompatFlags"))

        // Without this entry, the older Wine makes the window of a full-screen game twice as large as the display.
        let entry = "\n@=\"~ HIGHDPIAWARE\"\n"
        let older = try after(true, wine: .rosetta)
        #expect(older.contains(/\n\n\[Software\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\AppCompatFlags\\\\Layers\] \d+\n@="~ HIGHDPIAWARE"\n$/))
        #expect(try after(true, wine: .rosetta) == older)
        #expect(try !after(true).contains(entry))
        #expect(try after(true, wine: .rosetta).contains(entry))
        #expect(try !after(false, wine: .rosetta).contains(entry))
    }

    @Test func writesTheFrameCap() {
        let capped = GraphicsConfig(settings: GameSettings(frameCap: 30)).text
        #expect(capped.contains("d3d11.preferredMaxFrameRate = 30\nd3d12.preferredMaxFrameRate = 30\n"))
        #expect(!GraphicsConfig(settings: GameSettings(frameCap: nil)).text.contains("preferredMaxFrameRate"))
    }

    @Test func turnsOffTheDepthBoundsTestOnlyWhenAsked() {
        #expect(!GraphicsConfig(settings: GameSettings()).text.contains("emulateDepthBounds"))
        #expect(GraphicsConfig(settings: GameSettings(fasterLights: true)).text.hasSuffix("\nd3d12.emulateDepthBounds = False\n"))
    }

    @Test func addsWindowsFontsOnce() throws {
        let scratch = try Scratch()
        try scratch.write("mac/Arial.ttf", "arial")
        try scratch.write("mac/Impact.ttf", "impact")
        let template = scratch.url.appending(path: "template"), prefix = scratch.url.appending(path: "prefix")
        try WindowsFonts.add(to: template, from: scratch.url.appending(path: "mac"))
        let own = try scratch.write("prefix/drive_c/windows/Fonts/arial.ttf", "the game's own")
        try WindowsFonts.add(to: prefix, fromTemplate: template)
        #expect(try String(contentsOf: own, encoding: .utf8) == "the game's own")
        let names = try FileManager.default.contentsOfDirectory(atPath: own.deletingLastPathComponent().path)
        #expect(names.sorted() == ["arial.ttf", "impact.ttf"])
    }

    @Test func addsFontsFromManyProcessesAtOnce() async throws {
        let scratch = try Scratch()
        for name in WindowsFonts.names.values { try scratch.write("mac/" + name, name) }
        let prefix = scratch.url.appending(path: "prefix"), source = scratch.url.appending(path: "mac")
        try await withThrowingTaskGroup(of: Void.self) { group in
            for _ in 0..<16 { group.addTask { try WindowsFonts.add(to: prefix, from: source) } }
            try await group.waitForAll()
        }
        let fonts = try FileManager.default.contentsOfDirectory(atPath: prefix.path + "/drive_c/windows/Fonts")
        #expect(Set(fonts) == Set(WindowsFonts.names.keys))
    }

    @Test func thisMacHasEveryWindowsFont() {
        for name in WindowsFonts.names.values {
            #expect(FileManager.default.fileExists(atPath: WindowsFonts.systemFolder.appending(path: name).path), "\(name)")
        }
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
