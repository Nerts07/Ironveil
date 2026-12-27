// A command-line front end to the same code the app uses, for tests and scripts.
import Foundation
import IronveilCore

let usage = """
usage: ironveil-cli install
       ironveil-cli storage
       ironveil-cli inspect <file.exe>
       ironveil-cli run [--fps <n|off>] [--env NAME=VALUE]... [--share <folder>] <file.exe> [arguments]
"""

func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data((message + "\n").utf8))
    exit(1)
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
    guard let runtime = RuntimeManager(paths: paths, manifest: try .bundled()).installed else {
        throw IronveilError.runtimeMissing
    }
    // The same .exe keeps the same prefix between runs, as it would in the app.
    let store = LibraryStore(url: paths.library)
    var games = try store.load()
    let executable = URL(filePath: path).standardizedFileURL
    var game = try games.first { $0.executable == executable } ?? Game.open(executable).game
    game.settings = settings
    if let share { game.sharedFolder = share }  // the program sees this folder as G:
    games.removeAll { $0.id == game.id }
    try store.save(games + [game])

    let outcome = try await GameRunner(paths: paths, runtime: runtime, prefixes: PrefixManager(paths: paths))
        .run(game, extraEnvironment: environment)
    let log = try Data(contentsOf: paths.folder(for: game.id).wineLog)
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
        let info = try ExeInspector.inspect(url)
        print("machine: \(info.machine)")
        print("name: \(info.productName ?? "-")")
        print("imports: \(info.imports.joined(separator: " "))")
        print("icon: \(info.icon.map { "\($0.count) bytes" } ?? "-")")
        try ExeInspector.checkSupported(info, name: url.lastPathComponent)
    case "run":
        try await run(Array(arguments.dropFirst()))
    default:
        fail(usage)
    }
} catch {
    fail(error.localizedDescription)
}
