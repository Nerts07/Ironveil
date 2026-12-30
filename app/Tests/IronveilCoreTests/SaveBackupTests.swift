import Foundation
import Testing
@testable import IronveilCore

struct SaveBackupTests {
    let scratch: Scratch
    let paths: AppPaths
    init() throws {
        scratch = try Scratch()
        paths = AppPaths(root: scratch.url.appending(path: "home"))
    }

    private func windowsGame() throws -> Game {
        Game(name: "Game", executable: try scratch.write("Game/game.exe"))
    }

    private func drive(_ game: Game, _ path: String) -> String { "home/games/\(game.id.uuidString)/prefix/drive_c/\(path)" }
    private func read(_ path: String) -> String? { try? String(contentsOf: scratch.url.appending(path: path), encoding: .utf8) }

    @Test func restoresOlderSavesAndCanGoBack() throws {
        let game = try windowsGame(), backups = SaveBackups(paths: paths, game: game)
        let profile = drive(game, "users/isa/AppData/LocalLow/Studio/Game/slot.dat")
        try scratch.write(profile, "level 1")
        try scratch.write("Game/data/SAVE/quick.sav", "one")
        try scratch.write("Game/data/level.pak", "game file")
        #expect(try backups.backUp() == ["Saves"])
        #expect(try backups.backUp() == [])  // nothing has changed

        try scratch.write(profile, "level 22")
        try scratch.write("Game/data/SAVE/quick.sav", "two two")
        try scratch.write("Game/data/SAVE/later.sav", "later")
        try scratch.write("Game/data/level.pak", "updated game file")
        let old = try #require(backups.groups().first?.backups.first)
        try backups.restore(old)
        #expect(read(profile) == "level 1")
        #expect(read("Game/data/SAVE/quick.sav") == "one")
        #expect(read("Game/data/SAVE/later.sav") == nil)
        #expect(read("Game/data/level.pak") == "updated game file")

        let all = try #require(backups.groups().first?.backups)
        #expect(all.map(\.beforeRestore) == [true, false])
        try backups.restore(all[0])
        #expect(read(profile) == "level 22")
        #expect(read("Game/data/SAVE/quick.sav") == "two two")
        #expect(read("Game/data/SAVE/later.sav") == "later")
    }

    @Test func restoresWhenEverythingIsGone() throws {
        let game = try windowsGame(), backups = SaveBackups(paths: paths, game: game)
        let save = drive(game, "users/isa/Documents/My Games/Game/a.sav")
        try scratch.write(save, "kept")
        try backups.backUp()
        try FileManager.default.removeItem(at: scratch.url.appending(path: drive(game, "users")))
        #expect(try backups.backUp() == [])  // an empty folder pushes no backup out
        try backups.restore(try #require(backups.groups().first?.backups.first))
        #expect(read(save) == "kept")
    }

    @Test func leavesOutWhatIsNoSave() throws {
        let game = try windowsGame()
        for path in ["AppData/Local/Temp/a", "AppData/Local/Microsoft/b", "Desktop/c.lnk", "AppData/Local/Mine/d"] {
            try scratch.write(drive(game, "users/isa/" + path))
        }
        try scratch.write(drive(game, "users/Default/AppData/Local/e"))
        try scratch.write("Game/saves/steam_autocloud.vdf")
        try scratch.write("Game/1/2/3/4/5/6/saves/deep.sav")
        try FileManager.default.createSymbolicLink(
            at: scratch.url.appending(path: "Game/saves/link"), withDestinationURL: scratch.url)
        let files = SaveBackups(paths: paths, game: game).currentSaves().values.joined()
        #expect(files.map(\.path) == ["users/isa/AppData/Local/Mine/d"])
    }

    @Test func gamesInSteamAreRestoredAlone() throws {
        let game = SteamRunner.game(in: paths), backups = SaveBackups(paths: paths, game: game)
        let common = "Program Files (x86)/Steam/steamapps/common/"
        let first = drive(game, common + "Half-Life/valve/SAVE/quick.sav")
        let second = drive(game, common + "Deep Rock Galactic/FSD/Saved/SaveGames/Player.sav")
        try scratch.write(first, "a")
        try scratch.write(second, "b")
        try scratch.write(drive(game, "users/isa/AppData/Local/half-life/more.cfg"), "c")
        // Both places of Half-Life belong together, although one is written in small letters.
        #expect(try backups.backUp().map { $0.lowercased() } == ["deep rock galactic", "half-life"])
        try scratch.write(first, "newer")
        try scratch.write(second, "newer")
        #expect(try backups.backUp().count == 2)
        let group = try #require(backups.groups().first { $0.name.lowercased() == "half-life" })
        #expect(group.backups.count == 2)
        try backups.restore(group.backups[1])
        #expect(read(first) == "a")
        #expect(read(second) == "newer")
    }

    @Test(arguments: [
        ("users/isa/Documents/My Games/Skyrim/Saves/1.ess", "Skyrim"), ("users/isa/Documents/Other/1", "Other"),
        ("users/isa/AppData/Roaming/Studio/a/b", "Studio"), ("users/isa/Saved Games/Doom/x", "Doom"),
        ("users/isa/AppData/Local/loose.ini", "Other saves"), ("users/isa/.engine/x", ".engine"),
    ])
    func namesGamesInSteam(path: String, name: String) {
        #expect(SaveBackups.nameInSteam(of: SaveFile(root: .drive, path: path, size: 0, modified: 0)) == name)
    }

    @Test func oldMacGames() throws {
        let game = Game(kind: .oldMac, name: "Old", executable: scratch.url.appending(path: "Apps/Old.app"))
        let home = "home/games/\(game.id.uuidString)/home/"
        try scratch.write(home + "Library/Application Support/Old/a.sav")
        try scratch.write(home + "Library/Caches/shader")
        try scratch.write("Apps/Neighbour/saves/other.sav")
        // The player's own Steam, as `OldMacRunner` links it.
        try scratch.write("steam/secret")
        try FileManager.default.createSymbolicLink(
            at: scratch.url.appending(path: home + "Library/Application Support/Steam"),
            withDestinationURL: scratch.url.appending(path: "steam"))
        let files = SaveBackups(paths: paths, game: game).currentSaves().values.joined()
        #expect(files.map(\.path) == ["Library/Application Support/Old/a.sav"])
    }

    @Test func keepsOnlyTheNewest() throws {
        let game = try windowsGame(), backups = SaveBackups(paths: paths, game: game)
        for count in 1...(SaveBackups.limit + 3) {
            try scratch.write("Game/save/a", String(repeating: "x", count: count))
            try backups.backUp()
        }
        let kept = try #require(backups.groups().first?.backups)
        #expect(kept.count == SaveBackups.limit)
        #expect(kept.last?.files.first?.size == 4)
        // The oldest is what a restore would push out. It must be read before that.
        try scratch.write("Game/save/a", "present state, not yet saved")
        try backups.restore(try #require(kept.last))
        #expect(read("Game/save/a") == "xxxx")
        #expect(backups.groups().first?.backups.count == SaveBackups.limit)
    }

    @Test func damagedBackupChangesNothing() throws {
        let game = try windowsGame(), backups = SaveBackups(paths: paths, game: game)
        try scratch.write("Game/save/a", "1")
        try scratch.write("Game/save/b", "1")
        try backups.backUp()
        let backup = try #require(backups.groups().first?.backups.first)
        try FileManager.default.removeItem(
            at: paths.folder(for: game.id).backups.appending(path: "Saves/\(backup.id)/game/save/b"))
        try scratch.write("Game/save/a", "present")
        #expect(throws: IronveilError.backupIncomplete) { try backups.restore(backup) }
        #expect(read("Game/save/a") == "present")
    }

    @Test func neverWritesThroughALink() throws {
        let game = try windowsGame(), backups = SaveBackups(paths: paths, game: game)
        try scratch.write("Game/save/a", "1")
        try backups.backUp()
        try scratch.write("private/note", "mine")
        try FileManager.default.removeItem(at: scratch.url.appending(path: "Game/save"))
        try FileManager.default.createSymbolicLink(
            at: scratch.url.appending(path: "Game/save"), withDestinationURL: scratch.url.appending(path: "private"))
        #expect(throws: IronveilError.self) { try backups.restore(try #require(backups.groups().first?.backups.first)) }
        #expect(read("private/a") == nil)
        #expect(read("private/note") == "mine")
    }
}
