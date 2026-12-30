import CoreGraphics
import Foundation

/// Lets Windows programs draw every pixel of a Retina display.
///
/// macOS counts in points, and a Retina display has four pixels for each. Wine takes a point for a pixel, so macOS enlarges
/// the picture, and it gets blurry. With Wine's own `RetinaMode`, programs see all pixels. Everything would then be half as
/// large, so Windows also gets a display scale of 200%, and programs that know such scales draw larger.
///
/// Wine doubles the windows of programs that do not know them. But a full-screen game asks for a window as large as its
/// resolution, which already counts in pixels. Doubled, only the top left quarter of it fits on the display. So all programs
/// count as knowing scales. Mach9's Wine has a rule for that, and the older one an entry in the registry.
///
/// Wine reads both once for a whole Windows drive. Call this only while no Wine uses the prefix.
enum RetinaMode {
    private static let driver = #"Software\\Wine\\Mac Driver"#, desktop = #"Control Panel\\Desktop"#
    private static let layers = #"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers"#
    private static let knowsScales = #""~ HIGHDPIAWARE""#

    static func set(_ wanted: Bool, in prefix: URL, wine: Wine, display: Bool = mainDisplayIsRetina()) throws {
        let on = wanted && display
        try Registry.change(in: prefix) { registry in
            // A prefix that never had it stays as it is, with a scale that the player may have chosen in Wine's settings.
            guard on || registry.value("RetinaMode", in: driver) == #""y""# else { return }
            registry.put("RetinaMode", on ? #""y""# : #""n""#, in: driver)
            registry.put("LogPixels", on ? "dword:000000c0" : "dword:00000060", in: desktop)
            // The default value of this key is for all programs. That is Wine's own addition, and Windows does not have it.
            if on && wine == .rosetta {
                registry.put("", knowsScales, in: layers)
            } else if registry.value("", in: layers) == knowsScales {
                registry.remove("", in: layers)
            }
        }
    }

    static func mainDisplayIsRetina() -> Bool {
        guard let mode = CGDisplayCopyDisplayMode(CGMainDisplayID()) else { return false }
        return mode.pixelWidth >= 2 * mode.width
    }
}
