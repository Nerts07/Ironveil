import IronveilCore
import SwiftUI
import UniformTypeIdentifiers

struct LibraryView: View {
    @Environment(AppModel.self) private var model
    let chooseProgram: () -> Void
    @State private var details: Game?
    @State private var removing: Game?

    var body: some View {
        @Bindable var model = model
        Group {
            if model.setup != .ready && !model.games.contains(where: { $0.kind == .oldMac }) {
                SetupView()
            } else if model.games.isEmpty {
                ContentUnavailableView {
                    Label("No games yet", systemImage: "gamecontroller")
                } description: {
                    Text("Drop a Windows .exe or an old 32-bit Mac game here.")
                } actions: {
                    Button("Open Game…", action: chooseProgram)
                    Button("Add Steam for Windows…") { model.openSteam() }
                }
            } else {
                grid
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .toolbar {
            Menu("Add", systemImage: "plus") {
                Button("Open Game…", action: chooseProgram)
                Button("Steam for Windows…") { model.openSteam() }
            }
        }
        .dropDestination(for: URL.self) { urls, _ in
            guard let program = urls.first(where: AppModel.canOpen) else { return false }
            model.open(program)
            return true
        }
        .sheet(item: $model.request) { RequestView(request: $0) }
        .sheet(item: $model.choice) { ChoiceView(choice: $0) }
        .sheet(isPresented: $model.asksForSteam) { AddSteamView() }
        .sheet(item: $model.steamGames) { SteamGamesView(found: $0) }
        .sheet(item: $details) { game in
            GameSettingsView(game: game) {
                details = nil
                removing = game
            }
        }
        .alert(
            model.problem?.title ?? "", isPresented: .constant(model.problem != nil), presenting: model.problem
        ) { problem in
            Button("OK") { model.problem = nil }
            if let log = problem.log {
                Button("Show Log") {
                    NSWorkspace.shared.activateFileViewerSelecting([log])
                    model.problem = nil
                }
            }
        } message: {
            Text($0.message)
        }
        .confirmationDialog(
            "Remove \(removing?.name ?? "")?", isPresented: .constant(removing != nil), presenting: removing
        ) { game in
            Button("Remove", role: .destructive) {
                model.remove(game)
                removing = nil
            }
            Button("Cancel", role: .cancel) { removing = nil }
        } message: { game in
            Text(removalMessage(for: game))
        }
    }

    private func removalMessage(for game: Game) -> String {
        if game.kind == .oldMac {
            return "Its settings, and the saves that Ironveil keeps for it, are deleted. This cannot be undone. The game itself stays where it is."
        }
        if game.kind == .steam {
            return "Steam is deleted with every game installed in it, and with saves that are only on this Mac. This cannot be undone. Games you bought stay in your Steam account."
        }
        let installed = game.executable.path.hasPrefix(model.paths.folder(for: game.id).driveC.path)
        return installed
            ? "The game, its saves and its settings are deleted. This cannot be undone."
            : "Saves and settings on the game's Windows drive are deleted. This cannot be undone. The game's own folder stays where it is."
    }

    private var grid: some View {
        ScrollView {
            if model.setup != .ready { SetupView().padding(.bottom, -20) }  // Windows games still need it
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 130, maximum: 170), spacing: 16)], spacing: 20) {
                ForEach(model.games) { game in
                    GameTile(game: game) { details = game }
                        .contextMenu {
                            if model.running.contains(game.id) {
                                Button("Stop") { model.stop(game) }
                            } else {
                                Button("Play") { model.play(game) }
                            }
                            Button("Settings…") { details = game }
                            Divider()
                            Button("Make Mac App") { model.makeShortcut(game) }
                            Button("Show in Finder") { model.showInFinder(game) }
                            Divider()
                            Button("Remove…", role: .destructive) { removing = game }
                                .disabled(model.running.contains(game.id))
                        }
                }
            }
            .padding(20)
        }
    }
}

private struct GameTile: View {
    @Environment(AppModel.self) private var model
    let game: Game
    let showSettings: () -> Void

    private var isRunning: Bool { model.running.contains(game.id) }

    var body: some View {
        VStack(spacing: 4) {
            Button { model.play(game) } label: {
                VStack(spacing: 8) {
                    GameIcon(image: model.icon(for: game), size: 84)
                    Text(game.name).font(.headline).lineLimit(2).multilineTextAlignment(.center)
                }
                .frame(maxWidth: .infinity)
                .padding(12)
                .contentShape(.rect(cornerRadius: 12))
            }
            .buttonStyle(TileButtonStyle())
            .disabled(isRunning)
            .help(isRunning ? "\(game.name) is running" : "Play \(game.name)")
            .accessibilityLabel(isRunning ? "\(game.name), running" : "Play \(game.name)")

            if isRunning, let wait = model.waits[game.id] {
                if let share = wait.share {
                    ProgressView(value: share) { Text(wait.text) }.frame(width: 100)
                } else {
                    ProgressView(wait.text)
                }
            } else if isRunning {
                Button("Stop", systemImage: "stop.fill") { model.stop(game) }
                    .help("Close \(game.name) now. Unsaved progress is lost.")
            } else {
                Button("Settings", systemImage: "gearshape", action: showSettings)
                    .labelStyle(.iconOnly)
                    .buttonStyle(.borderless)
                    .help("Settings for \(game.name)")
            }
        }
        .controlSize(.small)
        .frame(minHeight: 170, alignment: .top)
    }
}

private struct TileButtonStyle: ButtonStyle {
    @State private var hovering = false

    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .background(.quaternary.opacity(configuration.isPressed ? 1 : hovering ? 0.6 : 0), in: .rect(cornerRadius: 12))
            .onHover { hovering = $0 }
    }
}

struct GameIcon: View {
    let image: NSImage?
    let size: CGFloat

    var body: some View {
        if let image {
            Image(nsImage: image).resizable().interpolation(.high).scaledToFit().frame(width: size, height: size)
        } else {
            Image(systemName: "gamecontroller.fill")
                .font(.system(size: size * 0.42))
                .foregroundStyle(.secondary)
                .frame(width: size, height: size)
                .background(.quaternary, in: .rect(cornerRadius: size * 0.22))
        }
    }
}

private struct SetupView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        VStack(spacing: 14) {
            Image(systemName: "arrow.down.circle").font(.system(size: 44)).foregroundStyle(.secondary)
            Text("One download before you play").font(.title2.bold())
            Text("Ironveil uses Wine and Mullion, two free programs, to run Windows games. The download is 257 MB and takes about 1 GB of disk space. It happens once. Old 32-bit Mac games do not need it, so you can drop one here now.")
                .multilineTextAlignment(.center).foregroundStyle(.secondary).frame(maxWidth: 400)
            switch model.setup {
            case .needed, .ready:
                Button("Download") { model.installRuntime() }.buttonStyle(.borderedProminent).controlSize(.large)
            case .downloading(let value):
                ProgressView(value: value) { Text("Downloading, \(Int(value * 100))%") }.frame(width: 280)
            case .installing:
                ProgressView("Installing. This takes about a minute.").controlSize(.small)
            }
        }
        .padding(40)
    }
}

/// Asked once for every new program, before any of its code runs.
private struct RequestView: View {
    @Environment(AppModel.self) private var model
    let request: AppModel.Request

    private var needsSetup: Bool { request.game.kind == .windows && model.setup != .ready }

    var body: some View {
        VStack(spacing: 12) {
            GameIcon(image: request.icon.flatMap(NSImage.init(data:)), size: 72)
            Text("Run \(request.game.name)?").font(.title3.bold()).multilineTextAlignment(.center)
            switch request.game.kind {
            case .windows, .steam:
                Text("Only run programs you trust. This one will be able to read and change everything in this folder:")
                    .multilineTextAlignment(.center).foregroundStyle(.secondary)
                Text(request.game.sharedFolder.path.replacingOccurrences(of: NSHomeDirectory(), with: "~"))
                    .font(.callout.monospaced()).textSelection(.enabled).multilineTextAlignment(.center)
            case .oldMac:
                Text("Only run games you trust. An old Mac game can read and change **all your files**, like any other Mac app without protection.")
                    .multilineTextAlignment(.center).foregroundStyle(.secondary)
                Text("Ironveil runs it with 32Silicon, a free program that Apple has not checked. The first old Mac game downloads it once, 17 MB.")
                    .multilineTextAlignment(.center).foregroundStyle(.secondary)
            }
            HStack {
                Button("Cancel", role: .cancel) { model.request = nil }.keyboardShortcut(.cancelAction)
                Button("Run") { model.accept(request) }.keyboardShortcut(.defaultAction)
                    .disabled(needsSetup)
            }
            .padding(.top, 6)
            if needsSetup {
                Text("Finish the download first, then open the program again.").font(.caption).foregroundStyle(.secondary)
            }
        }
        .padding(24)
        .frame(width: 400)
    }
}

/// Shown after a setup program has installed something.
private struct ChoiceView: View {
    @Environment(AppModel.self) private var model
    let choice: AppModel.Choice
    @State private var selection: URL?

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("Which one is the game?").font(.title3.bold())
            Text("\(choice.game.name) installed new programs. Ironveil will open the one you choose from now on.")
                .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            List(choice.programs, id: \.self, selection: $selection) { program in
                VStack(alignment: .leading) {
                    Text(program.lastPathComponent)
                    Text(program.deletingLastPathComponent().lastPathComponent).font(.caption).foregroundStyle(.secondary)
                }
            }
            .frame(height: 180)
            HStack {
                Spacer()
                Button("Not Now", role: .cancel) { model.choice = nil }.keyboardShortcut(.cancelAction)
                Button("Use This") { if let selection { model.use(selection, for: choice.game) } }
                    .keyboardShortcut(.defaultAction).disabled(selection == nil)
            }
        }
        .padding(24)
        .frame(width: 440)
        .onAppear { selection = choice.programs.first }
    }
}

/// The old Mac games in Steam's library folders on this Mac.
private struct SteamGamesView: View {
    @Environment(AppModel.self) private var model
    let found: AppModel.SteamGames
    @State private var selection: URL?

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("Old Mac games in Steam").font(.title3.bold())
            if found.apps.isEmpty {
                Text("Steam has no 32-bit Mac game installed on this Mac. Install one in Steam first, then look here again.")
                    .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            } else {
                Text("Games that need Steam only start while Steam is open and you are signed in.")
                    .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                List(found.apps, id: \.self, selection: $selection) { app in
                    Text(app.deletingPathExtension().lastPathComponent)
                }
                .frame(height: 180)
            }
            HStack {
                Spacer()
                Button(found.apps.isEmpty ? "OK" : "Cancel", role: .cancel) { model.steamGames = nil }
                    .keyboardShortcut(.cancelAction)
                if !found.apps.isEmpty {
                    Button("Open") {
                        model.steamGames = nil
                        if let selection { model.open(selection) }
                    }
                    .keyboardShortcut(.defaultAction).disabled(selection == nil)
                }
            }
        }
        .padding(24)
        .frame(width: 440)
        .onAppear { selection = found.apps.first }
    }
}

/// Asked once, before Steam for Windows is downloaded.
private struct AddSteamView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        VStack(spacing: 12) {
            Text("Add Steam for Windows?").font(.title3.bold())
            Text("Ironveil loads Valve's own Steam and runs it with Wine. You sign in to Steam yourself, and Ironveil never sees your password. Your Windows games then download and start in Steam.")
                .multilineTextAlignment(.center).foregroundStyle(.secondary)
            Text("Steam loads about 510 MB and takes about 2 GB of disk space, without games. While it runs, it needs about 2.5 GB of memory. On a Mac with 8 GB, that leaves little for large games.")
                .multilineTextAlignment(.center).foregroundStyle(.secondary)
            HStack {
                Button("Cancel", role: .cancel) { model.asksForSteam = false }.keyboardShortcut(.cancelAction)
                Button("Add Steam") { model.addSteam() }.keyboardShortcut(.defaultAction).disabled(model.setup != .ready)
            }
            .padding(.top, 6)
            if model.setup != .ready {
                Text("Finish the download for Windows games first, then add Steam.").font(.caption).foregroundStyle(.secondary)
            }
        }
        .fixedSize(horizontal: false, vertical: true)
        .padding(24)
        .frame(width: 420)
    }
}
