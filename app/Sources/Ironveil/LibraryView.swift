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
            if model.setup != .ready {
                SetupView()
            } else if model.games.isEmpty {
                ContentUnavailableView {
                    Label("No games yet", systemImage: "gamecontroller")
                } description: {
                    Text("Double-click a Windows .exe in Finder, or drop it here.")
                } actions: {
                    Button("Open Windows Program…", action: chooseProgram)
                }
            } else {
                grid
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .toolbar {
            if model.setup == .ready {
                Button("Open Windows Program", systemImage: "plus", action: chooseProgram)
            }
        }
        .dropDestination(for: URL.self) { urls, _ in
            guard let program = urls.first(where: { $0.pathExtension.lowercased() == "exe" }) else { return false }
            model.open(program)
            return true
        }
        .sheet(item: $model.request) { RequestView(request: $0) }
        .sheet(item: $model.choice) { ChoiceView(choice: $0) }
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
        let installed = game.executable.path.hasPrefix(model.paths.folder(for: game.id).driveC.path)
        return installed
            ? "The game, its saves and its settings are deleted. This cannot be undone."
            : "Saves and settings on the game's Windows drive are deleted. This cannot be undone. The game's own folder stays where it is."
    }

    private var grid: some View {
        ScrollView {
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

            if isRunning {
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
            Text("Ironveil uses Wine and Mullion, two free programs, to run Windows games. The download is 257 MB and takes about 1 GB of disk space. It happens once.")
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

    var body: some View {
        VStack(spacing: 12) {
            GameIcon(image: request.icon.flatMap(NSImage.init(data:)), size: 72)
            Text("Run \(request.game.name)?").font(.title3.bold()).multilineTextAlignment(.center)
            Text("Only run programs you trust. This one will be able to read and change everything in this folder:")
                .multilineTextAlignment(.center).foregroundStyle(.secondary)
            Text(request.game.sharedFolder.path.replacingOccurrences(of: NSHomeDirectory(), with: "~"))
                .font(.callout.monospaced()).textSelection(.enabled).multilineTextAlignment(.center)
            HStack {
                Button("Cancel", role: .cancel) { model.request = nil }.keyboardShortcut(.cancelAction)
                Button("Run") { model.accept(request) }.keyboardShortcut(.defaultAction)
                    .disabled(model.setup != .ready)
            }
            .padding(.top, 6)
            if model.setup != .ready {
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
