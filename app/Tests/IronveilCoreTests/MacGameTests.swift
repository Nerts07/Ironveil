import Foundation
import Testing
@testable import IronveilCore

@Suite struct MacGameTests {
    @Test(arguments: [[FakeApp.arm64], [FakeApp.intel64], [FakeApp.intel64, FakeApp.arm64], [FakeApp.intel32, FakeApp.intel64]])
    func opensGamesForTodaysMacs(_ processors: [Int]) throws {
        let scratch = try Scratch(), program = processors.count == 1 ? FakeApp.program(processors[0]) : FakeApp.program(processors[0], processors[1])
        let game = try Game.open(FakeApp.make("New Game.app", program, in: scratch)).game
        #expect(game.kind == .mac && game.name == "New Game" && !game.kind.usesWine)
    }

    @Test func givesTheGameItsOptions() throws {
        let scratch = try Scratch(), paths = AppPaths(root: scratch.url.appending(path: "home"))
        var game = Game(kind: .mac, name: "A", executable: scratch.url.appending(path: "steamapps/common/A/A.app"))
        try scratch.write("steamapps/appmanifest_7.acf", "\"appid\" \"7\"\n\"name\" \"A\"\n\"installdir\" \"A\"\n")
        #expect(MacRunner.environment(for: game, in: paths) == ["SteamAppId": "7", "SteamGameId": "7"])
        game.settings.performance = true
        #expect(MacRunner.environment(for: game, in: paths)["MTL_HUD_ENABLED"] == "1")
        #expect(MacRunner.words(for: game, environment: [:]) == ["-a", game.executable.path])
        game.settings.arguments = ["-windowed", "two words"]
        #expect(MacRunner.words(for: game, environment: ["B": "2", "A": "1"])
            == ["-a", game.executable.path, "--env", "A=1", "--env", "B=2", "--args", "-windowed", "two words"])
    }

    @Test func findsInstalledGames() throws {
        let scratch = try Scratch(), new = FakeApp.program(FakeApp.arm64), games = "public.app-category.role-playing-games"
        func app(_ path: String, _ info: [String: Any]) throws { try FakeApp.make(path, new, in: scratch, info: info) }
        try app("Apps/Zelda-like.app", ["LSApplicationCategoryType": games])
        try app("Apps/Maker/Racer.app", ["LSSupportsGameMode": true])
        try app("Apps/Browser.app", ["LSApplicationCategoryType": "public.app-category.productivity"])
        try app("Apps/Steam.app", ["LSApplicationCategoryType": games, "CFBundleIdentifier": "com.valvesoftware.steam"])
        try app("Apps/Shortcut.app", ["LSApplicationCategoryType": games, "CFBundleIdentifier": "app.ironveil.game.1"])
        try app("Steam/steamapps/common/Quiet/Quiet.app", [:])
        let found = MacGames.find(steam: scratch.url.appending(path: "Steam"), applications: [scratch.url.appending(path: "Apps")])
        #expect(found.map(\.game.name) == ["Quiet", "Racer", "Zelda-like"] && found.map(\.place) == ["Steam", "Applications", "Applications"])
    }

    /// An older Ironveil does not know this kind of game, and must still be able to read the others.
    @Test func keepsThemInAFileOfTheirOwn() throws {
        let scratch = try Scratch(), file = scratch.url.appending(path: "library.json"), store = LibraryStore(url: file)
        let windows = Game(name: "W", executable: URL(filePath: "/g/w.exe")), mac = Game(kind: .mac, name: "M", executable: URL(filePath: "/g/M.app"))
        try store.save([mac, windows])
        #expect(try !String(contentsOf: file, encoding: .utf8).contains("M.app"))
        #expect(try store.load().map(\.id) == [windows.id, mac.id])
        try store.save([windows])
        #expect(try store.load().map(\.id) == [windows.id])
        let empty = try Scratch()
        try LibraryStore(url: empty.url.appending(path: "library.json")).save([windows])
        #expect(try FileManager.default.contentsOfDirectory(atPath: empty.url.path) == ["library.json"])  // no file for nothing
    }

    // MARK: Real programs, without a window

    /// Says what it got, starts another program when it shall be a launcher, and waits.
    private static let source = """
        #include <spawn.h>
        #include <stdio.h>
        #include <stdlib.h>
        #include <unistd.h>
        extern char** environ;
        int main(int count, char** words) {
            FILE* file = fopen(getenv("TEST_OUT"), "a");
            for (int i = 1; i < count; ++i) fprintf(file, "%s\\n", words[i]);
            fclose(file);
            const char* other = getenv("TEST_CHILD");
            if (other) { char* child[] = {(char*)other, "child", 0}; pid_t pid; unsetenv("TEST_CHILD"); posix_spawn(&pid, other, 0, 0, child, environ); usleep(700000); return 0; }
            usleep(2000000);
        }
        """

    private func makeApp(_ scratch: Scratch) async throws -> Game {
        let source = try scratch.write("main.c", Self.source), program = scratch.url.appending(path: "Test Game.app/Contents/MacOS/game")
        try FakeApp.make("Test Game.app", Data(), in: scratch, info: ["CFBundleIdentifier": "app.ironveil.test.\(UUID().uuidString)", "LSUIElement": true, "CFBundlePackageType": "APPL"])
        try FileManager.default.removeItem(at: program)
        try await Tool.check(URL(filePath: "/usr/bin/clang"), ["-O1", source.path, "-o", program.path])
        try await Tool.check(URL(filePath: "/usr/bin/codesign"), ["--force", "--sign", "-", scratch.url.appending(path: "Test Game.app").path])
        return Game(kind: .mac, name: "Test Game", executable: scratch.url.appending(path: "Test Game.app"), settings: GameSettings(arguments: ["-one", "two words"]))
    }

    private final class Heard: @unchecked Sendable {
        private let lock = NSLock()
        private var all: [Set<pid_t>] = []
        func add(_ pids: Set<pid_t>) { lock.withLock { all.append(pids) } }
        var most: Int { lock.withLock { all.map(\.count).max() ?? 0 } }
        var last: Set<pid_t>? { lock.withLock { all.last } }
    }

    @Test func playsUntilTheGameEnds() async throws {
        let scratch = try Scratch(), game = try await makeApp(scratch), out = scratch.url.appending(path: "out.txt"), heard = Heard()
        let runner = MacRunner(paths: AppPaths(root: scratch.url.appending(path: "home"))) { heard.add($0) }, start = Date.now
        try await Tool.check(URL(filePath: "/usr/bin/open"), MacRunner.words(for: game, environment: ["TEST_OUT": out.path]))
        await runner.wait(for: game, patience: 0.6, pause: 0.2)
        #expect(try String(contentsOf: out, encoding: .utf8) == "-one\ntwo words\n")
        #expect(heard.most == 1 && heard.last == [] && Date.now.timeIntervalSince(start) > 1.5)
    }

    /// The launcher ends first, and the game lies outside of its app.
    @Test func followsALauncher() async throws {
        let scratch = try Scratch(), game = try await makeApp(scratch), out = scratch.url.appending(path: "out.txt"), child = scratch.url.appending(path: "real game")
        try FileManager.default.copyItem(at: game.executable.appending(path: "Contents/MacOS/game"), to: child)
        let runner = MacRunner(paths: AppPaths(root: scratch.url.appending(path: "home"))), start = Date.now
        try await Tool.check(URL(filePath: "/usr/bin/open"), MacRunner.words(for: game, environment: ["TEST_OUT": out.path, "TEST_CHILD": child.path]))
        await runner.wait(for: game, patience: 0.6, pause: 0.2)
        #expect(try String(contentsOf: out, encoding: .utf8).hasSuffix("child\n"))
        #expect(Date.now.timeIntervalSince(start) > 2)  // the launcher alone would be gone after 0.7 seconds
    }

    @Test func stopEndsTheGameAndNothingElse() async throws {
        let scratch = try Scratch(), game = try await makeApp(scratch), out = scratch.url.appending(path: "out.txt")
        let other = Process()
        (other.executableURL, other.arguments) = (URL(filePath: "/bin/sleep"), ["20"])
        try other.run()
        defer { other.terminate() }
        let runner = MacRunner(paths: AppPaths(root: scratch.url.appending(path: "home")))
        try await Tool.check(URL(filePath: "/usr/bin/open"), MacRunner.words(for: game, environment: ["TEST_OUT": out.path]))
        let playing = Task { await runner.wait(for: game, patience: 5, pause: 0.1) }
        for _ in 0..<50 where GameProcesses.running(below: game.executable).isEmpty { try await Task.sleep(for: .milliseconds(50)) }
        playing.cancel()  // as the Stop button does
        await runner.stop(game, patience: 0.2)
        await playing.value
        #expect(GameProcesses.running(below: game.executable).isEmpty && other.isRunning)
    }

    @Test func saysWhenMacOSRefuses() async throws {
        let scratch = try Scratch(), runner = MacRunner(paths: AppPaths(root: scratch.url))
        let gone = Game(kind: .mac, name: "Gone", executable: scratch.url.appending(path: "Gone.app"))
        await #expect(throws: IronveilError.fileMissing(path: gone.executable.path)) { try await runner.run(gone) }
        try scratch.write("Broken.app/Contents/Info.plist", "nothing")
        let broken = Game(kind: .mac, name: "Broken", executable: scratch.url.appending(path: "Broken.app"))
        await #expect(throws: IronveilError.macAppRefused(name: "Broken")) { try await runner.run(broken) }
    }
}
