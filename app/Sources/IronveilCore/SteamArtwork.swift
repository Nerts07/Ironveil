import Foundation

/// The pictures that Steam has loaded for a game. Any of them can be missing.
public struct SteamArtwork: Equatable, Sendable {
    /// Upright, as on a box.
    public let cover: URL?
    /// Very wide, without text.
    public let hero: URL?
    /// The name of the game as its makers draw it, without a background.
    public let logo: URL?

    /// `cache` is the folder of one game. Steam puts pictures into it, or into folders of their own among them.
    init(in cache: URL) {
        let manager = FileManager.default
        let folders = [cache] + ((try? manager.contentsOfDirectory(at: cache, includingPropertiesForKeys: nil)) ?? [])
        func find(_ name: String) -> URL? {
            folders.map { $0.appending(path: name) }.first { manager.fileExists(atPath: $0.path) }
        }
        cover = find("library_600x900.jpg")
        hero = find("library_hero.jpg")
        logo = find("logo.png")
    }

    /// For an old Mac game that Steam for Mac has installed.
    public init?(for game: Game) {
        guard game.kind == .oldMac, let entry = SteamLibrary.entry(for: game.executable) else { return nil }
        self.init(in: SteamLibrary.standardRoot.appending(path: "appcache/librarycache/\(entry.id)", directoryHint: .isDirectory))
    }
}
