import AppKit
import Combine
import IronveilCore
import MouseCore

/// Changes keyboard and mouse as long as a game is in front, and no longer. In a Windows game, the fn key is Ctrl, and the Touch Bar
/// takes no notice of it. In every game, each step of the mouse counts the same. Ironveil runs at least as long as its games, so this
/// also works when a game crashes or is stopped.
@MainActor
final class FrontGame {
    enum Kind { case windows, oldMac, mac }

    private let fnKey = FnKey(), touchBar = TouchBar(), mouse = ExactMouse()
    private let kind: (NSRunningApplication) -> Kind?
    private let wantsMouse: () -> Bool
    private var watch: Set<AnyCancellable> = []

    init(kind: @escaping (NSRunningApplication) -> Kind?, wantsMouse: @escaping () -> Bool) {
        (self.kind, self.wantsMouse) = (kind, wantsMouse)
        set(nil)  // in case that Ironveil itself crashed
        NSWorkspace.shared.publisher(for: \.frontmostApplication).sink { [weak self] app in self?.set(app.flatMap(kind)) }
        .store(in: &watch)
        // macOS may give the mouse its usual speed again while it wakes up.
        NSWorkspace.shared.notificationCenter.publisher(for: NSWorkspace.didWakeNotification).sink { [weak self] _ in
            guard let self, mouse.isOn else { return }
            mouse.set(isOn: true)
        }
        .store(in: &watch)
    }

    /// Looks again, because a Mac game may be in front a moment before Ironveil knows that it is one.
    func look() { set(NSWorkspace.shared.frontmostApplication.flatMap(kind)) }

    private func set(_ game: Kind?) {
        fnKey.set(isControl: game == .windows)
        touchBar?.set(ignoresFn: game == .windows)
        mouse.set(isOn: game != nil && wantsMouse() && !MouseApp.isRunning)
    }

    func stop() {
        watch = []
        set(nil)
    }
}
