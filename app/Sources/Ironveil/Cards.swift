import IronveilCore
import SwiftUI

/// The first thing a new player sees: one download, then the first game.
struct WelcomeView: View {
    @Environment(AppModel.self) private var model
    let chooseProgram: () -> Void

    var body: some View {
        ZStack {
            Vista(look: Scenery.first)
            LinearGradient(colors: [.night.opacity(0.92), .night.opacity(0.1)], startPoint: .leading, endPoint: .trailing)
            VStack(alignment: .leading, spacing: 0) {
                Helmet(size: 116).padding(.leading, -11)
                if model.setup == .ready {
                    Text("Add your first game").font(.title(44)).padding(.top, 14)
                    Text("Get it from Steam, or drop a game file into this window.").font(.system(size: 16)).foregroundStyle(.white.opacity(0.75)).padding(.top, 10)
                    HStack(spacing: 12) {
                        Button("Add Steam") { model.openSteam() }.buttonStyle(EmberButton(large: true)).keyboardShortcut(.defaultAction)
                        Button("Choose a file", action: chooseProgram).buttonStyle(QuietButton(large: true))
                    }
                    .padding(.top, 30)
                } else {
                    Text("Windows games.\nOn your Mac.").font(.title(44)).padding(.top, 14)
                    Text("One download, and you're ready.").font(.system(size: 16)).foregroundStyle(.white.opacity(0.75)).padding(.top, 10)
                    SetupButton(title: "Get started").padding(.top, 30)
                    Text(model.usualWine == .native ? "185 MB. Uses Mach9's Wine, a free program." : "257 MB. Uses Wine and Mullion, two free programs.")
                        .font(.system(size: 12)).foregroundStyle(.white.opacity(0.5)).padding(.top, 14)
                }
            }
            .padding(.leading, 64)
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .leading)
        }
    }
}

/// Asked once for every new game, before any of its code runs.
struct RequestView: View {
    @Environment(AppModel.self) private var model
    let request: AppModel.Request
    private var needsSetup: Bool { request.game.kind == .windows && model.setup != .ready }

    var body: some View {
        Card(title: "Play \(request.game.name)?", text: text) {
            if let icon = request.icon.flatMap(NSImage.init(data:)) {
                Image(nsImage: icon).resizable().interpolation(.high).scaledToFit().frame(width: 72, height: 72)
            } else {
                Sign(name: "gamecontroller.fill")
            }
        } content: {
            if request.game.kind == .windows {
                Text(request.game.sharedFolder.path.replacingOccurrences(of: NSHomeDirectory(), with: "~"))
                    .font(.system(size: 12, design: .monospaced)).foregroundStyle(.secondary).textSelection(.enabled).multilineTextAlignment(.center)
                    .padding(.horizontal, 12).padding(.vertical, 8).background(.white.opacity(0.06), in: .rect(cornerRadius: 8))
            }
        } buttons: {
            Button("Cancel") { model.request = nil }.buttonStyle(QuietButton()).keyboardShortcut(.cancelAction)
            Button("Play") { model.accept(request) }.buttonStyle(EmberButton()).keyboardShortcut(.defaultAction).disabled(needsSetup)
        }
    }

    private var text: String {
        if needsSetup { return "Finish the one-time download first, then add the game again." }
        return switch request.game.kind {
        case .mac: "macOS runs it, as if you had opened it yourself. Ironveil adds exact mouse movement, a frame counter, and a place beside your other games."
        case .oldMac: "Only play games you trust. A 32-bit Mac game can reach all your files.\n\nThe first one needs a 17 MB download: 32Silicon, a free program that Apple has not checked."
        case .windows, .steam, .epic: "Only play games you trust. It can read and change everything in this folder:"
        }
    }
}

/// After a setup program has installed something.
struct ChoiceView: View {
    @Environment(AppModel.self) private var model
    let choice: AppModel.Choice
    @State private var selection: URL?

    var body: some View {
        Card(title: "Installed. Which one is the game?", text: nil, width: 440) {
            Sign(name: "checkmark")
        } content: {
            Picks(items: choice.programs.map { ($0, $0.lastPathComponent, $0.deletingLastPathComponent().lastPathComponent) }, selection: $selection)
        } buttons: {
            Button("Later") { model.choice = nil }.buttonStyle(QuietButton()).keyboardShortcut(.cancelAction)
            Button("Use this") { if let selection { model.use(selection, for: choice.game) } }
                .buttonStyle(EmberButton()).keyboardShortcut(.defaultAction).disabled(selection == nil)
        }
        .onAppear { selection = choice.programs.first }
    }
}

/// The Mac games that are installed already, from Steam for Mac and from Applications.
struct FoundGamesView: View {
    @Environment(AppModel.self) private var model
    let found: AppModel.FoundGames
    @State private var selection: URL?

    var body: some View {
        Card(
            title: found.games.isEmpty ? "No new Mac games found" : "Mac games on this Mac",
            text: found.games.isEmpty
                ? "Ironveil looked in Applications and in Steam for Mac. You can also drop any Mac game on this window."
                : "Not there? Drop any Mac game on this window. For games from Steam, keep Steam open while you play.", width: 440
        ) {
            Sign(name: "magnifyingglass")
        } content: {
            if !found.games.isEmpty { Picks(items: found.games.map { ($0.game.executable, $0.game.name, $0.place) }, selection: $selection) }
        } buttons: {
            Button(found.games.isEmpty ? "OK" : "Cancel") { model.foundGames = nil }.buttonStyle(QuietButton()).keyboardShortcut(.cancelAction)
            if !found.games.isEmpty {
                Button("Add") {
                    model.foundGames = nil
                    if let selection { model.open(selection) }
                }
                .buttonStyle(EmberButton()).keyboardShortcut(.defaultAction).disabled(selection == nil)
            }
        }
        .onAppear { selection = found.games.first?.game.executable }
    }
}

/// A short list with one choice.
private struct Picks: View {
    let items: [(url: URL, name: String, note: String?)]
    @Binding var selection: URL?

    var body: some View {
        ScrollView {
            VStack(spacing: 4) {
                ForEach(items, id: \.url) { item in
                    Button { selection = item.url } label: {
                        HStack {
                            VStack(alignment: .leading, spacing: 1) {
                                Text(item.name).font(.system(size: 13, weight: .semibold))
                                if let note = item.note { Text(note).font(.system(size: 11)).foregroundStyle(.secondary) }
                            }
                            Spacer()
                            if selection == item.url { Image(systemName: "checkmark").font(.system(size: 12, weight: .bold)).foregroundStyle(Color.ember) }
                        }
                        .padding(.horizontal, 14).padding(.vertical, 9)
                        .background(.white.opacity(selection == item.url ? 0.12 : 0.04), in: .rect(cornerRadius: 9))
                        .contentShape(.rect)
                    }
                    .buttonStyle(.plain)
                    .accessibilityAddTraits(selection == item.url ? .isSelected : [])
                }
            }
        }
        .frame(height: min(CGFloat(items.count) * 52, 220))
    }
}

/// Asked once, before Steam for Windows is downloaded.
struct AddSteamView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        Card(
            title: "Add Steam?",
            text: model.setup == .ready
                ? "Your Windows games from Steam, on this Mac. You sign in yourself, and Ironveil never sees your password.\n\nNeeds 2 GB of space. With 8 GB of memory, very large games may be slow."
                : "Finish the one-time download first."
        ) {
            Sign(name: "bag.fill")
        } buttons: {
            Button("Cancel") { model.asksForSteam = false }.buttonStyle(QuietButton()).keyboardShortcut(.cancelAction)
            Button("Add Steam") { model.addSteam() }.buttonStyle(EmberButton()).keyboardShortcut(.defaultAction).disabled(model.setup != .ready)
        }
    }
}

/// Asked once, before the Epic Games launcher is downloaded.
struct AddEpicView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        Card(
            title: "Add Epic Games?",
            text: model.setup == .ready
                ? "Your Windows games from Epic, on this Mac. You sign in yourself, and Ironveil never sees your password.\n\nNeeds 2 GB of space. When Epic's first window opens, click Update.\n\nOnline games with strict anti-cheat, such as Fortnite, do not run on a Mac this way."
                : "Finish the one-time download first."
        ) {
            Sign(name: "bag.fill")
        } buttons: {
            Button("Cancel") { model.asksForEpic = false }.buttonStyle(QuietButton()).keyboardShortcut(.cancelAction)
            Button("Add Epic Games") { model.addEpic() }.buttonStyle(EmberButton()).keyboardShortcut(.defaultAction).disabled(model.setup != .ready)
        }
    }
}

/// A game wants another engine or picture than Steam runs with.
struct RestartView: View {
    @Environment(AppModel.self) private var model
    let game: SteamGame

    var body: some View {
        Card(title: "Restart Steam?", text: "\(game.name) needs Steam to start again with other settings. All Steam games will close, so save first.") {
            Sign(name: "arrow.clockwise")
        } buttons: {
            Button("Cancel") { model.needsRestart = nil }.buttonStyle(QuietButton()).keyboardShortcut(.cancelAction)
            Button("Restart and play") { model.restartSteam(for: game) }.buttonStyle(EmberButton()).keyboardShortcut(.defaultAction)
        }
    }
}

/// Something went wrong. Says what, and offers what may help.
struct ProblemView: View {
    @Environment(AppModel.self) private var model
    let problem: AppModel.Problem

    var body: some View {
        Card(title: problem.title, text: problem.message) {
            Sign(name: problem.sign)
        } buttons: {
            if let log = problem.log {
                Button("Details") {
                    NSWorkspace.shared.activateFileViewerSelecting([log])
                    model.problem = nil
                }
                .buttonStyle(QuietButton()).help("Shows the log file")
            }
            if let fix = problem.fix {
                Button("Not now") { model.problem = nil }.buttonStyle(QuietButton()).keyboardShortcut(.cancelAction)
                Button(fix.title) {
                    fix.action()
                    model.problem = nil
                }
                .buttonStyle(EmberButton()).keyboardShortcut(.defaultAction)
            } else {
                Button("OK") { model.problem = nil }.buttonStyle(EmberButton()).keyboardShortcut(.defaultAction)
            }
        }
    }
}

/// Before a game leaves the library. Its saves go, too, so this says exactly what is lost.
struct RemoveView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss
    let game: Game
    let removed: () -> Void

    var body: some View {
        Card(title: "Remove \(game.name)?", text: text) {
            Sign(name: "trash.fill")
        } buttons: {
            Button("Keep it") { dismiss() }.buttonStyle(QuietButton()).keyboardShortcut(.cancelAction)
            Button("Remove") {
                dismiss()
                removed()
                model.remove(game)
            }
            .buttonStyle(EmberButton())
        }
    }

    private var text: String {
        if game.kind == .mac { return "It only leaves this library. The game and its saves stay on your Mac." }
        let gone = switch game.kind {
        case .steam: "Steam, all games in it, and saves that are only on this Mac will be deleted. Games you bought stay in your Steam account."
        case .epic: "Epic Games, all games in it, and saves that are only on this Mac will be deleted. Games you own stay in your Epic account."
        case .oldMac, .mac: "Its saves and settings in Ironveil will be deleted. The game itself stays on your Mac."
        case .windows:
            game.executable.path.hasPrefix(model.paths.folder(for: game.id).driveC.path)
                ? "The game, its saves and its settings will be deleted." : "Its saves and settings in Ironveil will be deleted. The game itself stays on your Mac."
        }
        return gone + " Save backups go, too. You cannot undo this."
    }
}
