import AppKit
import IronveilCore
import SwiftUI

@main
struct IronveilApp: App {
    @NSApplicationDelegateAdaptor private var delegate: AppDelegate

    var body: some Scene {
        // The delegate owns the only window, because a game started from its own icon should not show it.
        Settings { EmptyView() }
            .commands {
                CommandGroup(replacing: .appSettings) {}
                CommandGroup(replacing: .newItem) {
                    Button("Open Game…") { delegate.chooseProgram() }.keyboardShortcut("o")
                    Button("Steam for Windows…") { delegate.openSteam() }
                    Button("Old Mac Games in Steam…") { delegate.showSteamGames() }
                }
            }
    }
}

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    let model = AppModel()
    private var window: NSWindow?
    private var startedByShortcut = false

    // Files and links arrive before applicationDidFinishLaunching.
    func application(_ application: NSApplication, open urls: [URL]) {
        for url in urls {
            if url.isFileURL {
                showWindow()
                model.open(url)
            } else if let id = Self.gameID(from: url) {
                if window == nil { startedByShortcut = true }
                model.play(id: id)
                if model.problem != nil { showWindow() }
            }
        }
    }

    /// Accepts only `ironveil://play/<id>`. A web page can send this too, so it must never do more than start a game
    /// the player has already approved.
    static func gameID(from url: URL) -> UUID? {
        guard url.scheme?.lowercased() == "ironveil", url.host() == "play", url.pathComponents.count == 2 else { return nil }
        return UUID(uuidString: url.lastPathComponent)
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        model.onIdle = { [weak self] in self?.gamesEnded() }
        if startedByShortcut && window == nil {
            NSApp.setActivationPolicy(.accessory)  // the game has its own Dock icon
        } else {
            showWindow()
        }
    }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows: Bool) -> Bool {
        showWindow()
        return false
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        model.running.isEmpty
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard !model.running.isEmpty else { return .terminateNow }
        let alert = NSAlert()
        alert.messageText = "A game is still running"
        alert.informativeText = "Quitting Ironveil closes it. Anything you have not saved in the game is lost."
        alert.addButton(withTitle: "Cancel")
        alert.addButton(withTitle: "Quit Game and Ironveil").hasDestructiveAction = true
        guard alert.runModal() == .alertSecondButtonReturn else { return .terminateCancel }
        Task {
            await model.stopAll()
            sender.reply(toApplicationShouldTerminate: true)
        }
        return .terminateLater
    }

    /// Without a window there is nothing left to do, so leave instead of staying in memory.
    private func gamesEnded() {
        if model.problem != nil || model.choice != nil { return showWindow() }
        if window?.isVisible != true { NSApp.terminate(nil) }
    }

    func showWindow() {
        startedByShortcut = false
        NSApp.setActivationPolicy(.regular)
        if window == nil {
            let window = NSWindow(
                contentRect: NSRect(x: 0, y: 0, width: 760, height: 520),
                styleMask: [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView],
                backing: .buffered, defer: false)
            window.title = "Ironveil"
            window.isReleasedWhenClosed = false
            window.contentViewController = NSHostingController(
                rootView: LibraryView(chooseProgram: { [weak self] in self?.chooseProgram() }).environment(model))
            window.setContentSize(NSSize(width: 760, height: 520))
            window.contentMinSize = NSSize(width: 520, height: 380)
            window.center()
            window.setFrameAutosaveName("library")
            self.window = window
        }
        window?.makeKeyAndOrderFront(nil)
        NSApp.activate()
    }

    func openSteam() {
        showWindow()
        model.openSteam()
    }

    func showSteamGames() {
        showWindow()
        model.steamGames = AppModel.SteamGames(apps: SteamLibrary.oldMacGames())
    }

    func chooseProgram() {
        showWindow()
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.exe, .applicationBundle]
        panel.message = "Choose a Windows game, its setup program, or an old 32-bit Mac game."
        guard let window else { return }
        panel.beginSheetModal(for: window) { [model] response in
            if response == .OK, let url = panel.url { model.open(url) }
        }
    }
}
