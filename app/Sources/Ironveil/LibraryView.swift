import IronveilCore
import SwiftUI

/// The whole window: the chosen game with its picture, and all others on a shelf below.
struct LibraryView: View {
    @Environment(AppModel.self) private var model
    let chooseProgram: () -> Void
    @State private var options: LibraryItem?
    @State private var removing: Game?
    @State private var dropping = false
    @FocusState private var focused: Bool

    var body: some View {
        @Bindable var model = model
        ZStack {
            Color.night
            if model.showsController {
                ControllerPage(close: close).transition(.opacity.combined(with: .scale(scale: 1.02)))
            } else if let item = model.selected, model.setup == .ready || model.games.contains(where: { $0.kind == .oldMac }) {
                Backdrop(item: item)
                VStack(alignment: .leading, spacing: 0) {
                    TopBar(chooseProgram: chooseProgram)
                    Spacer(minLength: 0)
                    Stage(item: item, isInFront: options == nil, showOptions: { toggleOptions(item) })
                        .padding(.horizontal, 44)
                    Shelf(chooseProgram: chooseProgram, showOptions: { options = $0 }, remove: { removing = $0 })
                        .padding(.top, 14)
                }
                .accessibilityHidden(options != nil)
                panel
            } else {
                WelcomeView(chooseProgram: chooseProgram)
            }
            update
            if dropping { DropHint() }
        }
        .ignoresSafeArea()
        .preferredColorScheme(.dark)
        .tint(.ember)
        .focusable()
        .focused($focused)
        .focusEffectDisabled()
        .onAppear { focused = true }
        .onKeyPress(.leftArrow) { move(-1) }
        .onKeyPress(.rightArrow) { move(1) }
        .onKeyPress(.escape) {
            guard options != nil || model.showsController else { return .ignored }
            close()
            return .handled
        }
        .dropDestination(for: URL.self) { urls, _ in
            guard let program = urls.first(where: AppModel.canOpen) else { return false }
            model.open(program)
            return true
        } isTargeted: { dropping = $0 }
        .animation(.easeOut(duration: 0.15), value: dropping)
        .animation(.smooth(duration: 0.3), value: model.showsController)
        .sheet(item: $model.request) { RequestView(request: $0) }
        .sheet(item: $model.choice) { ChoiceView(choice: $0) }
        .sheet(isPresented: $model.asksForSteam) { AddSteamView() }
        .sheet(item: $model.steamGames) { ClassicGamesView(found: $0) }
        .sheet(isPresented: $model.showsDiskSpace) { StorageView() }
        .sheet(item: $model.needsRestart) { RestartView(game: $0) }
        .sheet(item: $model.problem) { ProblemView(problem: $0) }
        .sheet(item: $removing) { game in
            RemoveView(game: game) { close() }
        }
    }

    @ViewBuilder private var panel: some View {
        ZStack(alignment: .trailing) {
            if let options {
                Color.black.opacity(0.35).contentShape(.rect).onTapGesture { close() }.transition(.opacity)
                OptionsPanel(item: options, close: close) { removing = $0 }
                    .id(options.id)
                    .transition(.move(edge: .trailing))
            }
        }
        .animation(.smooth(duration: 0.32), value: options?.id)
    }

    /// Below the buttons at the top. It makes room for the options and the controller, unless it is already at work.
    @ViewBuilder private var update: some View {
        ZStack {
            if let release = model.newVersion, model.updating != nil || (!model.hidesUpdate && options == nil && !model.showsController) {
                UpdateNotice(release: release).transition(.opacity.combined(with: .offset(y: -10)))
            }
        }
        .padding(.top, 56).padding(.trailing, 20)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topTrailing)
        .animation(.smooth(duration: 0.3), value: model.newVersion)
        .animation(.smooth(duration: 0.3), value: model.hidesUpdate)
    }

    private func toggleOptions(_ item: LibraryItem) { options = options == nil ? item : nil }

    private func close() {
        options = nil
        model.showsController = false
        focused = true
    }

    private func move(_ step: Int) -> KeyPress.Result {
        guard options == nil, !model.showsController else { return .ignored }
        model.select(next: step)
        return .handled
    }
}

/// The picture of the game. It fades into the dark where text and shelf are, and moves a little with the mouse.
private struct Backdrop: View {
    @Environment(AppModel.self) private var model
    @Environment(\.accessibilityReduceMotion) private var still
    let item: LibraryItem
    @State private var mouse = CGSize.zero

    var body: some View {
        GeometryReader { space in
            let size = space.size, hero = model.art[item.id]?.hero
            ZStack(alignment: .top) {
                if let hero {
                    // The same picture again, soft and dark, so that the lower part has its colours.
                    Image(decorative: hero, scale: 1).resizable().scaledToFill().frame(width: size.width, height: size.height)
                        .blur(radius: 70).opacity(0.42).clipped()
                    Image(decorative: hero, scale: 1).resizable().scaledToFill()
                        .frame(width: size.width + 24, height: size.height * 0.74 + 16)
                        .offset(mouse)
                        .frame(width: size.width, height: size.height * 0.74).clipped()
                        .mask(LinearGradient(stops: [.init(color: .black, location: 0.5), .init(color: .clear, location: 1)], startPoint: .top, endPoint: .bottom))
                } else {
                    Vista(look: model.looks[item.id] ?? Scenery.first)
                        .frame(width: size.width + 24, height: size.height + 16).offset(mouse).frame(width: size.width, height: size.height).clipped()
                }
                LinearGradient(colors: [.night.opacity(0.78), .clear], startPoint: .leading, endPoint: UnitPoint(x: 0.62, y: 0.4))
                LinearGradient(stops: [.init(color: .clear, location: 0.35), .init(color: .night.opacity(0.88), location: 1)], startPoint: .top, endPoint: .bottom)
                LinearGradient(colors: [.night.opacity(0.55), .clear], startPoint: .top, endPoint: UnitPoint(x: 0.5, y: 0.16))
            }
            .id(item.id + (hero == nil ? "\(model.looks[item.id].hashValue)" : "+"))
            .transition(.opacity)
            .animation(.easeInOut(duration: 0.45), value: item.id)
            .animation(.easeInOut(duration: 0.45), value: model.looks[item.id])
            .onContinuousHover { phase in
                // Nothing moves while a game runs, which needs the power more.
                guard !still, model.running.isEmpty, case .active(let place) = phase else { return }
                withAnimation(.smooth(duration: 0.7)) {
                    mouse = CGSize(width: (0.5 - place.x / size.width) * 20, height: (0.5 - place.y / size.height) * 12)
                }
            }
        }
        .animation(.easeInOut(duration: 0.45), value: item.id)
        .accessibilityHidden(true)
    }
}

private struct TopBar: View {
    @Environment(AppModel.self) private var model
    let chooseProgram: () -> Void

    var body: some View {
        HStack(spacing: 10) {
            Text("IRONVEIL").font(.title(12)).tracking(3).foregroundStyle(.white.opacity(0.7))
                .accessibilityAddTraits(.isHeader)
            Spacer()
            if model.newVersion != nil, model.hidesUpdate {
                Button { model.hidesUpdate = false } label: { Label("Update", systemImage: "arrow.down.circle") }
                    .buttonStyle(QuietButton())
            }
            Button { model.showsController = true } label: { Label("Controller", systemImage: "gamecontroller") }
                .buttonStyle(QuietButton())
            Button { model.showsDiskSpace = true } label: { Label("Storage", systemImage: "internaldrive") }
                .buttonStyle(QuietButton())
            AddMenu(chooseProgram: chooseProgram) { Label("Add game", systemImage: "plus") }
                .buttonStyle(QuietButton())
        }
        .padding(.leading, 88)  // beside the window's own buttons
        .padding(.trailing, 20)
        .padding(.top, 9)
    }
}

/// The ways to get a game into the library.
struct AddMenu<Content: View>: View {
    @Environment(AppModel.self) private var model
    let chooseProgram: () -> Void
    @ViewBuilder let label: Content

    var body: some View {
        Menu {
            Button("Choose a File…", action: chooseProgram)
            Button("Open Steam") { model.openSteam() }
            Button("Find 32-bit Mac Games") { model.findClassicGames() }
        } label: {
            label
        }
        .menuStyle(.button)
        .menuIndicator(.hidden)
        .fixedSize()
    }
}

/// Name, Play and Options of the chosen game.
private struct Stage: View {
    @Environment(AppModel.self) private var model
    let item: LibraryItem
    /// Return must not start the game while the player types in the options.
    let isInFront: Bool
    let showOptions: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 18) {
            Group {
                if let logo = model.art[item.id]?.logo {
                    Image(decorative: logo, scale: 2).resizable().scaledToFit()
                        .frame(maxWidth: 360, maxHeight: 120, alignment: .bottomLeading)
                        .shadow(color: .black.opacity(0.55), radius: 14, y: 4)
                } else {
                    Text(item.name).font(.title(46)).lineLimit(2).minimumScaleFactor(0.5)
                        .shadow(color: .black.opacity(0.5), radius: 12, y: 3)
                        .frame(maxWidth: 640, alignment: .leading)
                }
            }
            .accessibilityElement().accessibilityLabel(item.name).accessibilityAddTraits(.isHeader)
            Text(line).font(.system(size: 13, weight: .medium)).foregroundStyle(.white.opacity(0.72))
            HStack(spacing: 12) {
                PlayButton(item: item, isInFront: isInFront)
                Button(action: showOptions) { Label("Options", systemImage: "slider.horizontal.3") }
                    .buttonStyle(QuietButton(large: true))
                    .keyboardShortcut("i")
            }
        }
        .id(item.id)
        .transition(.asymmetric(insertion: .opacity.combined(with: .offset(y: 10)), removal: .opacity))
        .animation(.smooth(duration: 0.4), value: item.id)
    }

    private var line: String {
        guard let played = item.lastPlayed else { return item.origin }
        let recent = Date.now.timeIntervalSince(played) < 60
        return item.origin + "  ·  Played " + (recent ? "just now" : played.formatted(.relative(presentation: .named)))
    }
}

/// Says what happens now, and fills up while something downloads.
private struct PlayButton: View {
    @Environment(AppModel.self) private var model
    let item: LibraryItem
    let isInFront: Bool

    var body: some View {
        switch model.state(of: item) {
        case .ready:
            Button { model.play(item) } label: { Label(item.isSteamItself ? "Open Steam" : "Play", systemImage: "play.fill") }
                .buttonStyle(EmberButton(large: true))
                .keyboardShortcut(isInFront ? .defaultAction : nil)
        case .needsSetup:
            SetupButton()
        case .waiting(let text, let share):
            HStack(spacing: 10) {
                Busy(text: text, share: share)
                if case .game(let game) = item { stop(game) }
            }
        case .running(let canStop):
            HStack(spacing: 10) {
                HStack(spacing: 9) {
                    Circle().fill(.green).frame(width: 8, height: 8)
                    Text(item.isSteamItself ? "Steam is open" : "Playing").font(.system(size: 16, weight: .bold))
                }
                .padding(.horizontal, 24).frame(height: 54)
                .background(.white.opacity(0.12), in: .rect(cornerRadius: 15))
                if canStop, case .game(let game) = item { stop(game) }
            }
        }
    }

    private func stop(_ game: Game) -> some View {
        Button("Stop") { model.stop(game) }.buttonStyle(QuietButton(large: true))
            .help(game.kind == .steam ? "Closes Steam and its games. Unsaved progress is lost." : "Closes the game. Unsaved progress is lost.")
    }
}

/// A button that has turned into its own progress.
struct Busy: View {
    let text: String
    let share: Double?

    var body: some View {
        HStack(spacing: 10) {
            if share == nil { ProgressView().controlSize(.small) }
            Text(share.map { "\(text)  \(Int($0 * 100))%" } ?? text).font(.system(size: 16, weight: .bold)).monospacedDigit()
        }
        .padding(.horizontal, 24)
        .frame(minWidth: 190).frame(height: 54)
        .background {
            GeometryReader { space in
                Color.white.opacity(0.12)
                Color.ember.opacity(0.85).frame(width: space.size.width * (share ?? 0))
            }
            .clipShape(.rect(cornerRadius: 15))
        }
        .animation(.linear(duration: 0.3), value: share)
        .accessibilityElement().accessibilityLabel(text).accessibilityValue(share.map { "\(Int($0 * 100)) percent" } ?? "")
    }
}

/// The one-time download for Windows games.
struct SetupButton: View {
    @Environment(AppModel.self) private var model
    var title = "Get ready to play"

    var body: some View {
        switch model.setup {
        case .needed, .ready:
            Button { model.installRuntime() } label: { Label(title, systemImage: "arrow.down") }
                .buttonStyle(EmberButton(large: true)).keyboardShortcut(.defaultAction)
        case .downloading(let share): Busy(text: "Downloading", share: share)
        case .installing: Busy(text: "Almost done", share: nil)
        }
    }
}

/// All games side by side, like boxes on a shelf.
private struct Shelf: View {
    @Environment(AppModel.self) private var model
    let chooseProgram: () -> Void
    let showOptions: (LibraryItem) -> Void
    let remove: (Game) -> Void

    var body: some View {
        ScrollViewReader { reader in
            ScrollView(.horizontal) {
                HStack(alignment: .bottom, spacing: 14) {
                    ForEach(model.items) { item in
                        cover(item).id(item.id)
                    }
                    AddMenu(chooseProgram: chooseProgram) {
                        VStack(spacing: 8) {
                            Image(systemName: "plus").font(.system(size: 22, weight: .semibold))
                            Text("Add game").font(.system(size: 12, weight: .semibold))
                        }
                        .foregroundStyle(.white.opacity(0.65))
                        .frame(width: Cover.width, height: Cover.height)
                        .background(.white.opacity(0.05), in: .rect(cornerRadius: 9))
                        .overlay(RoundedRectangle(cornerRadius: 9).strokeBorder(.white.opacity(0.22), style: StrokeStyle(lineWidth: 1.5, dash: [5, 5])))
                    }
                    .buttonStyle(.plain)
                }
                .padding(.horizontal, 44)
                .padding(.top, 26)
                .padding(.bottom, 28)
            }
            .scrollIndicators(.never)
            // Fades out at the edges, which shows that there is more.
            .mask(LinearGradient(
                stops: [.init(color: .clear, location: 0), .init(color: .black, location: 0.035), .init(color: .black, location: 0.94), .init(color: .clear, location: 1)],
                startPoint: .leading, endPoint: .trailing))
            .onChange(of: model.selected?.id) { _, id in
                withAnimation(.smooth(duration: 0.35)) { reader.scrollTo(id) }
            }
            .task {
                try? await Task.sleep(for: .milliseconds(50))  // the shelf has no size before
                reader.scrollTo(model.selected?.id)
            }
        }
        .animation(.smooth(duration: 0.35), value: model.items.map(\.id))
    }

    private func cover(_ item: LibraryItem) -> some View {
        Cover(item: item, isSelected: item.id == model.selected?.id)
            .onTapGesture(count: 2) { model.play(item) }
            .simultaneousGesture(TapGesture().onEnded { model.selection = item.id })
            .accessibilityAddTraits(.isButton)
            .accessibilityAction { model.selection = item.id }
            .contextMenu {
                Button(item.isSteamItself ? "Open Steam" : "Play") {
                    model.selection = item.id
                    model.play(item)
                }
                .disabled(model.state(of: item) != .ready)
                Button("Options…") {
                    model.selection = item.id
                    showOptions(item)
                }
                Divider()
                Button("Show in Finder") { model.showInFinder(item) }
                if model.looks[item.id] != nil, model.art[item.id]?.hero == nil {
                    Button("New Background") { Task { await model.drawBackground(for: item) } }
                }
                if case .game(let game) = item {
                    Button("Put in Applications") { model.makeShortcut(game) }
                    Divider()
                    Button("Remove…", role: .destructive) { remove(game) }.disabled(model.running.contains(game.id))
                }
            }
    }
}

/// The box of a game. One without a picture gets its icon, or just its name on iron.
private struct Cover: View {
    static let width: CGFloat = 108, height: CGFloat = 162
    @Environment(AppModel.self) private var model
    @Environment(\.accessibilityReduceMotion) private var still
    let item: LibraryItem
    let isSelected: Bool
    @State private var hovering = false

    var body: some View {
        let art = model.art[item.id], state = model.state(of: item)
        ZStack(alignment: .bottomLeading) {
            if let cover = art?.cover {
                Image(decorative: cover, scale: 1).resizable().scaledToFill()
            } else {
                blank(art)
            }
            if case .game(let game) = item, game.kind == .oldMac {
                Text("Mac").font(.system(size: 10, weight: .bold)).foregroundStyle(.white)
                    .padding(.horizontal, 7).padding(.vertical, 3).background(.black.opacity(0.65), in: .capsule)
                    .padding(7).frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topTrailing)
            }
            if state != .ready && state != .needsSetup {
                Text(!state.isRunning ? "Starting" : item.isSteamItself ? "Open" : "Playing").font(.system(size: 10, weight: .bold)).foregroundStyle(.black)
                    .padding(.horizontal, 7).padding(.vertical, 3).background(state.isRunning ? .green : Color.ember, in: .capsule).padding(7)
            }
        }
        .frame(width: Self.width, height: Self.height)
        .clipShape(.rect(cornerRadius: 9))
        .overlay(RoundedRectangle(cornerRadius: 9).strokeBorder(.white.opacity(isSelected ? 0 : 0.12)))
        .overlay {
            if isSelected { RoundedRectangle(cornerRadius: 12).strokeBorder(.white, lineWidth: 2.5).padding(-5) }
        }
        .brightness(isSelected || hovering ? 0 : -0.12)
        .scaleEffect(isSelected && !still ? 1.09 : hovering && !still ? 1.03 : 1, anchor: .bottom)
        .shadow(color: .black.opacity(isSelected ? 0.6 : 0.3), radius: isSelected ? 18 : 8, y: 6)
        .padding(.horizontal, isSelected ? 8 : 0)
        .animation(.snappy(duration: 0.28), value: isSelected)
        .animation(.snappy(duration: 0.2), value: hovering)
        .contentShape(.rect)
        .onHover { hovering = $0 }
        .accessibilityElement().accessibilityLabel(item.name).accessibilityAddTraits(isSelected ? .isSelected : [])
        .help(item.name)
    }

    @ViewBuilder private func blank(_ art: Art?) -> some View {
        if let icon = art?.icon {
            box
            Color.black.opacity(0.35)
            VStack(spacing: 14) {
                Image(decorative: icon, scale: 1).resizable().interpolation(.high).scaledToFit().frame(width: 62, height: 62)
                name.multilineTextAlignment(.center)
            }
            .padding(10).frame(maxWidth: .infinity, maxHeight: .infinity)
        } else {
            box
            LinearGradient(colors: [.clear, .black.opacity(0.85)], startPoint: UnitPoint(x: 0.5, y: 0.45), endPoint: .bottom)
            name.padding(10)
        }
    }

    private var box: some View {
        Color.night.overlay {
            if let picture = model.boxes[item.id] { Image(decorative: picture, scale: 1).resizable().scaledToFill().transition(.opacity) }
        }
    }

    private var name: some View {
        Text(item.name.replacing("_", with: " ")).font(.system(size: 12, weight: .bold)).lineLimit(4).minimumScaleFactor(0.8)
    }
}

extension AppModel.PlayState {
    var isRunning: Bool { if case .running = self { true } else { false } }
}

/// Shown while something is held over the window.
private struct DropHint: View {
    var body: some View {
        ZStack {
            Color.night.opacity(0.82)
            RoundedRectangle(cornerRadius: 22).strokeBorder(Color.ember, style: StrokeStyle(lineWidth: 3, dash: [12, 9])).padding(26)
            VStack(spacing: 16) {
                Helmet(size: 110)
                Text("Drop to add").font(.title(32))
            }
        }
        .allowsHitTesting(false)
        .transition(.opacity)
    }
}
