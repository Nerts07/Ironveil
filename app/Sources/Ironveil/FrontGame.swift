import AppKit
import Combine
import IronveilCore

/// Lets the fn key be Ctrl as long as a Windows game is in front, and no longer. The Touch Bar takes no notice of it then. Ironveil
/// runs at least as long as its games, so this also works when a game crashes or is stopped.
@MainActor
final class FrontGame {
    private let fnKey = FnKey(), touchBar = TouchBar()
    private var watch: AnyCancellable?

    init(isGame: @escaping (URL) -> Bool) {
        set(isGame: false)  // in case that Ironveil itself crashed
        watch = NSWorkspace.shared.publisher(for: \.frontmostApplication).sink { [weak self] app in
            self?.set(isGame: app?.executableURL.map(isGame) ?? false)
        }
    }

    private func set(isGame: Bool) {
        fnKey.set(isControl: isGame)
        touchBar?.set(ignoresFn: isGame)
    }

    func stop() {
        watch = nil
        set(isGame: false)
    }
}
