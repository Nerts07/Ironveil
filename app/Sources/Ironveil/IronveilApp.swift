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
                CommandGroup(after: .appInfo) {
                    Button("Check for Updates…") { delegate.lookForUpdate() }
                }
                CommandGroup(replacing: .appSettings) {
                    Button("Settings…") { delegate.showSettings() }.keyboardShortcut(",")
                }
                CommandGroup(replacing: .newItem) {
                    Button("Add Game…") { delegate.chooseProgram() }.keyboardShortcut("o")
                    Button("Open Steam") { delegate.openSteam() }
                    Button("Open Epic Games") { delegate.openEpic() }
                    Button("Find Mac Games") { delegate.findMacGames() }
                    Button("Search Games…") { delegate.showAllGames() }
                    Divider()
                    Button("Controller…") { delegate.showController() }
                    Button("Ironveil Mouse…") { delegate.showMouseApp() }
                    Button("Storage…") { delegate.showStorage() }
                }
            }
    }
}

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    let model = AppModel()
    private var window: NSWindow?
    private var startedByShortcut = false
    private var frontGame: FrontGame?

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
        model.onProblem = { [weak self] in self?.showWindow() }
        frontGame = FrontGame(kind: { [model] in model.kindOfGame($0) }, wantsMouse: { [model] in model.windowsMouse })
        model.onPrograms = { [weak self] in self?.frontGame?.look() }
        if startedByShortcut && window == nil {
            NSApp.setActivationPolicy(.accessory)  // the game has its own Dock icon
        } else {
            showWindow()
        }
    }

    /// The player may come back from Steam, where they installed or removed a game.
    func applicationDidBecomeActive(_ notification: Notification) {
        model.refreshSteamGames()
        if window != nil { model.lookForUpdate() }  // it may have been open for days
    }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows: Bool) -> Bool {
        showWindow()
        return false
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        model.running.isEmpty
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard model.hasGamesToClose else { return .terminateNow }  // games for today's Macs go on without Ironveil
        let alert = NSAlert()
        alert.messageText = "Quit and close your game?"
        alert.informativeText = "Anything you have not saved is lost."
        alert.addButton(withTitle: "Cancel")
        alert.addButton(withTitle: "Quit").hasDestructiveAction = true
        guard alert.runModal() == .alertSecondButtonReturn else { return .terminateCancel }
        model.onIdle = {}  // this already quits
        Task {
            await model.stopAll()
            sender.reply(toApplicationShouldTerminate: true)
        }
        return .terminateLater
    }

    func applicationWillTerminate(_ notification: Notification) {
        frontGame?.stop()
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
            let size = NSSize(width: 1120, height: 720)
            let window = NSWindow(
                contentRect: NSRect(origin: .zero, size: size),
                styleMask: [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView],
                backing: .buffered, defer: false)
            window.title = "Ironveil"
            window.titleVisibility = .hidden
            window.titlebarAppearsTransparent = true
            // An empty toolbar moves the window's buttons down to the height of ours.
            window.toolbar = NSToolbar()
            window.toolbarStyle = .unified
            window.isMovableByWindowBackground = true
            window.appearance = NSAppearance(named: .darkAqua)
            window.backgroundColor = NSColor(Color.night)
            window.isReleasedWhenClosed = false
            window.contentViewController = NSHostingController(
                rootView: LibraryView(chooseProgram: { [weak self] in self?.chooseProgram() }).environment(model))
            window.setContentSize(size)
            window.contentMinSize = NSSize(width: 860, height: 600)
            window.center()
            window.setFrameAutosaveName("stage")
            self.window = window
        }
        window?.makeKeyAndOrderFront(nil)
        NSApp.activate()
        model.lookForUpdate()
    }

    func lookForUpdate() {
        showWindow()
        model.lookForUpdate(asked: true)
    }

    func openEpic() {
        showWindow()
        model.openEpic()
    }

    func openSteam() {
        showWindow()
        model.openSteam()
    }

    func findMacGames() {
        showWindow()
        model.findMacGames()
    }

    func showController() {
        showWindow()
        model.showsController = true
    }

    func showAllGames() {
        showWindow()
        model.showsController = false
        model.showsAll = !model.everything.isEmpty
    }

    func showSettings() {
        showWindow()
        model.showsSettings = true
    }

    /// Without it, the settings say what it is and have the button to get it.
    func showMouseApp() {
        model.findMouseApp()
        if model.mouseApp == nil { showSettings() } else { model.openMouseApp() }
    }

    func showStorage() {
        showWindow()
        model.showsDiskSpace = true
    }

    func chooseProgram() {
        showWindow()
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.exe, .applicationBundle, .shellScript]
        panel.message = "Choose a game or its installer."
        guard let window else { return }
        panel.beginSheetModal(for: window) { [model] response in
            if response == .OK, let url = panel.url { model.open(url) }
        }
    }
}
