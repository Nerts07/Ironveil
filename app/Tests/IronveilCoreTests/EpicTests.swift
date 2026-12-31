import Foundation
import Testing
@testable import IronveilCore

@Suite struct EpicTests {
    /// Stands in for Wine: writes down what it is asked, and `msiexec` makes the launcher when `installs` is true.
    private struct Setup {
        let scratch = try! Scratch()
        let paths: AppPaths, runtime: Runtime, game: Game, asked: URL, zip: URL

        init(installs: Bool = true) throws {
            paths = AppPaths(root: scratch.url.appending(path: "home"))
            game = EpicRunner.game(in: paths)
            asked = scratch.url.appending(path: "asked.txt")
            runtime = Runtime(id: "test", url: paths.runtimes.appending(path: "test"))
            zip = try scratch.write("server.msi", "Epic's installer")
            try scratch.write("home/templates/test/system.reg", "WINE REGISTRY Version 2\n")
            try scratch.write("home/templates/test/user.reg", "WINE REGISTRY Version 2\n")
            try scratch.write("home/templates/test/drive_c/windows/Fonts/arial.ttf")
            let make = installs ? "mkdir -p '\(game.executable.deletingLastPathComponent().path)' && echo exe > '\(game.executable.path)'" : ":"
            let copy = paths.folder(for: game.id).driveC.appending(path: "ironveil/EpicInstaller.msi").path
            try script("wine", "case \"$1\" in msiexec) cat '\(copy)' >> '\(asked.path)'; echo >> '\(asked.path)'; \(make);; esac")
            try script("wineserver", ":")
        }

        private func script(_ name: String, _ text: String) throws {
            let file = name == "wine" ? runtime.wine : runtime.wineserver
            try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
            try "#!/bin/sh\necho \(name) \"$*\" >> '\(asked.path)'\n\(text)\n".write(to: file, atomically: true, encoding: .utf8)
            try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: file.path)
        }

        func runner(_ heard: Heard = Heard()) throws -> EpicRunner {
            let part = RuntimeManifest.Part(version: "1", file: "EpicInstaller.msi", url: scratch.url, sha256: try RuntimeManager.sha256(of: zip), license: "test"), zip = zip
            return EpicRunner(paths: paths, runtime: runtime, prefixes: PrefixManager(paths: paths), installer: part, stage: { heard.add($0) }) { _, file, progress in
                try FileManager.default.copyItem(at: zip, to: file)
                progress(1)
            }
        }

        var lines: [String] { ((try? String(contentsOf: asked, encoding: .utf8)) ?? "").split(separator: "\n").map(String.init) }
        func forget() throws { try FileManager.default.removeItem(at: asked) }
    }

    final class Heard: @unchecked Sendable {
        private let lock = NSLock()
        private var stages: [SteamRunner.Stage] = []
        func add(_ stage: SteamRunner.Stage) { lock.withLock { stages.append(stage) } }
        var all: [SteamRunner.Stage] { lock.withLock { stages } }
    }

    private static let launcher = #"wine C:\Program Files\Epic Games\Launcher\Portal\Binaries\Win64\EpicGamesLauncher.exe"#

    @Test func installsOnceAndThenOnlyOpens() async throws {
        let setup = try Setup(), heard = Heard(), runner = try setup.runner(heard)
        _ = try await runner.run(setup.game)
        #expect(setup.lines == [#"wine msiexec /i C:\ironveil\EpicInstaller.msi /qn"#, "Epic's installer", "wineserver -w", Self.launcher, "wineserver -w"])
        #expect(heard.all.first == .downloading(0) && Array(heard.all.suffix(2)) == [.installing, .running])
        // Nothing of the installer is left.
        #expect(!FileManager.default.fileExists(atPath: setup.paths.folder(for: setup.game.id).driveC.appending(path: "ironveil/EpicInstaller.msi").path))
        #expect(try FileManager.default.contentsOfDirectory(atPath: setup.paths.downloads.path).isEmpty)

        try setup.forget()
        var game = setup.game
        game.settings.arguments = ["-silent"]
        let again = Heard()
        _ = try await setup.runner(again).run(game)
        #expect(setup.lines == [Self.launcher + " -silent", "wineserver -w"] && again.all == [.running])
    }

    @Test func saysWhenItWasNotInstalled() async throws {
        let setup = try Setup(installs: false), heard = Heard()
        await #expect(throws: IronveilError.epicNotInstalled) { try await setup.runner(heard).run(setup.game) }
        #expect(!heard.all.contains(.running) && !setup.lines.contains(Self.launcher))
    }

    @Test func asksItToEndBeforeItIsForced() async throws {
        let setup = try Setup()
        _ = try await setup.runner().run(setup.game)
        try setup.forget()
        try await setup.runner().stop(setup.game)
        #expect(Array(setup.lines.prefix(2)) == ["wine taskkill /IM EpicGamesLauncher.exe", "wineserver -w"] && setup.lines.last == "wineserver -k")
    }

    @Test func isAStoreOfItsOwn() throws {
        let scratch = try Scratch(), paths = AppPaths(root: scratch.url), store = LibraryStore(url: paths.library), game = EpicRunner.game(in: paths)
        #expect(game.kind.isStore && game.kind.usesWine && game.executable.path.hasPrefix(paths.folder(for: game.id).driveC.path))
        let windows = Game(name: "W", executable: URL(filePath: "/g/w.exe")), mac = Game(kind: .mac, name: "M", executable: URL(filePath: "/g/M.app"))
        try store.save([game, mac, windows])
        // Each file only has what its version of Ironveil knows.
        for (name, id) in [("library", windows.id), ("library.mac", mac.id), ("library.epic", game.id)] {
            let text = try String(contentsOf: scratch.url.appending(path: name + ".json"), encoding: .utf8)
            #expect([windows, mac, game].filter { text.contains($0.id.uuidString) }.map(\.id) == [id])
        }
        #expect(Set(try store.load().map(\.id)) == [game.id, mac.id, windows.id])
        // Its own windows are no game, but the games that it starts are.
        func isGame(_ name: String) -> Bool {
            FnKey.isWindowsGame(paths.appNames.appending(path: "wine-arm64/\(name).app/Contents/MacOS/wine"), besides: [game], in: paths)
        }
        #expect(!isGame("Epic Games") && isGame("RocketGame"))
    }

    @Test func backsUpSavesButNotTheLauncher() throws {
        let scratch = try Scratch(), paths = AppPaths(root: scratch.url), game = EpicRunner.game(in: paths), drive = "games/\(game.id.uuidString)/prefix/drive_c/"
        for file in ["users/me/AppData/Local/MyGame/Saved/SaveGames/1.sav", "users/me/AppData/Local/EpicGamesLauncher/Saved/Logs/a.log", "Program Files/Epic Games/Old/save/a.dat", "Program Files/Epic Games/Launcher/big.pak"] {
            try scratch.write(drive + file)
        }
        let found = SaveBackups(paths: paths, game: game).currentSaves().values.flatMap { $0 }.map(\.path).sorted()
        #expect(found.count == 2 && found.contains { $0.hasSuffix("1.sav") } && found.contains { $0.hasSuffix("a.dat") })
    }

    @Test func theRealPartIsValid() throws {
        let file = URL(filePath: #filePath).deletingLastPathComponent().appending(path: "../../../runtime/epic.json")
        let part = try JSONDecoder().decode(RuntimeManifest.Part.self, from: Data(contentsOf: file.standardizedFileURL))
        #expect(part.sha256.count == 64 && part.url.scheme == "https" && part.url.host()?.hasPrefix("epicgames-download") == true)
        #expect(part.url.lastPathComponent.contains(part.version) && part.file == "EpicInstaller.msi")
    }
}
