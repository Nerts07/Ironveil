import Foundation
import ImageIO
import Testing
@testable import IronveilCore

@Suite struct ShortcutTests {
    private let icon = URL(filePath: #filePath).deletingLastPathComponent()
        .appending(path: "../../../tests/windows/test.ico").standardizedFileURL

    @Test func makesASignedAppWithTheGamesIcon() async throws {
        let scratch = try Scratch()
        let builder = ShortcutBuilder(folder: scratch.url)
        let game = Game(name: "Half/Life: \"2\" 冒険", executable: scratch.url.appending(path: "g.exe"))
        let app = try await builder.make(for: game, icon: Data(contentsOf: icon))
        #expect(app.lastPathComponent == "Half-Life- \"2\" 冒険.app")

        let info = try #require(NSDictionary(contentsOf: app.appending(path: "Contents/Info.plist")))
        #expect(info["CFBundleName"] as? String == game.name)
        let script = try String(contentsOf: app.appending(path: "Contents/MacOS/launch"), encoding: .utf8)
        #expect(script.contains("'ironveil://play/\(game.id.uuidString)'"))
        let image = try #require(CGImageSourceCreateWithURL(app.appending(path: "Contents/Resources/icon.icns") as CFURL, nil))
        #expect(CGImageSourceGetCount(image) == 5)
        try await Tool.check(URL(filePath: "/usr/bin/codesign"), ["--verify", "--strict", app.path])
    }

    @Test func replacesItsOwnAppAndNoOther() async throws {
        let scratch = try Scratch()
        let builder = ShortcutBuilder(folder: scratch.url)
        try scratch.write("Game.app/Contents/Info.plist", "someone else's")
        var game = Game(name: "Game", executable: scratch.url.appending(path: "g.exe"))
        #expect(try await builder.make(for: game, icon: nil).lastPathComponent == "Game 2.app")
        game.name = "Renamed"
        #expect(try await builder.make(for: game, icon: nil).lastPathComponent == "Renamed.app")
        let apps = try FileManager.default.contentsOfDirectory(atPath: scratch.url.path).sorted()
        #expect(apps == ["Game.app", "Renamed.app"])
        try builder.remove(for: game)
        #expect(try FileManager.default.contentsOfDirectory(atPath: scratch.url.path) == ["Game.app"])
    }

    @Test func survivesABrokenIcon() async throws {
        #expect(ShortcutBuilder.icns(from: Data("not an icon".utf8)) == nil)
        #expect(ShortcutBuilder.fileName(for: " .. ") == "Game")
    }
}

@Suite struct InstalledProgramTests {
    @Test func findsGamesAndSkipsHelpers() throws {
        let scratch = try Scratch()
        let folder = GameFolder(url: scratch.url)
        for path in [
            "GOG Games/Fun/Fun.exe", "GOG Games/Fun/unins000.exe", "GOG Games/Fun/UnityCrashHandler64.exe",
            "Program Files/Fun/redist/vc_redist.x64.exe", "windows/system32/notepad.exe", "GOG Games/Fun/data.dll",
        ] { try scratch.write("prefix/drive_c/" + path) }
        #expect(InstalledPrograms.find(in: folder).map(\.lastPathComponent) == ["Fun.exe"])
    }
}

@Suite struct DiskUsageTests {
    @Test func countsAClonedFileAsFree() throws {
        let scratch = try Scratch()
        let original = try scratch.write("a/data", Data((0..<1_000_000).map { UInt8(truncatingIfNeeded: $0) }))
        let folder = original.deletingLastPathComponent()
        #expect(DiskUsage.privateBytes(below: folder) >= 1_000_000)
        try FileManager.default.copyItem(at: folder, to: scratch.url.appending(path: "b"))
        #expect(DiskUsage.privateBytes(below: folder) == 0)
    }
}
