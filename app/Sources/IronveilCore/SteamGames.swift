import CoreGraphics
import Foundation
import ImageIO

/// A game that Steam for Windows has installed.
public struct SteamGame: Identifiable, Equatable, Sendable {
    /// Steam's number for it.
    public let id: String
    public let name: String
    public let folder: URL
    public let artwork: SteamArtwork
    public let lastPlayed: Date?
    /// When Steam made its folder.
    public let added: Date?

    public var usesUnrealEngine: Bool { Game.holdsUnrealEngine(folder) }

    /// The names of its programs.
    var programs: Set<String> { Set(programFiles.map(\.lastPathComponent)) }

    /// Its programs, those nearest to the top first. Setup programs for parts of Windows are not the game.
    private var programFiles: [URL] {
        var found: [(depth: Int, file: URL)] = []
        func look(in folder: URL, deeper: Int) {
            for item in (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: [.isDirectoryKey])) ?? [] {
                let name = item.lastPathComponent, small = name.lowercased()
                if small.contains("redist") || small.contains("setup") || small.hasPrefix("unins") { continue }
                if item.pathExtension.lowercased() == "exe" {
                    found.append((-deeper, item))
                } else if deeper > 0, small != "engine", (try? item.resourceValues(forKeys: [.isDirectoryKey]))?.isDirectory == true {
                    look(in: item, deeper: deeper - 1)
                }
            }
        }
        look(in: folder, deeper: 3)  // Unreal Engine's lie three folders deep
        return found.sorted { ($0.depth, $0.file.lastPathComponent) < ($1.depth, $1.file.lastPathComponent) }.map(\.file)
    }

    /// The icon of its program. Old games only have tiny ones, so those get the top of Steam's picture of the game, which has
    /// its name or sign. Reads some large files, so not for the main thread.
    public func icon() -> Data? {
        var small: Data?
        for file in programFiles.prefix(8) {
            guard let icon = try? ExeInspector.inspect(file).icon, let source = CGImageSourceCreateWithData(icon as CFData, nil) else { continue }
            let widths = (0..<CGImageSourceGetCount(source)).compactMap { index in
                (CGImageSourceCopyPropertiesAtIndex(source, index, nil) as? [CFString: Any])?[kCGImagePropertyPixelWidth] as? Int
            }
            if widths.max() ?? 0 >= 128 { return icon }
            small = small ?? icon
        }
        return artwork.cover.flatMap(Self.square) ?? small
    }

    /// The upper square of a picture, with round corners as Mac icons have them.
    private static func square(of file: URL) -> Data? {
        guard let source = CGImageSourceCreateWithURL(file as CFURL, nil), let picture = CGImageSourceCreateImageAtIndex(source, 0, nil)
        else { return nil }
        let side = min(picture.width, picture.height), frame = CGRect(x: 0, y: 0, width: side, height: side)
        let output = NSMutableData()
        guard let part = picture.cropping(to: CGRect(x: (picture.width - side) / 2, y: 0, width: side, height: side)),
              let context = CGContext(
                data: nil, width: side, height: side, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else { return nil }
        let corner = CGFloat(side) * 0.22
        context.addPath(CGPath(roundedRect: frame, cornerWidth: corner, cornerHeight: corner, transform: nil))
        context.clip()
        context.draw(part, in: frame)
        guard let image = context.makeImage(), let file = CGImageDestinationCreateWithData(output, "public.png" as CFString, 1, nil) else { return nil }
        CGImageDestinationAddImage(file, image, nil)
        return CGImageDestinationFinalize(file) ? output as Data : nil
    }
}

extension Game {
    /// What a game in Steam starts with: its own settings, or those of Steam. Steam's start options are only for Steam.
    public func settings(for game: SteamGame) -> GameSettings {
        if let own = steamGames[game.id] { return own }
        var shared = settings
        shared.arguments = []
        return shared
    }

    /// Steam as it has to start for this game. Wine reads both only once for all of Steam, so this is for one start.
    public func ready(for game: SteamGame) -> Game {
        var steam = self
        let wanted = settings(for: game)
        steam.settings.wine = wanted.wine
        steam.settings.picture = wanted.picture
        return steam
    }

    /// The player chose how to play a game in Steam. Only a change gives it settings of its own.
    public mutating func set(_ picture: PictureSize, for game: SteamGame) {
        var own = settings(for: game)
        guard own.picture != picture else { return }
        own.picture = picture
        steamGames[game.id] = own
    }
}

/// Gives each game in Steam its own settings, although all of them run on Steam's Windows drive. See docs/DECISIONS.md, 68.
public enum SteamGames {
    /// Steam's folder for parts of Windows that games share.
    private static let sharedParts = "228980"

    public static func installed(in folder: GameFolder) -> [SteamGame] {
        let steam = folder.driveC.appending(path: "Program Files (x86)/Steam", directoryHint: .isDirectory)
        let apps = steam.appending(path: "steamapps", directoryHint: .isDirectory)
        let notes = (try? FileManager.default.contentsOfDirectory(at: apps, includingPropertiesForKeys: nil)) ?? []
        return notes.compactMap { note -> SteamGame? in
            guard note.pathExtension == "acf", let text = try? String(contentsOf: note, encoding: .utf8),
                  let id = text.firstMatch(of: /"appid"\s+"(\d+)"/), id.1 != sharedParts,
                  // Steam also has a note for a game that it still downloads. The bit 4 means that it is complete.
                  let state = text.firstMatch(of: /"StateFlags"\s+"(\d+)"/).flatMap({ Int($0.1) }), state & 4 != 0,
                  let name = text.firstMatch(of: /"name"\s+"([^"]+)"/),
                  let place = text.firstMatch(of: /"installdir"\s+"([^"\/\\]+)"/), !place.1.hasPrefix(".")
            else { return nil }
            let folder = apps.appending(path: "common/\(place.1)", directoryHint: .isDirectory)
            guard FileManager.default.fileExists(atPath: folder.path) else { return nil }
            return SteamGame(
                id: String(id.1), name: String(name.1), folder: folder,
                artwork: SteamArtwork(in: steam.appending(path: "appcache/librarycache/\(id.1)", directoryHint: .isDirectory)),
                lastPlayed: text.firstMatch(of: /"LastPlayed"\s+"(\d{9,})"/).flatMap { Double($0.1) }.map(Date.init(timeIntervalSince1970:)),
                added: try? folder.resourceValues(forKeys: [.creationDateKey]).creationDate)
        }
        .sorted { $0.name.localizedStandardCompare($1.name) == .orderedAscending }
    }

    /// Writes the settings of all games to where Wine and the graphics layers read them. Each game reads them when it starts,
    /// so this also works while Steam runs.
    public static func write(for steam: Game, in paths: AppPaths) throws {
        let folder = paths.folder(for: steam.id), games = installed(in: folder)
        try FileManager.default.createDirectory(at: folder.driveC.appending(path: "ironveil"), withIntermediateDirectories: true)
        for game in games {
            try GraphicsConfig(settings: steam.settings(for: game)).text
                .write(to: folder.driveC.appending(path: "ironveil/\(config(of: game))"), atomically: true, encoding: .utf8)
        }
        try rules(for: games, of: steam).write(to: rulesFile(in: folder), atomically: true, encoding: .utf8)
        try sections(for: games, of: steam).write(to: folder.driveC.appending(path: "ironveil/mullion.conf"), atomically: true, encoding: .utf8)
    }

    static func environment(for steam: Game, in paths: AppPaths, isARM: Bool) -> [String: String] {
        let folder = paths.folder(for: steam.id)
        return isARM ? ["WINE_COMPATDB_FILE": rulesFile(in: folder).path] : ["IRONVEIL_GAMES": variables(for: installed(in: folder), of: steam)]
    }

    static func arguments(for game: SteamGame, of steam: Game) -> [String] {
        Game.startArguments(steam.settings(for: game).arguments, unreal: game.usesUnrealEngine)
    }

    /// Outside of the Windows drive, so that no game can change it.
    private static func rulesFile(in folder: GameFolder) -> URL { folder.url.appending(path: "steam-games.rules") }

    private static func config(of game: SteamGame) -> String { "steam-\(game.id).conf" }

    // MARK: Wine for ARM64

    /// The rules file of Mach9's Wine, whose format is at mach9.app/compatdb_core. A rule can be for a game's number in Steam,
    /// which also holds for the programs that the game starts. Start options would then reach Steam's helpers, too, so those
    /// rules are for the names of the game's programs.
    static func rules(for games: [SteamGame], of steam: Game) -> String {
        let unique = uniquePrograms(of: games)
        var lines: [String] = []
        for game in games {
            let config = #"C:\ironveil\"# + config(of: game)
            var variables = variables(of: steam.settings(for: game))
            variables += [("DXMT_CONFIG_FILE", config), ("MULLION_CONFIG_FILE", config)]
            lines.append((["exe=steam:\(game.id)"] + variables.map { "env=\($0)=\(escape($1))" }).joined(separator: ";"))
            let arguments = arguments(for: game, of: steam)
            guard !arguments.isEmpty else { continue }
            let text = arguments.map { $0.contains(" ") ? "\"\($0)\"" : $0 }.joined(separator: " ")
            for program in unique[game.id] ?? [] { lines.append("exe=\(escape(program));arguments=\(escape(text))") }
        }
        return lines.joined(separator: "\n") + "\n"
    }

    /// An empty value removes a variable that the game would get from Steam.
    private static func variables(of settings: GameSettings) -> [(name: String, value: String)] {
        [
            ("IRONVEIL_LESS_LAG", settings.lessLag ? "" : "off"), ("MTL_HUD_ENABLED", settings.performance ? "1" : ""),
            ("MTL_HUD_ELEMENTS", PerformanceDisplay.elements), ("IRONVEIL_FRAME_RATE", settings.frameCap.map(String.init) ?? ""),
        ]
    }

    private static func escape(_ text: String) -> String {
        text.unicodeScalars.map { scalar in
            scalar == "%" || scalar == ";" || scalar.value < 0x20 || scalar.value == 0x7f
                ? "%" + String(format: "%02X", scalar.value) : String(scalar)
        }.joined()
    }

    // MARK: Wine with Rosetta

    /// This Wine has no such rules, but its graphics layer knows sections for programs.
    static func sections(for games: [SteamGame], of steam: Game) -> String {
        let unique = uniquePrograms(of: games)
        return games.filter { steam.steamGames[$0.id] != nil }.reduce(GraphicsConfig(settings: steam.settings).text) { text, game in
            let lines = GraphicsConfig(settings: steam.settings(for: game)).allLines.joined(separator: "\n")
            return text + (unique[game.id] ?? []).map { "[\($0)]\n\(lines)\n" }.joined()
        }
    }

    /// For tools/app_name.c: one line for each game, with its folder and then its variables.
    static func variables(for games: [SteamGame], of steam: Game) -> String {
        games.map { game in
            ([game.folder.lastPathComponent] + variables(of: steam.settings(for: game)).map { "\($0)=\($1)" }).joined(separator: "\t")
        }.joined(separator: "\n")
    }

    /// A program with the same name in two games could be either, so neither gets it.
    private static func uniquePrograms(of games: [SteamGame]) -> [String: [String]] {
        let programs = games.map { ($0.id, $0.programs) }
        let counts = Dictionary(programs.flatMap { $0.1.map { ($0.lowercased(), 1) } }, uniquingKeysWith: +)
        return Dictionary(uniqueKeysWithValues: programs.map { id, names in (id, names.filter { counts[$0.lowercased()] == 1 }.sorted()) })
    }
}
