import CoreGraphics
import Foundation
import ImageIO

/// Makes a small Mac app for one game, so it appears in Spotlight and can stay in the Dock.
/// The app holds no game files. It only asks Ironveil to start the game.
public struct ShortcutBuilder: Sendable {
    static let identifierPrefix = "app.ironveil.game."
    public let folder: URL

    public init(folder: URL = .homeDirectory.appending(path: "Applications/Ironveil Games", directoryHint: .isDirectory)) {
        self.folder = folder
    }

    public func existing(for game: Game) -> URL? {
        let apps = (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)) ?? []
        return apps.first { identifier(of: $0) == Self.identifierPrefix + game.id.uuidString }
    }

    @discardableResult
    public func make(for game: Game, icon: Data?) async throws -> URL {
        let manager = FileManager.default
        if let old = existing(for: game) { try manager.removeItem(at: old) }
        let app = freeURL(named: Self.fileName(for: game.name))
        let contents = app.appending(path: "Contents")
        try manager.createDirectory(at: contents.appending(path: "MacOS"), withIntermediateDirectories: true)
        try manager.createDirectory(at: contents.appending(path: "Resources"), withIntermediateDirectories: true)

        var info: [String: Any] = [
            "CFBundleIdentifier": Self.identifierPrefix + game.id.uuidString,
            "CFBundleName": game.name,
            "CFBundleExecutable": "launch",
            "CFBundlePackageType": "APPL",
            "CFBundleShortVersionString": "1.0",
            "LSApplicationCategoryType": "public.app-category.games",
            "LSArchitecturePriority": ["arm64"],
            "LSMinimumSystemVersion": "15.0",
        ]
        if let icon, let icns = Self.icns(from: icon) {
            try icns.write(to: contents.appending(path: "Resources/icon.icns"))
            info["CFBundleIconFile"] = "icon"
        }
        try PropertyListSerialization.data(fromPropertyList: info, format: .xml, options: 0)
            .write(to: contents.appending(path: "Info.plist"))
        // The id is a UUID, so nothing here comes from the game's name.
        let script = contents.appending(path: "MacOS/launch")
        try Data("#!/bin/sh\nexec /usr/bin/open 'ironveil://play/\(game.id.uuidString)'\n".utf8).write(to: script)
        try manager.setAttributes([.posixPermissions: 0o755], ofItemAtPath: script.path)
        try await Tool.check(URL(filePath: "/usr/bin/codesign"), ["--force", "--sign", "-", app.path])
        return app
    }

    public func remove(for game: Game) throws {
        if let app = existing(for: game) { try FileManager.default.removeItem(at: app) }
    }

    private func identifier(of app: URL) -> String? {
        let info = NSDictionary(contentsOf: app.appending(path: "Contents/Info.plist"))
        return info?["CFBundleIdentifier"] as? String
    }

    /// Never replaces an app that belongs to something else.
    private func freeURL(named name: String) -> URL {
        var url = folder.appending(path: name + ".app", directoryHint: .isDirectory)
        var number = 2
        while FileManager.default.fileExists(atPath: url.path) {
            url = folder.appending(path: "\(name) \(number).app", directoryHint: .isDirectory)
            number += 1
        }
        return url
    }

    static func fileName(for name: String) -> String {
        let clean = name.map { "/:\\".contains($0) || $0.isNewline ? "-" : String($0) }.joined()
            .trimmingCharacters(in: .whitespaces.union(CharacterSet(charactersIn: ".")))
        return clean.isEmpty ? "Game" : String(clean.prefix(80))
    }

    /// Scales the largest picture in an .ico file to the sizes a Mac icon needs.
    static func icns(from ico: Data) -> Data? {
        guard let source = CGImageSourceCreateWithData(ico as CFData, nil) else { return nil }
        let images = (0..<CGImageSourceGetCount(source)).compactMap { CGImageSourceCreateImageAtIndex(source, $0, nil) }
        guard let largest = images.max(by: { $0.width < $1.width }) else { return nil }
        let sizes = [16, 32, 128, 256, 512]
        let output = NSMutableData()
        guard let destination = CGImageDestinationCreateWithData(output, "com.apple.icns" as CFString, sizes.count, nil)
        else { return nil }
        for size in sizes {
            guard let context = CGContext(
                data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0,
                space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
            else { return nil }
            context.interpolationQuality = .high
            context.draw(largest, in: CGRect(x: 0, y: 0, width: size, height: size))
            guard let scaled = context.makeImage() else { return nil }
            CGImageDestinationAddImage(destination, scaled, nil)
        }
        return CGImageDestinationFinalize(destination) ? output as Data : nil
    }
}
