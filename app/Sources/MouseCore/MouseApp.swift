import AppKit

/// The app Ironveil Mouse, for all other programs.
public enum MouseApp {
    public static let identifier = "app.ironveil.mouse"

    /// It then takes care of the mouse alone. Two programs that both take back their change would end with the wrong one.
    @MainActor public static var isRunning: Bool { !NSRunningApplication.runningApplications(withBundleIdentifier: identifier).isEmpty }
}
