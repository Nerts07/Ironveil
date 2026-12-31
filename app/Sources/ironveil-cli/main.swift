// A command-line front end to the same code the app uses, for tests and scripts.
import Foundation
import IronveilCore

let usage = """
usage: ironveil-cli install
       ironveil-cli storage
       ironveil-cli inspect <file.exe>
       ironveil-cli run [--fps <n|off>] [--sharp <on|off>] [--less-lag <on|off>] [--performance <on|off>] [--env NAME=VALUE]... [--share <folder>] <file.exe, Mac app or start script> [arguments]
       ironveil-cli steam [--sharp <on|off>] [--env NAME=VALUE]... [options for Steam]
       ironveil-cli stop <file.exe, Mac app, start script or "steam">
"""

func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data((message + "\n").utf8))
    exit(1)
}

func runner(for game: Game, paths: AppPaths) throws -> any Runner {
    if game.kind == .mac { return MacRunner(paths: paths) }
    if game.kind == .oldMac {
        return OldMacRunner(paths: paths, runtime: OldMacRuntime(paths: paths, part: try OldMacRuntime.bundledPart()))
    }
    guard let runtime = RuntimeManager(paths: paths, manifest: try .bundled()).installed else {
        throw IronveilError.runtimeMissing
    }
    if game.kind == .steam {
        return SteamRunner(
            paths: paths, runtime: runtime, prefixes: PrefixManager(paths: paths), parts: try .bundled(),
            stage: { print("STAGE \($0)") })
    }
    if game.kind == .epic {
        return EpicRunner(paths: paths, runtime: runtime, prefixes: PrefixManager(paths: paths), installer: try EpicRunner.bundledInstaller())
    }
    return GameRunner(paths: paths, runtime: runtime, prefixes: PrefixManager(paths: paths))
}

/// Runs Steam for Windows, and installs it first when the library has none.
func steam(_ words: [String]) async throws {
    var words = words[...], environment: [String: String] = [:], sharp: Bool?
    while let word = words.first, word == "--env" || word == "--sharp" {
        words.removeFirst()
        if word == "--sharp" {
            sharp = words.popFirst() == "on"  // for this start only
            continue
        }
        guard let pair = words.popFirst()?.split(separator: "=", maxSplits: 1), pair.count == 2 else { fail(usage) }
        environment[String(pair[0])] = String(pair[1])
    }
    setvbuf(stdout, nil, _IOLBF, 0)
    let paths = AppPaths.standard(), store = LibraryStore(url: paths.library)
    var games = try store.load()
    var game = games.first { $0.kind == .steam } ?? SteamRunner.game(in: paths)
    if !games.contains(where: { $0.id == game.id }) {
        games.append(game)
        try store.save(games)
    }
    game.settings.arguments += words
    if let sharp { game.settings.sharpPicture = sharp }
    exit(try await runner(for: game, paths: paths).run(game, extraEnvironment: environment).status)
}

func stop(_ path: String) async throws {
    let paths = AppPaths.standard(), executable = URL(filePath: path).standardizedFileURL
    guard let game = try LibraryStore(url: paths.library).load()
        .first(where: { path == "steam" ? $0.kind == .steam : $0.executable.path == executable.path })
    else { fail("\(path) is not in the library") }
    try await runner(for: game, paths: paths).stop(game)
}

func run(_ words: [String]) async throws {
    var words = words[...]
    var settings = GameSettings()
    var environment: [String: String] = [:]
    var share: URL?
    while let word = words.first, word.hasPrefix("--") {
        words.removeFirst()
        guard let value = words.popFirst() else { fail(usage) }
        switch word {
        case "--fps": settings.frameCap = Int(value)
        case "--sharp": settings.sharpPicture = value == "on"
        case "--less-lag": settings.lessLag = value == "on"
        case "--performance": settings.performance = value == "on"
        case "--env":
            let pair = value.split(separator: "=", maxSplits: 1)
            guard pair.count == 2 else { fail(usage) }
            environment[String(pair[0])] = String(pair[1])
        case "--share": share = URL(filePath: value, directoryHint: .isDirectory).standardizedFileURL
        default: fail(usage)
        }
    }
    guard let path = words.popFirst() else { fail(usage) }
    settings.arguments = Array(words)

    let paths = AppPaths.standard()
    // The same .exe keeps the same prefix between runs, as it would in the app.
    let store = LibraryStore(url: paths.library)
    var games = try store.load()
    let executable = URL(filePath: path).standardizedFileURL
    var game = try games.first { $0.executable.path == executable.path } ?? Game.open(executable).game
    game.settings = settings
    if let share { game.sharedFolder = share }  // the program sees this folder as G:
    games.removeAll { $0.id == game.id }
    try store.save(games + [game])

    let outcome = try await runner(for: game, paths: paths).run(game, extraEnvironment: environment)
    let log = try Data(contentsOf: paths.folder(for: game.id).log(for: game.kind))
    FileHandle.standardOutput.write(log)
    for program in outcome.newPrograms { print("NEW PROGRAM \(program.path)") }
    exit(outcome.status)
}

do {
    let arguments = Array(CommandLine.arguments.dropFirst())
    switch arguments.first {
    case "install":
        let runtime = try await RuntimeManager(paths: .standard(), manifest: .bundled()).install()
        try await PrefixManager(paths: .standard()).prepareTemplate(for: runtime)
        print("installed \(runtime.url.path)")
    case "storage":
        // Space that deleting each folder would really give back.
        let paths = AppPaths.standard()
        for folder in [paths.runtimes, paths.templates, paths.games, paths.downloads] {
            let size = DiskUsage.privateBytes(below: folder).formatted(.byteCount(style: .file))
            print("\(folder.lastPathComponent): \(size)")
        }
    case "inspect" where arguments.count == 2:
        let url = URL(filePath: arguments[1])
        if url.pathExtension == "app" {
            let info = try MachOInspector.inspect(url)
            print("processors: \(info.processors)")
            print("icon: \(info.icon.map { "\($0.count) bytes" } ?? "-")")
            print("kind:", try MachOInspector.kind(of: info, name: url.lastPathComponent).rawValue)
            break
        }
        if url.pathExtension == "sh" {
            print("name: \(try Game.open(url).game.name)")
            break
        }
        let info = try ExeInspector.inspect(url)
        print("machine: \(info.machine)")
        print("name: \(info.productName ?? "-")")
        print("imports: \(info.imports.joined(separator: " "))")
        print("icon: \(info.icon.map { "\($0.count) bytes" } ?? "-")")
        try ExeInspector.checkSupported(info, name: url.lastPathComponent)
    case "steam":
        try await steam(Array(arguments.dropFirst()))
    case "stop" where arguments.count == 2:
        try await stop(arguments[1])
    case "run":
        try await run(Array(arguments.dropFirst()))
    default:
        fail(usage)
    }
} catch {
    fail(error.localizedDescription)
}
