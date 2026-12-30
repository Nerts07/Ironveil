import CoreGraphics
import Foundation
import ImageIO
import Testing
@testable import IronveilCore

@Suite struct SteamGamesTests {
    private let scratch: Scratch, paths: AppPaths
    private var steam: Game

    /// Two games: one with Unreal Engine and settings of its own, and an old one that follows Steam.
    init() throws {
        scratch = try Scratch()
        paths = AppPaths(root: scratch.url)
        steam = SteamRunner.game(in: paths)
        steam.settings.arguments = ["-silent"]
        steam.steamGames["548430"] = GameSettings(
            frameCap: nil, arguments: ["-dx11", "-name", "a b;%"], fasterLights: true, lessLag: false, performance: true, wine: .rosetta)
        let apps = "games/\(steam.id.uuidString)/prefix/drive_c/Program Files (x86)/Steam/steamapps/"
        func add(_ id: String, _ name: String, _ files: [String], state: Int = 4) throws {
            try scratch.write(apps + "appmanifest_\(id).acf", "\"AppState\"\n{\n\t\"appid\"\t\t\"\(id)\"\n\t\"name\"\t\t\"\(name)\"\n\t\"StateFlags\"\t\t\"\(state)\"\n\t\"LastPlayed\"\t\t\"\(id == "70" ? "1798633432" : "0")\"\n\t\"installdir\"\t\t\"\(name)\"\n}\n")
            for file in files { try scratch.write(apps + "common/\(name)/\(file)") }
        }
        try add("548430", "Deep Rock Galactic", [
            "FSD.exe", "FSD/Binaries/Win64/FSD-Win64-Shipping.exe", "Tool.exe", "Engine/Binaries/Win64/CrashReportClient.exe",
            "_CommonRedist/vcredist/2019/VC_redist.x64.exe",
        ])
        try add("70", "Half-Life", ["hl.exe", "tool.exe"])
        try add("9", "Still Loading", ["a.exe"], state: 1026)
        try add("228980", "Steamworks Shared", ["a.exe"])
        try scratch.write(apps + "appmanifest_1.acf", "\"appid\" \"1\" \"StateFlags\" \"4\" \"name\" \"Bad\" \"installdir\" \"../..\"")
    }

    private var games: [SteamGame] { SteamGames.installed(in: paths.folder(for: steam.id)) }

    @Test func findsTheGamesAndTheirPrograms() {
        #expect(games.map(\.name) == ["Deep Rock Galactic", "Half-Life"])
        #expect(games[0].lastPlayed == nil && games[1].lastPlayed == Date(timeIntervalSince1970: 1_798_633_432))
        #expect(games[0].usesUnrealEngine && !games[1].usesUnrealEngine)
        #expect(games[0].programs == ["FSD.exe", "FSD-Win64-Shipping.exe", "Tool.exe"])
        #expect(SteamGames.arguments(for: games[0], of: steam) == ["-dx11", "-name", "a b;%", "-nosplash"])
        #expect(SteamGames.arguments(for: games[1], of: steam).isEmpty)  // not the ones of Steam itself
    }

    @Test func startsSteamInTheWayThatTheGameWants() {
        var steam = steam
        let old = games[1]
        #expect(steam.settings.picture == .sharp && steam.settings(for: old).picture == .sharp)
        steam.set(.sharp, for: old)
        #expect(steam.steamGames["70"] == nil)  // nothing new, so it goes on following Steam
        steam.set(.original, for: old)
        #expect(steam.settings(for: old).picture == .original && steam.settings.picture == .sharp)
        #expect(steam.ready(for: old).settings.picture == .original && steam.ready(for: old).settings.arguments == ["-silent"])
        #expect(steam.ready(for: games[0]).settings.wine == .rosetta && steam.ready(for: games[0]).settings.picture == .original)
    }

    @Test func writesRulesForTheNewWine() throws {
        try SteamGames.write(for: steam, in: paths)
        let place = try #require(SteamGames.environment(for: steam, in: paths, isARM: true)["WINE_COMPATDB_FILE"])
        let lines = try String(contentsOfFile: place, encoding: .utf8).split(separator: "\n").map(String.init)
        func config(_ id: String) -> String { #"env=DXMT_CONFIG_FILE=C:\ironveil\steam-\#(id).conf;env=MULLION_CONFIG_FILE=C:\ironveil\steam-\#(id).conf"# }
        #expect(lines == [
            "exe=steam:548430;env=IRONVEIL_LESS_LAG=off;env=MTL_HUD_ENABLED=1;env=MTL_HUD_ELEMENTS=fps,frameinterval,frameintervalgraph;env=IRONVEIL_FRAME_RATE=;" + config("548430"),
            #"exe=FSD-Win64-Shipping.exe;arguments=-dx11 -name "a b%3B%25" -nosplash"#,
            #"exe=FSD.exe;arguments=-dx11 -name "a b%3B%25" -nosplash"#,
            "exe=steam:70;env=IRONVEIL_LESS_LAG=;env=MTL_HUD_ENABLED=;env=MTL_HUD_ELEMENTS=fps,frameinterval,frameintervalgraph;env=IRONVEIL_FRAME_RATE=60;" + config("70"),
        ])
        let folder = paths.folder(for: steam.id).driveC.appending(path: "ironveil")
        #expect(try !String(contentsOf: folder.appending(path: "steam-548430.conf"), encoding: .utf8).contains("preferredMaxFrameRate"))
        #expect(try String(contentsOf: folder.appending(path: "steam-70.conf"), encoding: .utf8).contains("d3d11.preferredMaxFrameRate = 60"))
    }

    @Test func writesSectionsForTheOlderWine() {
        let parts = SteamGames.sections(for: games, of: steam).components(separatedBy: "[")
        #expect(parts.count == 3 && parts[0].contains("d3d11.preferredMaxFrameRate = 60"))
        #expect(parts[2] == "FSD.exe]\nd3d11.preferredMaxFrameRate = 0\nd3d12.preferredMaxFrameRate = 0\nd3d12.emulateDepthBounds = False\n")
        let lines = SteamGames.environment(for: steam, in: paths, isARM: false)["IRONVEIL_GAMES"]?.split(separator: "\n")
        #expect(lines?.first == "Deep Rock Galactic\tIRONVEIL_LESS_LAG=off\tMTL_HUD_ENABLED=1\tMTL_HUD_ELEMENTS=fps,frameinterval,frameintervalgraph\tIRONVEIL_FRAME_RATE=")
        #expect(lines?.last?.hasPrefix("Half-Life\tIRONVEIL_LESS_LAG=\tMTL_HUD_ENABLED=\t") == true && lines?.last?.hasSuffix("\tIRONVEIL_FRAME_RATE=60") == true)
    }

    /// The width of the largest picture in it.
    private func width(_ icon: Data?) -> Int? {
        guard let icon, let source = CGImageSourceCreateWithData(icon as CFData, nil) else { return nil }
        return (0..<CGImageSourceGetCount(source)).compactMap { CGImageSourceCreateImageAtIndex(source, $0, nil)?.width }.max()
    }

    private func picture(_ width: Int, _ height: Int) throws -> Data {
        let context = try #require(CGContext(
            data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue))
        let data = NSMutableData()
        let file = try #require(CGImageDestinationCreateWithData(data, "public.png" as CFString, 1, nil))
        CGImageDestinationAddImage(file, try #require(context.makeImage()), nil)
        #expect(CGImageDestinationFinalize(file))
        return data as Data
    }

    @Test func givesEachGameASharpIcon() throws {
        let place = "games/\(steam.id.uuidString)/prefix/drive_c/Program Files (x86)/Steam/"
        #expect(games[0].icon() == nil)  // nothing there yet
        try scratch.write(place + "steamapps/common/Deep Rock Galactic/FSD.exe", FakeExe(iconImages: [try picture(256, 256)]).data())
        try scratch.write(place + "steamapps/common/Half-Life/hl.exe", FakeExe(iconImages: [try picture(32, 32)]).data())
        #expect(width(games[0].icon()) == 256)
        #expect(width(games[1].icon()) == 32)  // better than none
        try scratch.write(place + "appcache/librarycache/70/0a1b/library_600x900.jpg", try picture(300, 450))
        #expect(width(games[1].icon()) == 300)
    }

    @Test func keepsTheSettingsOfItsGames() throws {
        let store = LibraryStore(url: paths.library)
        try store.save([steam])
        #expect(try store.load() == [steam])
    }
}

@Suite struct EndReasonTests {
    @Test func readsSteamsLogAboutAGame() {
        // From the real log of 2026-12-30, when macOS ended the game because of the microphone.
        let (ends, running, programs) = SteamGameEnd.read(#"""
            [2026-12-30 02:59:04] Client version: 1797911173
            [2026-12-30 03:00:10] AppID 548430 adding PID 1540 as a tracked process ""C:\common\Deep Rock Galactic\FSD.exe" -nohmd"
            [2026-12-30 03:00:11] AppID 548430 adding PID 1560 as a tracked process ""C:\Win64\FSD-Win64-Shipping.exe" FSD -nohmd"
            [2026-12-30 03:00:17] AppID 548430 adding PID 1908 as a tracked process "C:\Steam\steamerrorreporter64.exe -pid=1560"
            [2026-12-30 03:00:46] AppID 548430 no longer tracking PID 1908, exit code 3
            [2026-12-30 03:00:46] AppID 548430 no longer tracking PID 1560, exit code 1
            [2026-12-30 03:00:46] AppID 548430 no longer tracking PID 1540, exit code 1
            [2026-12-30 03:00:46] Remove 548430 from running list
            [2026-12-30 03:01:00] AppID 70 adding PID 5 as a tracked process "hl.exe"
            [2026-12-30 03:09:11] AppID 70 no longer tracking PID 5, exit code -1073741819
            [2026-12-30 03:09:11] Remove 70 from running list
            [2026-12-30 03:10:00] AppID 70 adding PID 6 as a tracked process "hl.exe"
            """#)
        #expect(ends.map(\.id) == ["548430", "70"] && ends.map(\.status) == [1, -1_073_741_819])
        #expect(running == ["70"] && programs == ["70": ["6"]])
        #expect(ends[0].ended.timeIntervalSince(ends[0].started) == 36)
    }

    /// Stop ends programs by their numbers, so a number of an earlier Steam must never count.
    @Test func knowsOnlyTheProgramsOfThisSteam() throws {
        let scratch = try Scratch(), place = "steam/logs/gameprocess_log.txt"
        let log = SteamLog(scratch.url.appending(path: "steam"), "gameprocess_log.txt")
        #expect(log.programs(of: "70").isEmpty)
        let crashed = """
            [2026-12-30 02:00:00] Client version: 1
            [2026-12-30 02:00:01] AppID 70 adding PID 1368 as a tracked process ""C:\\hl.exe" -steam"

            [2026-12-30 03:00:00] Client version: 1

            """
        try scratch.write(place, crashed)
        #expect(log.programs(of: "70").isEmpty)
        let started = crashed + """
            [2026-12-30 03:00:01] AppID 70 adding PID 1500 as a tracked process "launcher.exe"
            [2026-12-30 03:00:02] AppID 70 adding PID 1504 as a tracked process "hl.exe"
            [2026-12-30 03:00:02] AppID 9 adding PID 1600 as a tracked process "other.exe"
            [2026-12-30 03:00:03] AppID 70 no longer tracking PID 1500, exit code 0

            """
        try scratch.write(place, started)
        #expect(log.programs(of: "70") == ["1504"])
        try scratch.write(place, started + "[2026-12-30 03:00:09] Remove 70 from running list\n")
        #expect(log.programs(of: "70").isEmpty && log.programs(of: "9") == ["1600"])
    }

    @Test func findsTheReasonInTheLogOfMacOS() {
        func line(_ path: String, _ message: String) -> String { #"{"processImagePath":"\#(path)","eventMessage":"\#(message)"}"# + "\n" }
        let microphone = "This app has crashed because it attempted to access privacy-sensitive data without a usage description.  The app's Info.plist must contain an NSMicrophoneUsageDescription key with a string value"
        func reason(_ text: String) -> EndReason? { EndReason.reason(inLog: text + #"{"count":1,"finished":1}"#, names: ["Deep Rock Galactic"]) }
        #expect(reason("") == nil)
        #expect(reason(line("/a/Deep Rock Galactic.app/Contents/MacOS/wine", microphone)) == .privacy("Microphone"))
        #expect(reason(line("/Applications/Other.app/Contents/MacOS/Other", microphone)) == nil)
        #expect(reason(line("/kernel", "memorystatus: killing_specific_process pid 24 [Safari] (vm-pageshortage 0)")) == nil)
        for name in ["wine", "Deep Rock Galact"] {
            #expect(reason(line("/kernel", "memorystatus: killing_specific_process pid 24 [\(name)] (vm-pageshortage 0)")) == .memory)
        }
        #expect(EndReason.privacy("Microphone").message.contains("your microphone."))
        #expect(EndReason.crash(0xC000_0005).message.contains("C0000005") && EndReason.crash(0xC000_0005).mayBeWine)
    }
}
