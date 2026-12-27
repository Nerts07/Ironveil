import Foundation

/// Windows always has fonts such as Arial, and many games open them by file name. Wine has none of them.
/// macOS includes the same fonts, so copy them from this Mac under the names Windows uses.
enum WindowsFonts {
    static let systemFolder = URL(filePath: "/System/Library/Fonts/Supplemental", directoryHint: .isDirectory)

    /// Windows file name, then macOS file name.
    static let names = [
        "arial.ttf": "Arial.ttf", "arialbd.ttf": "Arial Bold.ttf", "ariali.ttf": "Arial Italic.ttf",
        "arialbi.ttf": "Arial Bold Italic.ttf", "ariblk.ttf": "Arial Black.ttf",
        "times.ttf": "Times New Roman.ttf", "timesbd.ttf": "Times New Roman Bold.ttf",
        "timesi.ttf": "Times New Roman Italic.ttf", "timesbi.ttf": "Times New Roman Bold Italic.ttf",
        "cour.ttf": "Courier New.ttf", "courbd.ttf": "Courier New Bold.ttf",
        "couri.ttf": "Courier New Italic.ttf", "courbi.ttf": "Courier New Bold Italic.ttf",
        "verdana.ttf": "Verdana.ttf", "verdanab.ttf": "Verdana Bold.ttf",
        "verdanai.ttf": "Verdana Italic.ttf", "verdanaz.ttf": "Verdana Bold Italic.ttf",
        "georgia.ttf": "Georgia.ttf", "georgiab.ttf": "Georgia Bold.ttf",
        "georgiai.ttf": "Georgia Italic.ttf", "georgiaz.ttf": "Georgia Bold Italic.ttf",
        "trebuc.ttf": "Trebuchet MS.ttf", "trebucbd.ttf": "Trebuchet MS Bold.ttf",
        "trebucit.ttf": "Trebuchet MS Italic.ttf", "trebucbi.ttf": "Trebuchet MS Bold Italic.ttf",
        "tahoma.ttf": "Tahoma.ttf", "tahomabd.ttf": "Tahoma Bold.ttf",
        "comic.ttf": "Comic Sans MS.ttf", "comicbd.ttf": "Comic Sans MS Bold.ttf",
        "impact.ttf": "Impact.ttf", "webdings.ttf": "Webdings.ttf", "wingding.ttf": "Wingdings.ttf",
    ]

    /// Adds the fonts a prefix does not have yet. A font this Mac lacks is skipped, because a game may not need it.
    static func add(to prefix: URL, from source: URL = systemFolder) throws {
        let manager = FileManager.default
        let fonts = prefix.appending(path: "drive_c/windows/Fonts", directoryHint: .isDirectory)
        try manager.createDirectory(at: fonts, withIntermediateDirectories: true)
        for (windowsName, macName) in names {
            let target = fonts.appending(path: windowsName)
            let original = source.appending(path: macName)
            try copy(original, to: target)
        }
    }

    /// Gives an older prefix the fonts of the template. Cloning them takes no extra space.
    static func add(to prefix: URL, fromTemplate template: URL) throws {
        let source = template.appending(path: "drive_c/windows/Fonts", directoryHint: .isDirectory)
        let target = prefix.appending(path: "drive_c/windows/Fonts", directoryHint: .isDirectory)
        for name in names.keys {
            try copy(source.appending(path: name), to: target.appending(path: name))
        }
    }

    /// Two games may start at the same moment. The font appears whole or not at all, and the second copy is dropped.
    private static func copy(_ original: URL, to target: URL) throws {
        let manager = FileManager.default
        guard !manager.fileExists(atPath: target.path), manager.fileExists(atPath: original.path) else { return }
        let partial = target.deletingLastPathComponent().appending(path: ".\(UUID().uuidString)")
        try manager.copyItem(at: original, to: partial)
        do {
            try manager.moveItem(at: partial, to: target)
        } catch {
            try? manager.removeItem(at: partial)
            guard manager.fileExists(atPath: target.path) else { throw error }
        }
    }
}
