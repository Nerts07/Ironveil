import Foundation
import Testing
@testable import IronveilCore

@Suite struct DiskCleanupTests {
    private let scratch: Scratch, paths: AppPaths, pipelines: URL
    private var steam: Game, own: Game
    private static let megabyte = String(repeating: "x", count: 1_000_000)

    init() throws {
        scratch = try Scratch()
        paths = AppPaths(root: scratch.url.appending(path: "home"))
        pipelines = scratch.url.appending(path: "cache/mullion")
        steam = SteamRunner.game(in: paths)
        own = Game(name: "Own", executable: scratch.url.appending(path: "own/own.exe"))
        let drive = "home/games/\(steam.id.uuidString)/", apps = drive + "prefix/drive_c/Program Files (x86)/Steam/"
        for file in [
            "home/runtimes/new-arm64/wine/a", "home/runtimes/older/wine/a", "home/runtimes/mac-2/a", "home/runtimes/mac-1/a",
            "home/templates/older/a", "home/templates/ancient/a", "home/names/wine-0/a", "home/names/Steam/a", "home/downloads/half",
            drive + "wine-rosetta/user.reg", drive + "shader-cache/a", apps + "dumps/a.dmp", apps + "dumps/settings.cfg",
            apps + "steamapps/common/Half-Life/hl.exe", apps + "steamapps/common/Half-Life/valve/SAVE/a.sav",
            "home/games/\(own.id.uuidString)/prefix/drive_c/save", "home/games/\(own.id.uuidString)/shader-cache/a", "home/games/\(own.id.uuidString)/backups/a",
            "cache/mullion/own.exe/a", "cache/mullion/hl.exe/a", "cache/mullion/steam.exe/a", "cache/mullion/sample.exe/a", "cache/other/a", "own/own.exe",
        ] { try scratch.write(file, Self.megabyte) }
        try scratch.write(apps + "steamapps/appmanifest_70.acf", #""appid" "70" "name" "Half-Life" "StateFlags" "4" "installdir" "Half-Life""#)
        try scratch.write("home/library.json")
    }

    private func cleanup(_ games: [Game], runtimes: [Wine: String] = [.native: "new-arm64", .rosetta: "older"], oldMac: String? = "mac-2") -> DiskCleanup {
        DiskCleanup(paths: paths, games: games, runtimes: runtimes, oldMac: oldMac, usual: .native, pipelines: pipelines)
    }

    /// All files that are left, without the common beginning.
    private func left() -> Set<String> {
        let all = (try? FileManager.default.subpathsOfDirectory(atPath: scratch.url.path)) ?? []
        return Set(all.filter { !isFolder($0) })
    }

    private func isFolder(_ path: String) -> Bool {
        var folder: ObjCBool = false
        return FileManager.default.fileExists(atPath: scratch.url.appending(path: path).path, isDirectory: &folder) && folder.boolValue
    }

    @Test func removesOnlyWhatCanBeMadeAgain() throws {
        let cleanup = cleanup([steam, own]), before = left()
        let kinds = Set(cleanup.items().map(\.id))
        #expect(kinds == [.shaderCache(steam.id), .shaderCache(own.id), .otherCaches, .wine(.rosetta), .oldMac, .oldVersions, .downloads, .steamReports])
        #expect(left() == before)  // looking changes nothing

        try cleanup.remove([.otherCaches])
        #expect(before.subtracting(left()) == ["cache/mullion/sample.exe/a"])
        try cleanup.remove([.steamReports])
        #expect(!left().contains { $0.hasSuffix("a.dmp") } && left().contains { $0.hasSuffix("dumps/settings.cfg") })
        try cleanup.remove(kinds)
        let rest = left()
        for name in ["SAVE/a.sav", "Half-Life/hl.exe", "drive_c/save", "backups/a", "home/library.json", "runtimes/new-arm64/wine/a", "names/Steam/a", "cache/other/a", "own/own.exe"] {
            #expect(rest.contains { $0.hasSuffix(name) }, "\(name) is gone")
        }
        #expect(rest.count == 11)  // and Steam's note about the game, its settings and nothing else
        #expect(cleanup.items().isEmpty)
    }

    @Test func keepsWhatAGameNeeds() {
        guard Wine.native.usable == .native else { return }  // elsewhere, every game uses the older one
        func kinds(_ games: [Game]) -> Set<DiskCleanup.Item.Kind> { Set(cleanup(games).items().map(\.id)) }
        #expect(kinds([steam]).contains(.wine(.rosetta)))
        var older = own
        older.settings.wine = .rosetta
        #expect(!kinds([steam, older]).contains(.wine(.rosetta)))
        var inSteam = steam
        inSteam.steamGames["70"] = GameSettings(wine: .rosetta)  // only one game in Steam
        #expect(!kinds([inSteam]).contains(.wine(.rosetta)))
        #expect(!kinds([steam, Game(kind: .oldMac, name: "m", executable: scratch.url.appending(path: "m.app"))]).contains(.oldMac))
        // Nothing looks old when the present versions are not known.
        #expect(!cleanup([steam], oldMac: nil).items().contains { $0.id == .oldVersions })
    }

    @Test func neverFollowsALink() throws {
        let outside = try scratch.write("outside/important/a", "x"), manager = FileManager.default
        try manager.removeItem(at: paths.downloads)
        try manager.createSymbolicLink(at: paths.downloads, withDestinationURL: outside.deletingLastPathComponent())
        try cleanup([steam]).remove([.downloads])
        #expect(manager.fileExists(atPath: outside.path))
        try manager.createSymbolicLink(at: paths.runtimes.appending(path: "old"), withDestinationURL: outside.deletingLastPathComponent())
        try cleanup([steam]).remove([.oldVersions])
        #expect(manager.fileExists(atPath: outside.path) && !manager.fileExists(atPath: paths.runtimes.appending(path: "mac-1").path))
    }

    @Test func countsSharedDataOnlyWhenAllOfItGoes() throws {
        let one = try scratch.write("one/a", Self.megabyte), two = scratch.url.appending(path: "two"), manager = FileManager.default
        try manager.createDirectory(at: two, withIntermediateDirectories: true)
        try manager.copyItem(at: one, to: two.appending(path: "a"))  // a clone
        let first = DiskUsage.files(below: one.deletingLastPathComponent()), second = DiskUsage.files(below: two)
        #expect(first.full >= 1_000_000 && first.freed < 100_000 && second.freed < 100_000)
        #expect((first + second).freed >= 1_000_000 && (first + second).freed < 1_100_000)
        try manager.removeItem(at: two)
        #expect(DiskUsage.files(below: one.deletingLastPathComponent()).freed >= 1_000_000)
    }
}
