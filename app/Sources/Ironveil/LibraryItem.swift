import AppKit
import ImageIO
import IronveilCore

/// Something in the library that can be played: a game of its own, a game in Steam, or Steam itself.
enum LibraryItem: Identifiable, Equatable {
    case game(Game)
    case steam(SteamGame)

    var id: String {
        switch self {
        case .game(let game): game.id.uuidString
        case .steam(let game): "steam-" + game.id
        }
    }

    var name: String {
        switch self {
        case .game(let game): game.name
        case .steam(let game): game.name
        }
    }

    var lastPlayed: Date? {
        switch self {
        case .game(let game): game.lastPlayed
        case .steam(let game): game.lastPlayed
        }
    }

    var added: Date? {
        switch self {
        case .game(let game): game.added
        case .steam(let game): game.added
        }
    }

    var isSteamItself: Bool { store == "Steam" }

    /// The short name of a store that is an entry of its own, Steam or Epic Games. Nil for a game.
    var store: String? {
        guard case .game(let game) = self else { return nil }
        return switch game.kind {
        case .steam: "Steam"
        case .epic: "Epic Games"
        case .windows, .oldMac, .mac: nil
        }
    }

    /// Where it comes from, in a word or two.
    var origin: String {
        switch self {
        case .steam: "Steam"
        case .game(let game):
            switch game.kind {
            case .windows: "Windows game"
            case .oldMac: "32-bit Mac game"
            case .mac: "Mac game"
            case .steam, .epic: "Buy, install and play Windows games"
            }
        }
    }
}

/// Where the pictures of an item are.
struct ArtSource: Sendable {
    let steam: SteamArtwork?
    let game: SteamGame?
    let icon: URL?
    /// Changes when a picture comes or goes.
    let mark: String

    init(_ item: LibraryItem, paths: AppPaths) {
        switch item {
        case .steam(let game):
            (steam, self.game, icon) = (game.artwork, game, nil)
        case .game(let game):
            let icon = paths.folder(for: game.id).icon
            (steam, self.game, self.icon) = (SteamArtwork(for: game), nil, FileManager.default.fileExists(atPath: icon.path) ? icon : nil)
        }
        let files = [steam?.cover, steam?.hero, steam?.logo, icon].map { $0?.path ?? "-" }
        mark = files.joined(separator: "|") + (item.store == nil ? item.name : "")
    }
}

/// The pictures of an item, ready to be drawn. Reads files, so not for the main thread.
struct Art: @unchecked Sendable {  // CGImage never changes
    let cover: CGImage?
    let hero: CGImage?
    let logo: CGImage?
    let icon: CGImage?
    /// The colour that its icon mostly has, from 0 to 1. Nil for a grey one.
    let hue: Double?

    init(_ source: ArtSource) {
        cover = source.steam?.cover.flatMap { Self.load($0, size: 600) }
        hero = source.steam?.hero.flatMap { Self.load($0, size: 1920) }
        logo = source.steam?.logo.flatMap { Self.load($0, size: 900) }.map(Self.trimmed)
        let data = cover == nil ? source.icon.flatMap { try? Data(contentsOf: $0) } ?? source.game?.icon() : nil
        let images = data.flatMap { CGImageSourceCreateWithData($0 as CFData, nil) }.map { file in
            (0..<CGImageSourceGetCount(file)).compactMap { CGImageSourceCreateImageAtIndex(file, $0, nil) }
        }
        icon = images?.max { $0.width < $1.width }
        hue = icon.flatMap(Self.hue)
    }

    private static func load(_ url: URL, size: Int) -> CGImage? {
        guard let file = CGImageSourceCreateWithURL(url as CFURL, nil) else { return nil }
        // Decoded here and not while the window draws.
        let options: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true, kCGImageSourceShouldCacheImmediately: true, kCGImageSourceThumbnailMaxPixelSize: size,
        ]
        return CGImageSourceCreateThumbnailAtIndex(file, 0, options as CFDictionary)
    }

    /// Without the empty edges, so that it lines up with the text below.
    private static func trimmed(_ image: CGImage) -> CGImage {
        let width = image.width, height = image.height
        var alpha = [UInt8](repeating: 0, count: width * height)
        guard let context = CGContext(
            data: &alpha, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width, space: CGColorSpaceCreateDeviceGray(),
            bitmapInfo: CGImageAlphaInfo.alphaOnly.rawValue)
        else { return image }
        context.draw(image, in: CGRect(x: 0, y: 0, width: width, height: height))
        // Soft shadows around the letters do not count.
        let rows = (0..<height).filter { y in alpha[(y * width)..<((y + 1) * width)].contains { $0 > 90 } }
        let columns = (0..<width).filter { x in rows.contains { alpha[$0 * width + x] > 90 } }
        guard let left = columns.first, let right = columns.last, let top = rows.first, let bottom = rows.last else { return image }
        return image.cropping(to: CGRect(x: left, y: top, width: right - left + 1, height: bottom - top + 1)) ?? image
    }

    private static func hue(of image: CGImage) -> Double? {
        var pixel = [UInt8](repeating: 0, count: 4)
        guard let context = CGContext(
            data: &pixel, width: 1, height: 1, bitsPerComponent: 8, bytesPerRow: 4, space: CGColorSpaceCreateDeviceRGB(),
            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else { return nil }
        context.interpolationQuality = .medium
        context.draw(image, in: CGRect(x: 0, y: 0, width: 1, height: 1))
        let color = NSColor(red: Double(pixel[0]) / 255, green: Double(pixel[1]) / 255, blue: Double(pixel[2]) / 255, alpha: 1)
        return color.saturationComponent > 0.25 ? color.hueComponent : nil
    }
}
