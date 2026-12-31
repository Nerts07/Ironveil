import Foundation
import Synchronization
import Testing
@testable import IronveilCore

/// Builds small Mac apps with only the beginning of a program, so the tests need no real old game.
private struct FakeApp {
    static let intel32 = 7, intel64 = 0x0100_0007, arm64 = 0x0100_000c, powerPC = 18

    static func program(_ processors: Int...) -> Data {
        func big(_ value: Int) -> Data { withUnsafeBytes(of: UInt32(value).bigEndian) { Data($0) } }
        func little(_ value: Int) -> Data { withUnsafeBytes(of: UInt32(value).littleEndian) { Data($0) } }
        if processors.count == 1 {
            let type = processors[0]
            if type == powerPC { return big(0xfeed_face) + big(type) + Data(count: 20) }
            return little(type > 0xffff ? 0xfeed_facf : 0xfeed_face) + little(type) + Data(count: 20)
        }
        return processors.reduce(big(0xcafe_babe) + big(processors.count)) { $0 + big($1) + Data(count: 16) }
    }

    @discardableResult
    static func make(_ path: String, _ program: Data, in scratch: Scratch, info: [String: Any] = [:]) throws -> URL {
        let app = scratch.url.appending(path: path)
        let values = ["CFBundleExecutable": "game"].merging(info) { _, new in new }
        try scratch.write(
            path + "/Contents/Info.plist", PropertyListSerialization.data(fromPropertyList: values, format: .xml, options: 0))
        try scratch.write(path + "/Contents/MacOS/game", program)
        return app
    }
}

@Suite struct MachOInspectorTests {
    @Test func opensAnOldMacGame() throws {
        let scratch = try Scratch()
        try scratch.write("Öld Game.app/Contents/Resources/art.icns", "icon")
        let app = try FakeApp.make(
            "Öld Game.app", FakeApp.program(FakeApp.powerPC, FakeApp.intel32), in: scratch, info: ["CFBundleIconFile": "art"])
        let (game, icon) = try Game.open(app)
        #expect(game.kind == .oldMac && game.name == "Öld Game")
        #expect(icon == Data("icon".utf8))
    }

    @Test(arguments: [
        ([FakeApp.intel64], IronveilError.modernMacApp(name: "a.app")),
        ([FakeApp.intel32, FakeApp.intel64], .modernMacApp(name: "a.app")),
        ([FakeApp.arm64], .modernMacApp(name: "a.app")),
        ([FakeApp.powerPC], .powerPCApp(name: "a.app")),
        ([99, 98], .notMacGame(name: "a.app")),
    ])
    func explainsWhatItCannotRun(_ processors: [Int], _ expected: IronveilError) throws {
        let scratch = try Scratch()
        let program = processors.count == 1
            ? FakeApp.program(processors[0]) : FakeApp.program(processors[0], processors[1])
        let app = try FakeApp.make("a.app", program, in: scratch)
        #expect(throws: expected) { try Game.open(app) }
    }

    @Test func refusesScriptsAndDamagedApps() throws {
        let scratch = try Scratch()
        let whole = FakeApp.program(FakeApp.powerPC, FakeApp.intel32)
        let cases: [(Data, IronveilError)] = [
            (Data("#!/bin/sh\n".utf8), .scriptApp(name: "a.app")),
            (Data(), .notMacGame(name: "a.app")),
            (Data("MZ, a Windows program".utf8), .notMacGame(name: "a.app")),
            (whole.prefix(20), .damagedProgram(name: "a.app")),
            (FakeApp.program(FakeApp.intel32).prefix(6), .damagedProgram(name: "a.app")),
            // A file of Java starts with the same four bytes.
            (Data([0xca, 0xfe, 0xba, 0xbe, 0, 0, 0, 0x34]) + Data(count: 900), .notMacGame(name: "a.app")),
        ]
        for (program, expected) in cases {
            let app = try FakeApp.make("a.app", program, in: scratch)
            #expect(throws: expected) { try Game.open(app) }
        }
        #expect(throws: IronveilError.self) { try Game.open(scratch.url.appending(path: "missing.app")) }
        let empty = try scratch.write("empty.app/file").deletingLastPathComponent()
        #expect(throws: IronveilError.notMacGame(name: "empty.app")) { try Game.open(empty) }
    }

    @Test func doesNotFollowAnAppOutOfItsFolder() throws {
        let scratch = try Scratch()
        try scratch.write("secret", FakeApp.program(FakeApp.intel32))
        let app = try FakeApp.make(
            "a.app", FakeApp.program(FakeApp.intel32), in: scratch, info: ["CFBundleExecutable": "../../../secret"])
        #expect(throws: IronveilError.notMacGame(name: "a.app")) { try Game.open(app) }
    }

    @Test func findsOldGamesInAllSteamFolders() throws {
        let scratch = try Scratch()
        let other = scratch.url.appending(path: "Other Disk").path
        try scratch.write(
            "Steam/steamapps/libraryfolders.vdf", "\"libraryfolders\"\n{\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\"\(other)\"\n\t}\n}\n")
        let old = FakeApp.program(FakeApp.intel32), new = FakeApp.program(FakeApp.intel32, FakeApp.intel64)
        try FakeApp.make("Steam/steamapps/common/First/First.app", old, in: scratch)
        try FakeApp.make("Steam/steamapps/common/New/New.app", new, in: scratch)
        try FakeApp.make("Other Disk/steamapps/common/Second/bin/Second.app", old, in: scratch)
        try FakeScript.make("Steam/steamapps/common/Third/hl.sh", in: scratch)
        try scratch.write("Steam/steamapps/common/Third/other.sh", "#!/bin/sh\nrm -rf everything\n")
        let found = SteamLibrary.oldMacGames(root: scratch.url.appending(path: "Steam"))
        #expect(found.map(\.executable.lastPathComponent).sorted() == ["First.app", "Second.app", "hl.sh"])
        #expect(found.map(\.name).sorted() == ["First", "Second", "Third"])
        #expect(found.allSatisfy { SteamLibrary.contains($0.executable) })
        #expect(SteamLibrary.oldMacGames(root: scratch.url.appending(path: "none")).isEmpty)
    }
}

/// A start script in the form that Valve's games have, beside a program. Only the parts that matter here.
private struct FakeScript {
    static let quoted = #"${DEBUGGER} "${GAMEROOT}"/${GAMEEXE} "$@""#
    static let unquoted = #"${DEBUGGER} "${GAMEROOT}"/${GAMEEXE} $@"#

    static func text(_ start: String = quoted) -> String {
        """
        #!/bin/bash
        GAMEROOT=$(cd "${0%/*}" && echo $PWD)
        UNAME=`uname`
        if [ "$UNAME" == "Darwin" ]; then
           export DYLD_LIBRARY_PATH="${GAMEROOT}":$DYLD_LIBRARY_PATH
        fi
        if [ -z $GAMEEXE ]; then
        \tif [ "$UNAME" == "Darwin" ]; then
        \t  GAMEEXE=hl_osx
        \telif [ "$UNAME" == "Linux" ]; then
        \t  GAMEEXE=hl_linux
        \tfi
        fi
        cd "$GAMEROOT"
        STATUS=42
        while [ $STATUS -eq 42 ]; do
        \tif [ "${DEBUGGER}" == "lldb" ]; then
        \t\t${DEBUGGER} -s "$ARGSFILE" -- "${GAMEROOT}"/${GAMEEXE} "$@"
        \telse
        \t\t\(start)
        \tfi
        \tSTATUS=$?
        done
        exit $STATUS
        """
    }

    @discardableResult
    static func make(_ path: String, _ text: String = text(), program: Data? = FakeApp.program(FakeApp.intel32), in scratch: Scratch) throws -> URL {
        let script = try scratch.write(path, text)
        if let program { try program.write(to: script.deletingLastPathComponent().appending(path: "hl_osx")) }
        return script
    }
}

@Suite struct StartScriptTests {
    @Test(arguments: [FakeScript.quoted, FakeScript.unquoted, FakeScript.quoted.replacing("{DEBUGGER", with: "{GAME_DEBUGGER")])
    func changesOnlyTheLineThatStartsTheGame(_ start: String) throws {
        let scratch = try Scratch()
        let text = FakeScript.text(start)
        let script = try StartScript(FakeScript.make("Game/hl.sh", text, in: scratch))
        let before = text.components(separatedBy: "\n"), after = script.text.components(separatedBy: "\n")
        let changed = before.indices.filter { before[$0] != after[$0] }
        #expect(before.count == after.count && changed.count == 1)
        #expect(after[changed[0]] == "\t\tDYLD_INSERT_LIBRARIES=\"$IRONVEIL_LIBRARIES\" \"$IRONVEIL_PLAYER\" " + start.split(separator: " ", maxSplits: 1)[1])
    }

    @Test func refusesEveryOtherScript() throws {
        let scratch = try Scratch()
        let good = FakeScript.text(), start = FakeScript.quoted
        let unknown = [
            "", "echo no first line", "#!/bin/sh\nrm -rf everything\n",
            good.replacing(start, with: "open " + start),  // it does more than start the game
            good.replacing(start, with: start + "; echo"),
            good.replacing(start, with: "# " + start),
            good.replacing(start, with: start + "\n" + start),
            good.replacing("GAMEEXE=hl", with: "GAMEEXE=../hl"),
            good + "\n" + String(repeating: "#", count: 70_000),
        ]
        for (index, text) in unknown.enumerated() {
            let script = try FakeScript.make("\(index)/hl.sh", text, in: scratch)
            #expect(throws: IronveilError.unknownScript(name: "hl.sh")) { try Game.open(script) }
        }
        #expect(throws: IronveilError.self) { try Game.open(scratch.url.appending(path: "missing.sh")) }
    }

    @Test func readsTheProgramThatTheScriptStarts() throws {
        let scratch = try Scratch()
        let cases: [(Data?, IronveilError)] = [
            (nil, .damagedProgram(name: "hl_osx")),
            (Data("\u{7f}ELF, a Linux program".utf8), .damagedProgram(name: "hl_osx")),
            (FakeApp.program(FakeApp.intel64), .modernMacApp(name: "hl.sh")),
            (FakeApp.program(FakeApp.powerPC), .powerPCApp(name: "hl.sh")),
        ]
        for (index, (program, expected)) in cases.enumerated() {
            let script = try FakeScript.make("\(index)/hl.sh", program: program, in: scratch)
            #expect(throws: expected) { try Game.open(script) }
        }
    }

    @Test func takesNameAndNumberFromSteam() throws {
        let scratch = try Scratch()
        func note(_ id: Int, _ name: String, _ folder: String) throws {
            try scratch.write("steamapps/appmanifest_\(id).acf", """
                "AppState"
                {
                \t"appid"\t\t"\(id)"
                \t"name"\t\t"\(name)"
                \t"installdir"\t\t"\(folder)"
                }
                """)
        }
        let shared = try FakeScript.make("steamapps/common/Half-Life/hl.sh", in: scratch)
        #expect(SteamLibrary.entry(for: shared) == nil)
        try note(130, "Half-Life: Blue Shift", "Half-Life")
        #expect(SteamLibrary.entry(for: shared)?.id == "130")  // the only one in this folder
        try note(10, "Counter-Strike", "Half-Life")
        #expect(SteamLibrary.entry(for: shared) == nil)  // no way to know, so it does not guess
        try note(70, "Half-Life", "Half-Life")
        #expect(SteamLibrary.entry(for: shared) == .init(id: "70", name: "Half-Life"))

        let other = try FakeScript.make("steamapps/common/Counter-Strike Source/hl2.sh", in: scratch)
        try note(240, "Counter-Strike: Source", "Counter-Strike Source")
        #expect(try Game.open(other).game.name == "Counter-Strike: Source")
        #expect(try Game.open(FakeScript.make("My Copy/hl.sh", in: scratch)).game.name == "My Copy")

        try scratch.write("appcache/librarycache/70/header.jpg", "large")
        try scratch.write("appcache/librarycache/70/95be6d131fc61f145797317ca437c9765f24b41c.jpg", "icon")
        #expect(SteamLibrary.icon(of: .init(id: "70", name: ""), root: scratch.url) == Data("icon".utf8))
        #expect(SteamLibrary.icon(of: .init(id: "71", name: ""), root: scratch.url) == nil)
    }
}

@Suite struct OldMacRunnerTests {
    /// An archive like the real one. Its "32silicon" is a script that shows how it was started.
    private func makeRuntime(
        _ scratch: Scratch, player: String = "echo \"$0|$HOME|$*\"\nexit 5", breakHash: Bool = false, counter: Counter = Counter()
    ) async throws -> OldMacRuntime {
        let folder = "src/32Silicon.app/Contents/Resources/Runtime"
        try scratch.write(folder + "/i386/libs32.dylib", "library")
        let program = try scratch.write(folder + "/32silicon", "#!/bin/sh\n\(player)\n")
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: program.path)
        let archive = scratch.url.appending(path: "server.zip")
        try await Tool.check(
            URL(filePath: "/usr/bin/ditto"), ["-c", "-k", scratch.url.path + "/src", archive.path])
        let hash = breakHash ? String(repeating: "0", count: 64) : try RuntimeManager.sha256(of: archive)
        let part = RuntimeManifest.Part(version: "9", file: "s.zip", url: archive, sha256: hash, license: "test")
        return OldMacRuntime(paths: AppPaths(root: scratch.url.appending(path: "home")), part: part) {
            await counter.add()
            try await Task.sleep(for: .milliseconds(50))
            try FileManager.default.copyItem(at: $0, to: $1)
            $2(1)
        }
    }

    private actor Counter {
        private(set) var value = 0
        func add() { value += 1 }
    }

    @Test func givesEveryGameItsOwnHomeAndProgram() async throws {
        let scratch = try Scratch()
        let runtime = try await makeRuntime(scratch)
        let app = try FakeApp.make("My Game.app", FakeApp.program(FakeApp.intel32), in: scratch)
        var game = try Game.open(app).game
        game.settings.arguments = ["-w", "a b"]
        let configured = Mutex<[String]>([])
        let runner = OldMacRunner(paths: runtime.paths, runtime: runtime, configure: { name in configured.withLock { $0.append(name) } })
        let outcome = try await runner.run(game)
        #expect(configured.withLock { $0 } == [OldMacRunner.playerName(for: game)])
        #expect(outcome.status == 5 && outcome.newPrograms.isEmpty)

        let folder = runtime.paths.folder(for: game.id)
        let words = try String(contentsOf: folder.macLog, encoding: .utf8).split(separator: "|")
        #expect(words[0].hasSuffix("/player/9/My Game (\(game.id.uuidString.prefix(8)))"))
        #expect(words[1] == folder.home.path)
        #expect(words[2] == "\(app.path) -w a b\n")
        #expect(FileManager.default.fileExists(atPath: folder.home.path + "/Library/Application Support"))
        #expect(!FileManager.default.fileExists(atPath: folder.home.path + "/Library/Application Support/Steam"))

        // Another name in Ironveil must not lose the settings that belong to the name of the program.
        let before = OldMacRunner.playerName(for: game)
        game.name = "Something else"
        #expect(OldMacRunner.playerName(for: game) == before)
    }

    @Test func startsAGameThroughItsScript() async throws {
        let scratch = try Scratch()
        // Like Valve's games, it ends with 42 when it wants to start again. macOS hides DYLD_LIBRARY_PATH from a script such
        // as this one, so scripts/test-oldmac.sh checks that variable with a real program.
        let player = """
            for word in "$0" "$HOME" "$PWD" "$SteamAppId $SteamGameId" "$@"; do printf '%s|' "$word"; done; echo
            [ -f "$HOME/again" ] && exit 7
            touch "$HOME/again"; exit 42
            """
        let runtime = try await makeRuntime(scratch, player: player)
        let script = try FakeScript.make("steamapps/common/My Game/hl.sh", in: scratch)
        try scratch.write("steamapps/appmanifest_70.acf", "\"appid\" \"70\"\n\"name\" \"Half-Life\"\n\"installdir\" \"My Game\"\n")
        let before = try Data(contentsOf: script)
        var game = try Game.open(script).game
        game.settings.arguments = ["-w", "a b"]
        let outcome = try await OldMacRunner(paths: runtime.paths, runtime: runtime, configure: { _ in }).run(game)
        #expect(outcome.status == 7)

        let folder = runtime.paths.folder(for: game.id), place = script.deletingLastPathComponent().path
        let lines = try String(contentsOf: folder.macLog, encoding: .utf8).split(separator: "\n")
        #expect(lines.count == 2 && lines[0] == lines[1])
        let words = lines[0].split(separator: "|", omittingEmptySubsequences: false).map(String.init)
        #expect(words[0].hasSuffix("/player/9/My Game (\(game.id.uuidString.prefix(8)))"))
        // The shell may name the folder by its real path, which has "/private" before it.
        #expect(words[1] == folder.home.path && words[2].hasSuffix(place))
        #expect(words[3] == "70 70")
        #expect(words[4].hasSuffix(place + "/hl_osx") && Array(words[5...]) == ["-w", "a b", ""])
        #expect(try Data(contentsOf: script) == before)
        #expect(try FileManager.default.contentsOfDirectory(atPath: place).sorted() == ["hl.sh", "hl_osx"])
    }

    @Test func downloadsOnceForTwoGames() async throws {
        let scratch = try Scratch()
        let counter = Counter()
        let runtime = try await makeRuntime(scratch, counter: counter)
        #expect(runtime.installed == nil)
        async let first = runtime.install()
        async let second = runtime.install()
        #expect(try await first == second)
        #expect(await counter.value == 1)
        #expect(try FileManager.default.contentsOfDirectory(atPath: runtime.paths.runtimes.path) == ["32silicon-9"])
        #expect(try FileManager.default.contentsOfDirectory(atPath: runtime.paths.downloads.path).isEmpty)
    }

    @Test func refusesTheWrongFile() async throws {
        let scratch = try Scratch()
        let runtime = try await makeRuntime(scratch, breakHash: true)
        await #expect(throws: IronveilError.hashMismatch(file: "s.zip")) { try await runtime.install() }
        #expect(runtime.installed == nil)
        #expect(try FileManager.default.contentsOfDirectory(atPath: runtime.paths.downloads.path).isEmpty)
    }

    @Test func linksASteamGameToSteam() async throws {
        let scratch = try Scratch()
        let runtime = try await makeRuntime(scratch)
        let app = try FakeApp.make("steamapps/common/G/G.app", FakeApp.program(FakeApp.intel32), in: scratch)
        let game = try Game.open(app).game
        _ = try await OldMacRunner(paths: runtime.paths, runtime: runtime, configure: { _ in }).run(game)
        let link = runtime.paths.folder(for: game.id).home.path + "/Library/Application Support/Steam"
        #expect(try FileManager.default.destinationOfSymbolicLink(atPath: link) == SteamLibrary.standardRoot.path)
    }

    /// macOS keeps these settings in a service that writes the file again when it is only deleted.
    @Test func removesTheSettingsThatMacOSKeeps() async throws {
        let scratch = try Scratch()
        let runtime = try await makeRuntime(scratch)
        let game = Game(kind: .oldMac, name: "Test", executable: scratch.url.appending(path: "Ironveil Test.app"))
        let name = OldMacRunner.playerName(for: game)
        let file = URL.libraryDirectory.appending(path: "Preferences/\(name).plist")
        defer { try? FileManager.default.removeItem(at: file) }
        OldMacRunner.turnOffAccentMenu(for: name)
        for _ in 0..<50 where !FileManager.default.fileExists(atPath: file.path) { try await Task.sleep(for: .milliseconds(100)) }
        let saved = try PropertyListSerialization.propertyList(from: Data(contentsOf: file), format: nil) as? [String: Bool]
        #expect(saved == ["ApplePressAndHoldEnabled": false])

        OldMacRunner(paths: runtime.paths, runtime: runtime).removeSettings(of: game)
        try await Task.sleep(for: .seconds(4))
        #expect(!FileManager.default.fileExists(atPath: file.path))
    }

    @Test func findsProcessesByTheirFolder() async throws {
        // This test program itself is a process whose place is known.
        let own = URL(filePath: CommandLine.arguments[0]).deletingLastPathComponent()
        var path = [CChar](repeating: 0, count: 4096)
        proc_pidpath(getpid(), &path, UInt32(path.count))
        let real = URL(filePath: path.withUnsafeBufferPointer { String(cString: $0.baseAddress!) }).deletingLastPathComponent()
        #expect(GameProcesses.running(below: real).contains(getpid()))
        let scratch = try Scratch()
        #expect(GameProcesses.running(below: scratch.url).isEmpty)
        #expect(GameProcesses.running(below: own.appending(path: "does not exist")).isEmpty)
        await GameProcesses.waitUntilGone(below: scratch.url)
        await GameProcesses.end(below: scratch.url)
    }

    @Test func knowsOldMacGamesFromTheirPlace() {
        let paths = AppPaths(root: URL(filePath: "/i/Ironveil")), game = Game(kind: .oldMac, name: "Mac", executable: URL(filePath: "/Games/M.app"))
        let folder = paths.folder(for: game.id)
        #expect(OldMacRunner.isGame(folder.player.appending(path: "0.2/\(OldMacRunner.playerName(for: game))"), in: paths))
        #expect(!OldMacRunner.isGame(folder.driveC.appending(path: "player/a.exe"), in: paths))
        #expect(!OldMacRunner.isGame(folder.url, in: paths))
        #expect(!OldMacRunner.isGame(URL(filePath: "/Applications/Safari.app/Contents/MacOS/Safari"), in: paths))
    }

    @Test func theRealPartIsValid() throws {
        let file = URL(filePath: #filePath).deletingLastPathComponent().appending(path: "../../../runtime/mac32.json")
        let part = try JSONDecoder().decode(RuntimeManifest.Part.self, from: Data(contentsOf: file.standardizedFileURL))
        #expect(part.sha256.count == 64 && part.url.scheme == "https" && part.file.contains(part.version))
    }
}

@Suite struct OldLibraryTests {
    @Test func loadsALibraryFromBeforeOldMacGames() throws {
        let scratch = try Scratch()
        let file = try scratch.write("library.json", """
            {"version": 1, "games": [{"added": 1000, "executable": "file:///Games/a.exe", "id": "C6A5ED79-2064-41CE-910A-8F160614DD21",
            "name": "Old", "settings": {"arguments": [], "frameCap": 60}, "sharedFolder": "file:///Games/"}]}
            """)
        let games = try LibraryStore(url: file).load()
        #expect(games.count == 1 && games[0].kind == .windows && games[0].name == "Old")
        try LibraryStore(url: file).save(games + [Game(kind: .oldMac, name: "Mac", executable: URL(filePath: "/Games/M.app"))])
        #expect(try LibraryStore(url: file).load().map(\.kind) == [.windows, .oldMac])
    }
}
