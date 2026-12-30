import Foundation

/// Shows how fast a game runs, in a corner of its picture. For everything that draws with Metal, the display is a part of macOS,
/// the Metal Performance HUD, and the names of its variables are in Apple's "Customizing the Metal Performance HUD". That covers
/// DirectX, and old Mac games in 32Silicon. For OpenGL games from Windows, tools/gl_display.mm draws the same values.
enum PerformanceDisplay {
    static let elements = "fps,frameinterval,frameintervalgraph"

    static func environment(for game: Game, in paths: AppPaths, openGL: URL? = InsertedLibrary.glDisplay.bundled()) -> [String: String] {
        guard game.settings.performance || game.steamGames.values.contains(where: \.performance) else { return [:] }
        var environment = ["MTL_HUD_ELEMENTS": elements]
        // Steam's own windows draw with Metal, too. So our parts inside Wine turn the display on for its games only, see
        // tools/driver/names.cpp and tools/app_name.c.
        if game.settings.performance { environment[game.kind == .steam ? "IRONVEIL_PERFORMANCE" : "MTL_HUD_ENABLED"] = "1" }
        if game.kind != .oldMac { environment["IRONVEIL_GL_DISPLAY"] = InsertedLibrary.glDisplay.install(from: openGL, in: paths) }
        return environment
    }
}
