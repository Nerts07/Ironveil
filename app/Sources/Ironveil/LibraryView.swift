import IronveilCore
import SwiftUI

/// The whole window: the chosen game with its picture, and all others on a shelf below.
struct LibraryView: View {
    @Environment(AppModel.self) private var model
    let chooseProgram: () -> Void
    @State private var options: LibraryItem?
    @State private var removing: Game?
    @State private var dropping = false
    @State private var dragging = Dragging()
    @State private var overShelf = false
    @State private var projector = Projector()
    @Environment(\.accessibilityReduceMotion) private var still
    @FocusState private var focused: Bool

    var body: some View {
        @Bindable var model = model
        ZStack {
            Color.night
            if let item = shown { Backdrop(item: item, projector: projector) }
            // Each page is in a box of its own, so that one that fades out no longer takes the clicks of the next, see `panel`.
            ZStack {
                if place == .library, let item = shown {
                    VStack(alignment: .leading, spacing: 0) {
                        TopBar(chooseProgram: chooseProgram).modifier(Arrival(step: 5, from: -26, isHere: projector.hasArrived))
                        Spacer(minLength: 0)
                        Stage(item: item, isInFront: options == nil && projector.hasArrived, isHere: projector.hasArrived, showOptions: { toggleOptions(item) })
                            .padding(.horizontal, 44)
                        VStack(spacing: 0) {
                            if model.showsTabs {
                                TabBar().padding(.horizontal, 41).padding(.top, 14).modifier(Arrival(step: 4, isHere: projector.hasArrived))
                            }
                            ShelfRow(isHere: projector.hasArrived, chooseProgram: chooseProgram, showOptions: { options = $0 }, remove: { removing = $0 })
                                .padding(.top, model.showsTabs ? -2 : 14)
                        }
                        .onHover { overShelf = $0 }
                    }
                    .accessibilityHidden(options != nil)
                    .transition(.opacity)
                }
            }
            .allowsHitTesting(place == .library)
            ZStack {
                if place == .allGames {
                    AllGames(close: close, showOptions: { options = $0 }, remove: { removing = $0 }).transition(.opacity)
                }
            }
            .allowsHitTesting(place == .allGames)
            ZStack {
                if place == .controller { ControllerPage(close: close).transition(.opacity.combined(with: .scale(scale: 1.02))) }
            }
            .allowsHitTesting(place == .controller)
            if place == .welcome {
                WelcomeView(chooseProgram: chooseProgram).opacity(projector.hasArrived ? 1 : 0).animation(.easeOut(duration: 0.8), value: projector.hasArrived)
            }
            panel
            if !projector.hasArrived { IntroSkip(projector: projector) }
            update
            notice
            HeldBox()
            if dropping { DropHint() }
        }
        .coordinateSpace(Dragging.space)
        .background(HoldsWindow(holds: overShelf || model.showsAll || dragging.item != nil))
        .environment(dragging)
        .ignoresSafeArea()
        .preferredColorScheme(.dark)
        .tint(.ember)
        .focusable()
        .focused($focused)
        .focusEffectDisabled()
        .onAppear { focused = true }
        .onKeyPress(phases: .down) { _ in
            guard !projector.hasArrived else { return .ignored }
            projector.skip()
            return .handled
        }
        .onChange(of: still || model.isPlaying || !model.motion.background, initial: true) { _, calm in projector.isCalm = calm }
        .onChange(of: model.motion.transitions, initial: true) { _, shows in projector.fades = shows }
        .task {
            if model.request != nil || model.problem != nil { projector.skip() }
            await projector.open(withIntro: model.motion.intro && !still && !model.isPlaying, isEmpty: shown == nil)
        }
        .onChange(of: model.showsAll) { _, shows in projector.focusGoal = shows ? 1 : 0 }
        .onKeyPress(.leftArrow) { move(-1) }
        .onKeyPress(.rightArrow) { move(1) }
        .onKeyPress(.escape) {
            guard options != nil || model.showsController || model.showsAll else { return .ignored }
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
        .animation(.smooth(duration: 0.25), value: model.showsAll)
        .sheet(item: $model.request) { RequestView(request: $0) }
        .sheet(item: $model.choice) { ChoiceView(choice: $0) }
        .sheet(isPresented: $model.asksForSteam) { AddSteamView() }
        .sheet(isPresented: $model.asksForEpic) { AddEpicView() }
        .sheet(item: $model.foundGames) { FoundGamesView(found: $0) }
        // Here, above everything, so that it also holds for what the parts of the window ask for themselves.
        .transaction { change in
            guard !model.motion.transitions else { return }
            change.animation = nil
            change.disablesAnimations = true
        }
        .sheet(isPresented: $model.showsSettings) { SettingsView() }
        .sheet(isPresented: $model.showsDiskSpace) { StorageView() }
        .sheet(item: $model.needsRestart) { RestartView(game: $0) }
        .sheet(item: $model.problem) { ProblemView(problem: $0) }
        .sheet(item: $removing) { game in
            RemoveView(game: game) { close() }
        }
    }

    private enum Place { case library, allGames, controller, welcome }

    private var place: Place {
        if shown != nil, model.showsAll { return .allGames }
        if model.showsController { return .controller }
        return shown == nil ? .welcome : .library
    }

    /// The game in the window. Nil before there is one, or while Windows games still need their download.
    private var shown: LibraryItem? {
        model.setup == .ready || model.games.contains { !$0.kind.usesWine } ? model.selected : nil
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
        // What fades out still catches clicks until SwiftUI takes it away, which can be much later than it looks.
        .allowsHitTesting(options != nil)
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
        .allowsHitTesting(model.newVersion != nil && (model.updating != nil || !model.hidesUpdate))
    }

    @ViewBuilder private var notice: some View {
        ZStack {
            if let notice = model.notice { NoticeView(notice: notice).transition(.opacity.combined(with: .offset(y: -12))) }
        }
        .padding(.top, 60)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        .animation(.smooth(duration: 0.3), value: model.notice?.id)
        .allowsHitTesting(model.notice != nil)
    }

    private func toggleOptions(_ item: LibraryItem) { options = options == nil ? item : nil }

    private func close() {
        options = nil
        model.showsController = false
        model.showsAll = false
        focused = true
    }

    private func move(_ step: Int) -> KeyPress.Result {
        guard options == nil, !model.showsController, !model.showsAll, model.renaming == nil else { return .ignored }
        model.select(next: step)
        return .handled
    }
}

/// The picture of the game. The projector shows it, with another effect every time, and moves it a little with the mouse.
private struct Backdrop: View {
    @Environment(AppModel.self) private var model
    let item: LibraryItem
    let projector: Projector

    /// Artwork, or a picture of our own.
    private enum Source: Equatable {
        case artwork, drawn(Scenery.Look)
    }

    /// Nil until it is known whether a game has artwork.
    private var source: Source? {
        if item.isSteamItself { return .drawn(Scenery.steam) }
        guard let art = model.art[item.id] else { return nil }
        return art.hero != nil ? .artwork : model.looks[item.id].map(Source.drawn)
    }

    private struct Key: Equatable {
        let id: String, source: Source?
    }

    var body: some View {
        GeometryReader { space in
            Projection(projector: projector).allowsHitTesting(false)
            Color.clear.contentShape(.rect).onContinuousHover { phase in
                // Nothing moves while a game runs, which needs the power more.
                guard !projector.isCalm, case .active(let place) = phase else { return }
                projector.mouseGoal = [Float(place.x / space.size.width - 0.5) * 0.018, Float(place.y / space.size.height - 0.5) * 0.017]
            }
        }
        .task(id: Key(id: item.id, source: source)) {
            let reel: Projector.Reel?
            switch source {
            case nil: return
            case .artwork:
                guard let hero = model.art[item.id]?.hero else { return }
                let picture = Picture(image: hero)
                reel = await projector.reel(item.id, kind: 1) { picture.image }
            case .drawn(let look):
                reel = await projector.reel("\(look)", kind: item.isSteamItself ? 2 : 0) { Scenery.shared?.picture(of: look, width: 2240, height: 1400) }
            }
            if let reel, !Task.isCancelled { projector.show(reel) }
        }
        .accessibilityHidden(true)
    }

    private struct Picture: @unchecked Sendable { let image: CGImage }  // never changes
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
            Button { model.showsSettings = true } label: { Label("Settings", systemImage: "gearshape") }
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
            Button("Open Epic Games") { model.openEpic() }
            Button("Find Mac Games") { model.findMacGames() }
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
    let isHere: Bool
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
            .modifier(Arrival(step: 0, isHere: isHere))
            Text(line).font(.system(size: 13, weight: .medium)).foregroundStyle(.white.opacity(0.72))
                .modifier(Arrival(step: 1, isHere: isHere))
            HStack(spacing: 12) {
                PlayButton(item: item, isInFront: isInFront)
                Button(action: showOptions) { Label("Options", systemImage: "slider.horizontal.3") }
                    .buttonStyle(QuietButton(large: true))
                    .keyboardShortcut("i")
            }
            .modifier(Arrival(step: 2, isHere: isHere))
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
            if let picture = model.picture(of: item) {
                WaysToPlay(item: item, picture: picture, isInFront: isInFront)
            } else {
                Button { model.play(item) } label: { Label(item.store.map { "Open \($0)" } ?? "Play", systemImage: "play.fill") }
                    .buttonStyle(EmberButton(large: true))
                    .keyboardShortcut(isInFront ? .defaultAction : nil)
            }
        case .needsSetup:
            SetupButton()
        case .waiting(let text, let share):
            HStack(spacing: 10) {
                Busy(text: text, share: share)
                stop
            }
        case .closing:
            Busy(text: "Closing", share: nil)
        case .running:
            HStack(spacing: 10) {
                HStack(spacing: 9) {
                    Circle().fill(.green).frame(width: 8, height: 8)
                    Text(item.store.map { "\($0) is open" } ?? "Playing").font(.system(size: 16, weight: .bold))
                }
                .padding(.horizontal, 24).frame(height: 54)
                .background(.white.opacity(0.12), in: .rect(cornerRadius: 15))
                stop
            }
        }
    }

    private var stop: some View {
        Button { model.stop(item) } label: { Label("Stop", systemImage: "stop.fill") }.buttonStyle(QuietButton(large: true))
            .keyboardShortcut(isInFront ? KeyboardShortcut(".") : nil)
            .help(item.store.map { "Closes \($0) and its games. Unsaved progress is lost." } ?? "Closes the game. Unsaved progress is lost.")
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

/// The games side by side, like boxes on a shelf.
private struct ShelfRow: View {
    @Environment(AppModel.self) private var model
    @Environment(Dragging.self) private var dragging
    let isHere: Bool
    let chooseProgram: () -> Void
    let showOptions: (LibraryItem) -> Void
    let remove: (Game) -> Void

    var body: some View {
        let items = model.items, shown = dragging.shown(items)
        ScrollViewReader { reader in
            ScrollView(.horizontal) {
                HStack(alignment: .bottom, spacing: 14) {
                    ForEach(Array(shown.enumerated()), id: \.element.id) { index, item in
                        GameBox(
                            item: item, isSelected: item.id == model.selected?.id, items: items, open: { model.selection = item.id },
                            showOptions: { item in
                                model.selection = item.id
                                showOptions(item)
                            }, remove: remove
                        )
                        .modifier(Wave(index: index + 3, isHere: isHere))
                        .id(item.id)
                        .transition(.scale(scale: 0.8).combined(with: .opacity))
                    }
                    if items.isEmpty { EmptyTab(tab: model.tab) }
                    if model.tab == .all {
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
                        .modifier(Wave(index: shown.count + 3, isHere: isHere))
                    }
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
            .modifier(EdgeScroll(items: shown, axis: .horizontal, step: 1) { reader.scrollTo($0, anchor: $1) })
            .onChange(of: model.selected?.id) { _, id in
                withAnimation(.smooth(duration: 0.35)) { reader.scrollTo(id) }
            }
            .task {
                try? await Task.sleep(for: .milliseconds(50))  // the shelf has no size before
                reader.scrollTo(model.selected?.id)
            }
        }
        .animation(.smooth(duration: 0.3), value: shown.map(\.id))
    }
}

/// The box of a game. One without a picture gets its icon, or just its name on iron.
struct Cover: View {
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
            if model.shelf.favorites.contains(item.id) {
                Image(systemName: "star.fill").font(.system(size: 10, weight: .bold)).foregroundStyle(Color.ember)
                    .padding(5).background(.black.opacity(0.65), in: .circle)
                    .padding(6).frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
            }
            if case .game(let game) = item, !game.kind.usesWine {
                Text("Mac").font(.system(size: 10, weight: .bold)).foregroundStyle(.white)
                    .padding(.horizontal, 7).padding(.vertical, 3).background(.black.opacity(0.65), in: .capsule)
                    .padding(7).frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topTrailing)
            }
            if state != .ready && state != .needsSetup {
                Text(state == .closing ? "Closing" : !state.isRunning ? "Starting" : item.store != nil ? "Open" : "Playing").font(.system(size: 10, weight: .bold)).foregroundStyle(.black)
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
    var isRunning: Bool { self == .running }
    /// Whether there is something to stop.
    var isActive: Bool { if case .waiting = self { true } else { isRunning } }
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
