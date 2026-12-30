import Foundation
import Testing
@testable import IronveilCore

@Suite struct FontEntryTests {
    /// The same form that Wine writes: backslashes are doubled, and each section starts with its name.
    private static let registry = #"""
        WINE REGISTRY Version 2
        ;; All keys relative to \\Machine

        [Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts] 1798497713
        #time=1dc7f
        "Arial (TrueType)"="Z:\\System\\Library\\Fonts\\Supplemental\\Arial.ttf"
        "Arial Unicode MS (TrueType)"="\\??\\unix\\System\\Library\\Fonts\\Supplemental\\Arial Unicode.ttf"
        "Impact (TrueType)"="Z:\\System\\Library\\Fonts\\Supplemental\\Impact.ttf"
        "Own (TrueType)"="Z:\\Users\\me\\Library\\Fonts\\Own.ttf"
        "Small Fonts"="smalle.fon"

        [Software\\Other] 1
        "Path"="Z:\\System\\Library\\Fonts\\Supplemental\\Arial.ttf"

        """#

    @Test func namesFontsThatAreThere() throws {
        let scratch = try Scratch()
        let file = try scratch.write("system.reg", Self.registry)
        try scratch.write("drive_c/windows/Fonts/arial.ttf")
        try WindowsFonts.correctEntries(in: scratch.url)
        let text = try String(contentsOf: file, encoding: .utf8)
        #expect(text.contains("\"Arial (TrueType)\"=\"arial.ttf\"\n"))
        // Impact is not in this Windows folder, and nobody has the own font. An entry without a file would stop Steam.
        #expect(!text.contains("Impact") && !text.contains("Own"))
        // Everything else stays as it is, letter by letter.
        #expect(text.contains(#""Arial Unicode MS (TrueType)"="\\??\\unix\\System"#))
        #expect(text.contains("\"Small Fonts\"=\"smalle.fon\"\n\n[Software\\\\Other] 1\n\"Path\"=\"Z:"))
        #expect(text.hasSuffix("Arial.ttf\"\n"))

        let date = try FileManager.default.attributesOfItem(atPath: file.path)[.modificationDate] as? Date
        try WindowsFonts.correctEntries(in: scratch.url)
        #expect(try String(contentsOf: file, encoding: .utf8) == text)
        #expect(date != nil)
        try WindowsFonts.correctEntries(in: scratch.url.appending(path: "no prefix"))
    }
}

@Suite struct SteamRunnerTests {
    private func runner(_ scratch: Scratch) throws -> (SteamRunner, steam: URL) {
        let paths = AppPaths(root: scratch.url.appending(path: "home"))
        let part = RuntimeManifest.Part(version: "1", file: "s.exe", url: scratch.url, sha256: "0", license: "test")
        let helper = try scratch.write("helper.exe", "ours, version 2")
        return (
            SteamRunner(
                paths: paths, runtime: Runtime(id: "test", url: scratch.url), prefixes: PrefixManager(paths: paths),
                parts: .init(installer: part, helper: helper)),
            scratch.url.appending(path: "Steam"))
    }

    @Test func knowsWhenSteamHasEnded() throws {
        let scratch = try Scratch(), log = SteamLog(scratch.url.appending(path: "Steam"))
        let start = "[2026-12-30 17:52:46] Startup - Steam Client launched with: \"steam.exe\" -noverifyfiles\r\n"
        let end = "[2026-12-30 18:01:30] Shutdown\r\n"
        #expect(!log.hasEnded)
        for (text, ended) in [(start, false), (start + end, true), (start + end + start, false)] {
            try scratch.write("Steam/logs/bootstrap_log.txt", text)
            #expect(log.hasEnded == ended)
        }
    }

    @Test func takesThePlaceOfTheBrowserProgram() throws {
        let scratch = try Scratch()
        let (runner, steam) = try runner(scratch)
        let folder = "Steam/bin/cef/cef.win64/"
        func text(_ name: String) throws -> String { try String(contentsOf: scratch.url.appending(path: folder + name), encoding: .utf8) }
        #expect(try !runner.placeHelper(in: steam))

        let first = String(repeating: "a", count: 6_000_000), second = String(repeating: "b", count: 6_000_000)
        try scratch.write(folder + "steamwebhelper.exe", first)
        #expect(try runner.placeHelper(in: steam))
        #expect(try text("steamwebhelper.exe") == "ours, version 2" && text("steamwebhelper_real.exe") == first)
        #expect(try runner.placeHelper(in: steam))
        #expect(try text("steamwebhelper_real.exe") == first)

        // An update of Steam brings a new one.
        try scratch.write(folder + "steamwebhelper.exe", second)
        #expect(try runner.placeHelper(in: steam))
        #expect(try text("steamwebhelper.exe") == "ours, version 2" && text("steamwebhelper_real.exe") == second)

        // A new Ironveil has a new one of ours. Steam's own must stay.
        try scratch.write(folder + "steamwebhelper.exe", "ours, version 1")
        #expect(try runner.placeHelper(in: steam))
        #expect(try text("steamwebhelper.exe") == "ours, version 2" && text("steamwebhelper_real.exe") == second)
    }

    @Test func knowsWhenSteamEndedForAnUpdate() throws {
        let scratch = try Scratch()
        let start = "[1] Startup - Steam Client launched with: steam.exe\n"
        let update = "[2] Update complete, launching Steam...\n[2] Shutdown\n"
        let file = try scratch.write("Steam/logs/bootstrap_log.txt", start + update)
        let log = SteamLog(scratch.url.appending(path: "Steam"))
        #expect(log.hasFinishedUpdate(since: 0) && log.endsWithUpdate(since: 0))
        // Only this run counts.
        let begin = log.length
        #expect(!log.hasFinishedUpdate(since: begin) && !log.endsWithUpdate(since: begin))
        // Steam has come back by itself, and the player has ended it after that.
        try (start + update + start + "[9] Shutdown\n").write(to: file, atomically: true, encoding: .utf8)
        #expect(log.hasFinishedUpdate(since: 0) && !log.endsWithUpdate(since: 0))
        // Steam has begun a new file.
        try update.write(to: file, atomically: true, encoding: .utf8)
        #expect(log.endsWithUpdate(since: 100_000))
        #expect(!SteamLog(scratch.url).endsWithUpdate(since: 0))
    }

    @Test func livesOnADriveOfItsOwn() throws {
        let scratch = try Scratch()
        let paths = AppPaths(root: scratch.url)
        let game = SteamRunner.game(in: paths)
        #expect(game.executable.path.hasPrefix(paths.folder(for: game.id).driveC.path))
        let store = LibraryStore(url: paths.library)
        try store.save([game])
        #expect(try store.load() == [game] && store.load()[0].kind == .steam)
    }

    @Test func theRealPartIsValid() throws {
        let file = URL(filePath: #filePath).deletingLastPathComponent().appending(path: "../../../runtime/steam.json")
        let part = try JSONDecoder().decode(RuntimeManifest.Part.self, from: Data(contentsOf: file.standardizedFileURL))
        #expect(part.sha256.count == 64 && part.url.scheme == "https" && part.url.host()?.hasSuffix(".steamstatic.com") == true)
    }
}
