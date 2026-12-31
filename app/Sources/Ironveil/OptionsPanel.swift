import IronveilCore
import SwiftUI

/// The options of one game, sliding in from the right. Every change is saved at once.
struct OptionsPanel: View {
    @Environment(AppModel.self) private var model
    let item: LibraryItem
    let close: () -> Void
    let remove: (Game) -> Void
    @State private var settings = GameSettings()
    @State private var name = ""
    @State private var startOptions = ""
    @State private var showsMore = false
    @State private var backups: [SaveBackups.Group] = []
    @State private var restoring: SaveBackups.Backup?
    @State private var restored = false

    /// Games in Steam are Windows games, too.
    private var kind: Game.Kind { if case .game(let game) = item { game.kind } else { .windows } }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(alignment: .firstTextBaseline) {
                if case .game = item, item.store == nil {
                    TextField("Name", text: $name).textFieldStyle(.plain).font(.title(20)).help("Click to rename")
                } else {
                    Text(item.name).font(.title(20)).lineLimit(2)
                }
                Spacer()
                Button("Close", systemImage: "xmark", action: close)
                    .labelStyle(.iconOnly).buttonStyle(.plain).font(.system(size: 14, weight: .bold)).foregroundStyle(.secondary)
                    .padding(6).contentShape(.rect)
            }
            .padding(.horizontal, 26).padding(.top, 30).padding(.bottom, 6)
            Text(item.isSteamItself ? "For all Steam games that have no options of their own." : item.store.map { "For all games in \($0). Applies next time you open it." } ?? "Applies next time you play.")
                .font(.system(size: 12)).foregroundStyle(.secondary).padding(.horizontal, 26).padding(.bottom, 10)
            ScrollView {
                VStack(alignment: .leading, spacing: 0) {
                    if model.picture(of: item) != nil {
                        VStack(alignment: .leading, spacing: 10) {
                            Label2("Screen mode", settings.picture.note(forStore: item.store != nil))
                            Choices(options: PictureSize.allCases.map { ($0, $0.name) }, value: $settings.picture)
                        }
                        .padding(.vertical, 13)
                        Line()
                    }
                    if kind.usesWine {
                        VStack(alignment: .leading, spacing: 10) {
                            Label2("Frame rate", "60 suits most games. 30 saves battery.")
                            Choices(options: [(30, "30"), (60, "60"), (120, "120"), (nil, "Max")], value: $settings.frameCap)
                        }
                        .padding(.vertical, 13)
                        Line()
                    }
                    if kind != .mac { Row("Less lag", "Mouse and keys react faster.", $settings.lessLag) }
                    Row("Show FPS", kind == .mac ? "A small counter in the corner. For games that draw with Metal." : "A small counter in the corner.", $settings.performance)
                    if kind == .mac {
                        HStack {
                            Label2("Wheel and trackpad", "Ironveil Mouse makes a notch or a short swipe one step in Mac games.")
                            Spacer()
                            Button(model.mouseDownload != nil ? "Loading" : model.mouseApp == nil ? "Get" : "Open") { model.openMouseApp() }
                                .buttonStyle(QuietButton()).disabled(model.mouseDownload != nil)
                        }
                        .padding(.vertical, 13)
                        .onAppear { model.findMouseApp() }
                        Line()
                    }
                    if model.art[item.id]?.hero == nil, !item.isSteamItself {
                        HStack {
                            Label2("Background", "Drawn just for this game.")
                            Spacer()
                            Button { Task { await model.drawBackground(for: item) } } label: { Label("Shuffle", systemImage: "shuffle") }.buttonStyle(QuietButton())
                        }
                        .padding(.vertical, 13)
                        Line()
                    }
                    if kind != .mac {
                        saves
                        Line()
                    }
                    more
                }
                .padding(.horizontal, 26).padding(.bottom, 26)
            }
            .scrollIndicators(.never)
        }
        .frame(width: 370)
        .frame(maxHeight: .infinity)
        .background(.regularMaterial)
        .background(Color.night.opacity(0.6))
        .overlay(alignment: .leading) { Rectangle().fill(.white.opacity(0.1)).frame(width: 1) }
        .onAppear(perform: read)
        .onChange(of: settings) { write() }
        .onChange(of: name) { write() }
        .onChange(of: startOptions) { settings.arguments = StartOptions.words(startOptions) }
        .confirmationDialog("Go back to this save?", isPresented: .constant(restoring != nil), presenting: restoring) { backup in
            Button("Go Back") {
                if let owner { restored = model.restore(backup, of: owner) }
                restoring = nil
                readBackups()
            }
            Button("Cancel", role: .cancel) { restoring = nil }
        } message: { backup in
            Text("From \(text(backup.date)). Your current save is kept, too.")
        }
    }

    // MARK: Parts

    private var saves: some View {
        HStack {
            Label2("Saves", restored ? "Done. You are back at the older save." : newest.map { "Last backup " + $0.formatted(.relative(presentation: .named)) } ?? "Backed up each time you quit.")
            Spacer()
            Menu("Restore") {
                if backups.count == 1, let only = backups.first {
                    choices(only)
                } else {
                    ForEach(backups) { group in Menu(group.name) { choices(group) } }
                }
            }
            .menuStyle(.button).buttonStyle(QuietButton()).menuIndicator(.hidden).fixedSize()
            .disabled(backups.isEmpty || owner.map { model.running.contains($0.id) } != false)
            .help(backups.isEmpty ? "Nothing to restore yet" : "Close the game first, then pick an older save")
        }
        .padding(.vertical, 13)
    }

    @ViewBuilder private var more: some View {
        Button {
            withAnimation(.smooth(duration: 0.25)) { showsMore.toggle() }
        } label: {
            HStack {
                Text("Something not working?").font(.system(size: 14, weight: .semibold))
                Spacer()
                Image(systemName: "chevron.down").font(.system(size: 11, weight: .bold)).rotationEffect(.degrees(showsMore ? 180 : 0)).foregroundStyle(.secondary)
            }
            .padding(.vertical, 15).contentShape(.rect)
        }
        .buttonStyle(.plain)
        if showsMore {
            if kind.usesWine {
                VStack(alignment: .leading, spacing: 10) {
                    Label2("Engine", engineNote)
                    Choices(options: [(Wine.native, "New"), (Wine.rosetta, "Classic")], value: Binding { settings.wine.usable } set: { settings.wine = $0 })
                        .disabled(Wine.native.usable != .native)
                }
                .padding(.vertical, 13)
                Row("Faster lights", "Helps in dark, busy scenes. Turn off if light looks odd.", $settings.fasterLights)
            }
            VStack(alignment: .leading, spacing: 8) {
                Label2("Start options", "Only if a guide tells you to.")
                TextField("", text: $startOptions, prompt: Text(item.isSteamItself ? "-silent" : "-windowed"))
                    .textFieldStyle(.plain).font(.system(size: 13, design: .monospaced))
                    .padding(.horizontal, 12).frame(height: 34)
                    .background(.white.opacity(0.08), in: .rect(cornerRadius: 9))
                    .accessibilityLabel("Start options")
            }
            .padding(.vertical, 13)
            HStack(spacing: 10) {
                if case .steam(let game) = item, model.steam?.steamGames[game.id] != nil {
                    Button("Reset options") { reset(game) }.buttonStyle(QuietButton())
                }
                if case .game(let game) = item {
                    Button(item.store.map { "Remove \($0)…" } ?? "Remove game…") { remove(game) }
                        .buttonStyle(QuietButton()).disabled(model.running.contains(game.id))
                }
            }
            .padding(.top, 8)
        }
    }

    private var engineNote: String {
        if Wine.native.usable != .native {
            let mac = ProcessInfo.processInfo.operatingSystemVersion
            return "New needs macOS 27. This Mac has macOS \(mac.majorVersion).\(mac.minorVersion), so it uses Classic."
        }
        return settings.wine == .rosetta ? "Classic stops working with macOS 28." : "Try Classic if the game acts up. Your saves stay."
    }

    private func choices(_ group: SaveBackups.Group) -> some View {
        ForEach(group.backups) { backup in
            Button(text(backup.date) + (backup.beforeRestore ? " (before going back)" : "")) { restoring = backup }
        }
    }

    private func text(_ date: Date) -> String { date.formatted(date: .abbreviated, time: .shortened) }

    // MARK: Reading and saving

    /// The library entry that keeps the options and saves.
    private var owner: Game? {
        switch item {
        case .game(let game): model.games.first { $0.id == game.id }
        case .steam: model.steam
        }
    }

    private var newest: Date? { backups.compactMap(\.backups.first?.date).max() }

    private func read() {
        guard let owner else { return }
        name = owner.name
        if case .steam(let game) = item { settings = owner.settings(for: game) } else { settings = owner.settings }
        startOptions = StartOptions.text(settings.arguments)
        readBackups()
    }

    private func readBackups() {
        guard let owner else { return }
        let all = model.saveBackups(of: owner)
        if case .steam(let game) = item {
            backups = all.filter { [game.name, game.folder.lastPathComponent].contains($0.name) }
        } else {
            backups = all
        }
    }

    private func write() {
        guard var changed = owner else { return }
        if case .steam(let game) = item {
            // The first change gives the game options of its own.
            guard changed.settings(for: game) != settings else { return }
            changed.steamGames[game.id] = settings
        } else {
            changed.settings = settings
            let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
            if !trimmed.isEmpty { changed.name = trimmed }
        }
        model.update(changed)
    }

    private func reset(_ game: SteamGame) {
        guard var steam = model.steam else { return }
        steam.steamGames[game.id] = nil
        model.update(steam)
        settings = steam.settings(for: game)
        startOptions = ""
    }
}

/// A name with a short explanation.
struct Label2: View {
    let title: String, note: String
    init(_ title: String, _ note: String) { (self.title, self.note) = (title, note) }

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(title).font(.system(size: 14, weight: .semibold))
            Text(note).font(.system(size: 12)).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
        }
    }
}

/// A switch with its name and a short explanation. The settings have the same.
struct Row: View {
    let title: String, note: String
    @Binding var isOn: Bool
    init(_ title: String, _ note: String, _ isOn: Binding<Bool>) { (self.title, self.note, _isOn) = (title, note, isOn) }

    var body: some View {
        Toggle(isOn: $isOn) {
            Label2(title, note).frame(maxWidth: .infinity, alignment: .leading)
        }
        .toggleStyle(.switch)
        .padding(.vertical, 13)
        Line()
    }
}

struct Line: View {
    var body: some View { Rectangle().fill(.white.opacity(0.08)).frame(height: 1) }
}

/// A few choices side by side. The chosen one is bright. The settings have the same.
struct Choices<Value: Hashable>: View {
    let options: [(value: Value, name: String)]
    @Binding var value: Value
    @Environment(\.isEnabled) private var isEnabled
    @Namespace private var space

    var body: some View {
        HStack(spacing: 4) {
            ForEach(options, id: \.value) { option in
                Button { value = option.value } label: {
                    Text(option.name).font(.system(size: 13, weight: .semibold))
                        .foregroundStyle(value == option.value ? .black : .white.opacity(0.8))
                        .frame(maxWidth: .infinity).frame(height: 30)
                        .background {
                            if value == option.value { RoundedRectangle(cornerRadius: 7).fill(.white).matchedGeometryEffect(id: "chosen", in: space) }
                        }
                        .contentShape(.rect)
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(value == option.value ? .isSelected : [])
            }
        }
        .padding(4)
        .background(.white.opacity(0.08), in: .rect(cornerRadius: 10))
        .opacity(isEnabled ? 1 : 0.5)
        .animation(.snappy(duration: 0.22), value: value)
    }
}

/// Start options as one line of text, and as the words that a program gets.
enum StartOptions {
    static func text(_ words: [String]) -> String { words.map { $0.contains(" ") ? "\"\($0)\"" : $0 }.joined(separator: " ") }

    /// Quotes keep a value with spaces together, as they do in a Windows shortcut.
    static func words(_ text: String) -> [String] {
        text.matches(of: /"([^"]*)"|(\S+)/).map { String($0.1 ?? $0.2 ?? "") }
    }
}
