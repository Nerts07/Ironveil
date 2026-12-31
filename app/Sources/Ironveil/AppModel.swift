import AppKit
import IronveilCore
import MouseCore
import Observation

/// The state behind the window. Everything here runs on the main thread. Slow work happens in the core library.
@MainActor @Observable
final class AppModel {
    enum Setup: Equatable {
        case ready
        case needed
        case downloading(Double)
        case installing
    }

    struct Problem: Identifiable {
        let id = UUID()
        let title: String
        let message: String
        var log: URL?
        /// What may help, as a button.
        var fix: Fix?
        /// The picture above it, one of Apple's symbols.
        var sign = "exclamationmark"
    }

    struct Fix {
        let title: String
        let action: @MainActor () -> Void
    }

    /// A game the player opened for the first time and has not yet agreed to run.
    struct Request: Identifiable {
        let game: Game
        let icon: Data?
        var id: UUID { game.id }
    }

    /// New programs that a setup program left behind.
    struct Choice: Identifiable {
        let game: Game
        let programs: [URL]
        var id: UUID { game.id }
    }

    /// The Mac games that are installed already, while their list is open.
    struct FoundGames: Identifiable {
        let id = UUID()
        let games: [MacGames.Found]
    }

    private(set) var games: [Game] = []
    private(set) var running: Set<UUID> = []
    /// The download for Windows games, with the Wine that new games get.
    private(set) var setup = Setup.needed
    /// What a game waits for before it starts. The share goes from 0 to 1, and is nil when nobody knows it.
    struct Wait {
        let text: String
        var share: Double?
    }

    private(set) var waits: [UUID: Wait] = [:]
    var problem: Problem?
    var request: Request?
    var choice: Choice?
    var foundGames: FoundGames?
    /// The games that Steam has installed. They stand in the library beside Steam.
    private(set) var steamLibrary: [SteamGame] = []
    /// The pictures of each item, by its id.
    private(set) var art: [String: Art] = [:]
    @ObservationIgnored private var artSources: [String: String] = [:]
    /// Which background belongs to each item without artwork, by its id.
    private(set) var looks: [String: Scenery.Look] = UserDefaults.standard.data(forKey: "looks")
        .flatMap { try? JSONDecoder().decode([String: Scenery.Look].self, from: $0) } ?? [:] {
        didSet { UserDefaults.standard.set(try? JSONEncoder().encode(looks), forKey: "looks") }
    }
    /// The small pictures for the shelf.
    private(set) var boxes: [String: CGImage] = [:]
    /// The player's order, folders, favorites and hidden games. Change it with `organize`.
    private(set) var shelf: Shelf
    var tab = Tab.all
    var notice: Notice?
    /// The folder whose name is being typed.
    var renaming: UUID?
    /// Whether the page with all games is open.
    var showsAll = false {
        didSet { if showsAll { search = "" } }
    }
    /// What the player looks for there.
    var search = ""
    /// The id of the item that fills the window.
    var selection = UserDefaults.standard.string(forKey: "selection") {
        didSet { UserDefaults.standard.set(selection, forKey: "selection") }
    }
    /// Steam's numbers of the games that run, and of those that the player has just started.
    private(set) var runningInSteam: Set<String> = []
    private(set) var startingInSteam: Set<String> = []
    /// Those that the player is stopping, and those whose end needs no explanation.
    private(set) var stoppingInSteam: Set<String> = []
    @ObservationIgnored private var stoppedInSteam: Set<String> = []
    /// The game that Steam was started for.
    @ObservationIgnored private var reasonForSteam: String?
    /// A game in Steam that wants another Wine or picture than Steam runs with.
    var needsRestart: SteamGame?
    /// Whether the window about disk space is open, and whether it removes something right now.
    var showsDiskSpace = false
    var showsController = Pads.sample != nil
    /// Whether the settings are open, and what they say about motion.
    var showsSettings = false
    var motion = Motion.saved { didSet { motion.save() } }
    /// Whether the mouse behaves in games as on Windows. The games read this, too, see tools/game_keys.mm.
    var windowsMouse = UserDefaults.standard.object(forKey: "windowsMouse") as? Bool ?? true {
        didSet { UserDefaults.standard.set(windowsMouse, forKey: "windowsMouse") }
    }
    /// How soon a longer swipe on the trackpad goes on in a game: 0 is slow and 2 fast. Only with `windowsMouse`.
    var trackpadPace = UserDefaults.standard.object(forKey: "trackpadPace") as? Int ?? 1 {
        didSet { UserDefaults.standard.set(trackpadPace, forKey: "trackpadPace") }
    }
    var invertsTrackpad = UserDefaults.standard.bool(forKey: "invertsTrackpad") {
        didSet { UserDefaults.standard.set(invertsTrackpad, forKey: "invertsTrackpad") }
    }
    /// How far the download of Ironveil Mouse is, and what went wrong with it.
    private(set) var mouseDownload: Double?
    private(set) var mouseProblem: String?
    /// Where Ironveil Mouse is on this Mac.
    private(set) var mouseApp: URL?
    private(set) var isCleaning = false
    /// The questions before Steam for Windows and the Epic Games launcher are added.
    var asksForSteam = false
    var asksForEpic = false
    /// A newer Ironveil, and how far its installation is, once the player wants it.
    private(set) var newVersion: Release?
    private(set) var updating: RuntimeManager.Progress?
    /// The player wants to decide later. A button at the top stays.
    var hidesUpdate = false

    /// Called when the last game has ended.
    @ObservationIgnored var onIdle: () -> Void = {}
    /// Called when the programs of a Mac game have changed.
    @ObservationIgnored var onPrograms: () -> Void = {}
    @ObservationIgnored private var macPrograms: [UUID: Set<pid_t>] = [:]
    /// Called when a game in Steam has ended by itself, while Steam still runs.
    @ObservationIgnored var onProblem: () -> Void = {}

    @ObservationIgnored let paths: AppPaths
    @ObservationIgnored private let store: LibraryStore
    @ObservationIgnored private let shelfStore: ShelfStore
    @ObservationIgnored private let prefixes: PrefixManager
    @ObservationIgnored private let shortcuts: ShortcutBuilder
    @ObservationIgnored private var managers: [Wine: RuntimeManager] = [:]
    /// Those that started the games which run now. A game may get another Wine in its settings meanwhile.
    @ObservationIgnored private var runners: [UUID: any Runner] = [:]
    /// What the Steam that runs now was started with. Its games cannot have another one.
    @ObservationIgnored private var pictureOfSteam: PictureSize?
    @ObservationIgnored private var oldMac: OldMacRuntime?
    @ObservationIgnored private var otherWine: Task<Void, Error>?
    @ObservationIgnored private var stopped: Set<UUID> = []
    @ObservationIgnored private var tasks: [UUID: Task<Void, Never>] = [:]
    @ObservationIgnored private let updater: Updater?
    @ObservationIgnored private var lastLookForUpdate = Date.distantPast

    init(paths: AppPaths = .standard(), shortcuts: ShortcutBuilder = ShortcutBuilder()) {
        self.paths = paths
        self.shortcuts = shortcuts
        store = LibraryStore(url: paths.library)
        shelfStore = ShelfStore(paths: paths)
        shelf = shelfStore.load()
        prefixes = PrefixManager(paths: paths)
        updater = Updater(paths: paths)
        do {
            games = try store.load()
            refreshSteamGames()
            loadArt()
            for wine in Wine.allCases { managers[wine] = RuntimeManager(paths: paths, manifest: try .bundled(for: wine)) }
            oldMac = OldMacRuntime(paths: paths, part: try OldMacRuntime.bundledPart())
            if let runtime = managers[usualWine]?.installed {
                // Everything is downloaded, but an earlier setup may have been interrupted before its last step.
                if prefixes.hasTemplate(for: runtime) { setup = .ready } else { installRuntime() }
            }
        } catch {
            report("Something is wrong with Ironveil", error)
        }
    }

    // MARK: Setup

    /// The Wine for new games.
    let usualWine = Wine.native.usable

    func installRuntime() {
        guard setup == .needed, updating == nil, let manager = managers[usualWine] else { return }
        setup = manager.installed == nil ? .downloading(0) : .installing
        Task {
            do {
                let runtime = try await manager.install { progress in
                    Task { @MainActor in self.show(progress) }
                }
                setup = .installing
                try await prefixes.prepareTemplate(for: runtime)
                setup = .ready
            } catch {
                setup = .needed
                report("That did not work", error)
            }
        }
    }

    private func show(_ progress: RuntimeManager.Progress) {
        // Reports arrive late and out of order, so never move backwards.
        switch (setup, progress) {
        case (.downloading(let old), .downloading(let new)): setup = .downloading(max(old, new))
        case (.downloading, .installing): setup = .installing
        default: break
        }
    }

    // MARK: Opening and playing

    /// Whether Ironveil opens this kind of file.
    static func canOpen(_ url: URL) -> Bool { ["exe", "app", "sh"].contains(url.pathExtension.lowercased()) }

    /// Opens an .exe, an old Mac app or its start script from Finder, the Open panel or a drop.
    func open(_ url: URL) {
        // Compared as text, because a Mac app is a folder, whose URL may end with a slash.
        if let known = games.first(where: { $0.executable.path == url.standardizedFileURL.path }) { return play(known) }
        do {
            let (game, icon) = try Game.open(url)
            // Today's apps may keep their icon in a form that only macOS reads.
            request = Request(game: game, icon: icon ?? (game.kind == .mac ? NSWorkspace.shared.icon(forFile: url.path).tiffRepresentation : nil))
        } catch {
            report("This won't open", error)
        }
    }

    var steam: Game? { games.first { $0.kind == .steam } }
    var epic: Game? { games.first { $0.kind == .epic } }
    /// The name of a store that is open.
    var openStore: String? { [steam, epic].compactMap { $0 }.first { running.contains($0.id) }?.name }

    // MARK: The library as the player sees it

    /// Everything that can be played, also hidden games: the stores, and then the games in the order that the player chose.
    var everything: [LibraryItem] {
        let own = games.filter { !$0.kind.isStore }.map(LibraryItem.game), all = own + steamLibrary.map(LibraryItem.steam)
        let known = Dictionary(all.map { ($0.id, $0) }) { first, _ in first }
        let sorted = shelf.sorted(all.map { Shelf.Entry(id: $0.id, name: $0.name, played: $0.lastPlayed, added: $0.added) })
        return [steam, epic].compactMap { $0.map(LibraryItem.game) } + sorted.compactMap { known[$0] }
    }

    /// What stands on the shelf now, see `Tab`.
    var items: [LibraryItem] { items(in: tab) }

    /// An empty folder leaves the last game in the window.
    var selected: LibraryItem? {
        let items = items
        return items.first { $0.id == selection } ?? items.first ?? everything.first { $0.id == selection } ?? everything.first
    }

    func setShelf(_ new: Shelf) {
        shelf = new
        do { try shelfStore.save(new) } catch { report("The order of your games was not saved", error) }
    }

    func select(next step: Int) {
        let items = items
        guard let now = items.firstIndex(where: { $0.id == selected?.id }), items.indices.contains(now + step) else { return }
        selection = items[now + step].id
    }

    enum PlayState: Equatable {
        case ready
        /// The one-time download for Windows games is missing.
        case needsSetup
        case waiting(String, share: Double?)
        case running
        /// The player has stopped it, and it needs a moment.
        case closing
    }

    func state(of item: LibraryItem) -> PlayState {
        switch item {
        case .steam(let game):
            if stoppingInSteam.contains(game.id) { return .closing }
            if runningInSteam.contains(game.id) { return .running }
            if startingInSteam.contains(game.id) {
                // Steam may have to be downloaded or started first.
                if let steam, let wait = waits[steam.id] { return .waiting(wait.text, share: wait.share) }
                return .waiting("Starting", share: nil)
            }
            return steam.map(waitsForSetup) == true ? .needsSetup : .ready
        case .game(let game):
            guard running.contains(game.id) else { return waitsForSetup(game) ? .needsSetup : .ready }
            return waits[game.id].map { .waiting($0.text, share: $0.share) } ?? .running
        }
    }

    /// Whether a game runs. A store alone is none.
    var isPlaying: Bool { !runningInSteam.isEmpty || running.contains { id in id != steam?.id && id != epic?.id } }

    func stop(_ item: LibraryItem) {
        switch item {
        case .game(let game): stop(game)
        case .steam(let game): stop(game)
        }
    }

    func play(_ item: LibraryItem) {
        guard state(of: item) == .ready else { return }
        switch item {
        case .game(let game): play(game)
        case .steam(let game): play(game)
        }
    }

    /// How an item starts. Nil when there is no choice: old Mac games have none, and only a Retina display has two sizes.
    func picture(of item: LibraryItem) -> PictureSize? {
        guard PictureSize.hasChoice else { return nil }
        switch item {
        case .game(let game): return game.kind.usesWine ? game.settings.picture : nil
        case .steam(let game): return steam?.settings(for: game).picture
        }
    }

    /// Remembers how an item starts from now on. It starts only when the player presses Play.
    func setPicture(_ picture: PictureSize, of item: LibraryItem) {
        switch item {
        case .game(let game): change(game.id) { $0.settings.picture = picture }
        case .steam(let game): if let steam { change(steam.id) { $0.set(picture, for: game) } }
        }
    }

    /// Gives an item a background of its own, unlike the others in the library.
    func drawBackground(for item: LibraryItem, new: Bool = true) async {
        let here = Set(everything.map(\.id)), others = looks.filter { $0.key != item.id && here.contains($0.key) }.map(\.value)
        var look = looks[item.id] ?? .random(unlike: others, hue: art[item.id]?.hue)
        if new {
            // Never the same scene twice in a row.
            repeat { look = .random(unlike: others) } while look.scene == looks[item.id]?.scene
        }
        if item.isSteamItself { look = Scenery.steam }  // always its own
        looks[item.id] = look
        let box = await Task.detached(priority: .userInitiated) { [look] in
            Scenery.shared?.picture(of: look, width: 260, height: 390, part: Scenery.box)
        }.value
        if looks[item.id] == look { boxes[item.id] = box }  // the player may have asked for another one meanwhile
    }

    private func loadArt() {
        for item in everything {
            // Loaded again when Steam has got a picture, or a game its icon.
            let source = ArtSource(item, paths: paths), mark = source.mark
            guard artSources[item.id] != mark else { continue }
            artSources[item.id] = mark
            Task {
                let new = await Task.detached(priority: .userInitiated) { Art(source) }.value
                art[item.id] = new
                if new.hero == nil { await drawBackground(for: item, new: false) }
            }
        }
    }

    /// Starts Steam for Windows, or asks before it is added.
    func openSteam() {
        if let steam { play(steam) } else { asksForSteam = true }
    }

    /// The player agreed to add Steam. Its icon comes with it, so there is none until it is installed.
    func addSteam() {
        asksForSteam = false
        guard steam == nil else { return }
        do {
            let game = SteamRunner.game(in: paths)
            games.append(game)
            try store.save(games)
            tab = .all
            selection = LibraryItem.game(game).id
            play(game)
        } catch {
            report("Steam was not added", error)
        }
    }

    /// Opens the Epic Games launcher, or asks before it is added.
    func openEpic() {
        if let epic { play(epic) } else { asksForEpic = true }
    }

    func addEpic() {
        asksForEpic = false
        guard epic == nil else { return }
        do {
            let game = EpicRunner.game(in: paths)
            games.append(game)
            try store.save(games)
            tab = .all
            selection = LibraryItem.game(game).id
            play(game)
        } catch {
            report("Epic Games was not added", error)
        }
    }

    private func addIcon(of game: Game) {
        let icon = paths.folder(for: game.id).icon
        guard !FileManager.default.fileExists(atPath: icon.path),
              let data = try? ExeInspector.inspect(game.executable).icon
        else { return }
        try? data.write(to: icon)
        loadArt()
    }

    /// The player agreed to run a new program.
    func accept(_ request: Request) {
        self.request = nil
        let folder = paths.folder(for: request.game.id)
        do {
            try FileManager.default.createDirectory(at: folder.url, withIntermediateDirectories: true)
            try request.icon?.write(to: folder.icon)
            games.append(request.game)
            try store.save(games)
            loadArt()
            tab = .all
            selection = LibraryItem.game(request.game).id
            play(request.game)
        } catch {
            report("\(request.game.name) was not added", error)
        }
    }

    /// Starts a game by id, as a shortcut does. Only games already in the library can start this way.
    func play(id: UUID) {
        if let game = games.first(where: { $0.id == id }) {
            play(game)
        } else {
            problem = Problem(title: "Game not found", message: "It is no longer in Ironveil. Add it again to play.")
        }
    }

    /// Nil while the download that this kind of game needs is missing. Old Mac games fetch theirs by themselves.
    private func runner(for game: Game, launching: SteamGame?) -> (any Runner)? {
        switch game.kind {
        case .windows:
            guard let runtime = managers[game.settings.wine.usable]?.installed else { return nil }
            return GameRunner(paths: paths, runtime: runtime, prefixes: prefixes)
        case .mac:
            return MacRunner(paths: paths) { programs in
                Task { @MainActor in
                    guard self.running.contains(game.id) else { return }  // a late report
                    self.macPrograms[game.id] = programs
                    self.onPrograms()
                }
            }
        case .epic:
            guard let runtime = managers[game.settings.wine.usable]?.installed, let installer = try? EpicRunner.bundledInstaller() else { return nil }
            return EpicRunner(paths: paths, runtime: runtime, prefixes: prefixes, installer: installer) { stage in
                Task { @MainActor in
                    switch stage {
                    case .downloading(let value): self.wait(game, Wait(text: "Downloading Epic Games", share: value))
                    case .installing: self.wait(game, Wait(text: "Installing Epic Games"))
                    case .running:
                        self.wait(game, nil)
                        self.addIcon(of: game)
                    }
                }
            }
        case .oldMac:
            return oldMac.map { runtime in
                OldMacRunner(paths: paths, runtime: runtime) { value in
                    Task { @MainActor in self.wait(game, value < 1 ? Wait(text: "Downloading", share: value) : nil) }
                }
            }
        case .steam:
            guard let runtime = managers[game.settings.wine.usable]?.installed, let parts = try? SteamRunner.Parts.bundled() else { return nil }
            return SteamRunner(paths: paths, runtime: runtime, prefixes: prefixes, parts: parts, launching: launching, stage: { stage in
                Task { @MainActor in
                    switch stage {
                    case .downloading(let value): self.wait(game, Wait(text: "Downloading Steam", share: value))
                    case .installing: self.wait(game, Wait(text: "Installing Steam"))
                    case .running:
                        self.wait(game, nil)
                        self.addIcon(of: game)
                    }
                }
            }, gameEnded: { end in
                Task { @MainActor in await self.explain(end, in: game) }
            }, gamesRunning: { games in
                Task { @MainActor in
                    guard self.running.contains(game.id) else { return }  // a late report
                    self.runningInSteam = games
                    self.startingInSteam.subtract(games)
                    self.refreshSteamGames()
                }
            })
        }
    }

    private func wait(_ game: Game, _ wait: Wait?) {
        // Reports arrive late, so one may come after the game has ended.
        guard running.contains(game.id) else { return }
        waits[game.id] = wait
    }

    /// Whether this game has to wait for the download that `setup` shows.
    private func waitsForSetup(_ game: Game) -> Bool {
        game.kind.usesWine && game.settings.wine.usable == usualWine && setup != .ready
    }

    /// The other Wine is only downloaded for the first game that wants it.
    private func installOtherWine(for game: Game) async throws {
        guard game.kind.usesWine, let manager = managers[game.settings.wine.usable], manager.installed == nil else { return }
        // A second game that wants it at the same time waits for the same download.
        if let otherWine { return try await otherWine.value }
        let task = Task { try await download(manager, for: game) }
        otherWine = task
        defer { otherWine = nil }
        try await task.value
        try Task.checkCancellation()
    }

    private func download(_ manager: RuntimeManager, for game: Game) async throws {
        _ = try await manager.install { progress in
            Task { @MainActor in
                switch progress {
                case .downloading(let value): self.wait(game, Wait(text: "Downloading", share: value))
                case .installing: self.wait(game, Wait(text: "Installing"))
                }
            }
        }
    }

    /// `launching` is a game that starts together with Steam.
    func play(_ game: Game, launching: SteamGame? = nil) {
        guard !waitsForSetup(game) else {
            problem = Problem(
                title: "One moment", message: IronveilError.runtimeMissing.localizedDescription)
            return
        }
        guard !isCleaning else {
            problem = Problem(title: "Still cleaning up", message: "Try again in a moment.")
            return
        }
        guard updating == nil else {
            problem = Problem(title: "Ironveil is updating", message: "It opens again in a moment. Then you can play.")
            return
        }
        guard running.insert(game.id).inserted else { return }
        if game.kind != .steam { change(game.id) { $0.lastPlayed = .now } } else {
            pictureOfSteam = game.settings.picture
            reasonForSteam = launching?.id
        }
        stopped.remove(game.id)
        let log = paths.folder(for: game.id).log(for: game.kind)
        tasks[game.id] = Task {
            let started = Date.now
            do {
                try await installOtherWine(for: game)
                waits[game.id] = nil
                guard let runner = runner(for: game, launching: launching) else { throw IronveilError.runtimeMissing }
                runners[game.id] = runner
                let outcome = try await runner.run(game, extraEnvironment: [:])
                await backUpSaves(of: game)
                // A setup program that the player cancels also ends with a number, so without a reason only a quick end counts.
                if !stopped.contains(game.id), !game.kind.isStore,
                   let reason = await EndReason.find(
                    status: outcome.status, started: started, ended: .now,
                    names: [game.name, game.executable.deletingPathExtension().lastPathComponent], early: 15) {
                    let wine = game.settings.wine
                    problem = Problem(
                        title: "\(game.name) closed", message: reason.message, log: log,
                        fix: reason.mayBeWine && game.kind == .windows ? otherWineFix(wine) { settings in
                            self.change(game.id) { $0.settings.wine = settings }
                        } : nil)
                }
                if !outcome.newPrograms.isEmpty {
                    choice = Choice(game: game, programs: outcome.newPrograms.sorted { $0.path < $1.path })
                }
            } catch {
                if !stopped.contains(game.id) { report("\(game.name) did not start", error) }
            }
            tasks[game.id] = nil
            runners[game.id] = nil
            waits[game.id] = nil
            running.remove(game.id)
            if macPrograms.removeValue(forKey: game.id) != nil { onPrograms() }
            if game.kind == .steam {
                runningInSteam = []
                startingInSteam = []
                stoppingInSteam = []
                stoppedInSteam = []
                refreshSteamGames()
            }
            if running.isEmpty { onIdle() }
        }
    }

    // MARK: Games in Steam

    /// Looks which games Steam has installed. Reads a few small files, and only the icons of new games take longer.
    func refreshSteamGames() {
        let found = steam.map { SteamGames.installed(in: paths.folder(for: $0.id)) } ?? []
        guard found != steamLibrary else { return loadArt() }
        steamLibrary = found
        if let steam, running.contains(steam.id) { passOnSettings(of: steam) }  // a new game needs them, too
        loadArt()
    }

    private func passOnSettings(of steam: Game) {
        do { try SteamGames.write(for: steam, in: paths) } catch { report("The settings were not saved", error) }
    }

    /// Shows that a game starts until Steam reports it. Steam may also ask the player something first, or never start it.
    private func showStart(of game: SteamGame) {
        startingInSteam.insert(game.id)
        Task {
            try? await Task.sleep(for: .seconds(90))
            startingInSteam.remove(game.id)
        }
    }

    func play(_ game: SteamGame) {
        guard let steam else { return }
        let wanted = steam.settings(for: game)
        guard running.contains(steam.id) else {
            play(steam.ready(for: game), launching: game)
            if running.contains(steam.id) { showStart(of: game) }  // not while a download is needed first
            return
        }
        guard let runner = runners[steam.id] as? SteamRunner else { return }  // still downloading
        guard runner.wine == wanted.wine.usable, !PictureSize.hasChoice || pictureOfSteam == wanted.picture else { return needsRestart = game }
        showStart(of: game)
        Task {
            do { try await runner.start(game, of: steam) } catch { report("\(game.name) did not start", error) }
        }
    }

    /// Ends one game in Steam, also one that only starts yet. Steam stays open, unless it was started for this game alone.
    private func stop(_ game: SteamGame) {
        guard let steam, running.contains(steam.id) else { return }
        guard let runner = runners[steam.id] as? SteamRunner else { return stop(steam) }  // still downloading
        guard stoppingInSteam.insert(game.id).inserted else { return }
        stoppedInSteam.insert(game.id)
        Task {
            defer {
                stoppingInSteam.remove(game.id)
                startingInSteam.remove(game.id)
            }
            do {
                // Steam may take a while until it starts the game, and then it has to be stopped as well.
                for _ in 0..<60 where running.contains(steam.id) {
                    if try await runner.stop(game, of: steam) { break }
                    if reasonForSteam == game.id, runningInSteam.isEmpty { return stop(steam) }
                    try await Task.sleep(for: .seconds(1))
                }
                // Steam's log is only read every three seconds.
                for _ in 0..<12 where runningInSteam.contains(game.id) { try await Task.sleep(for: .milliseconds(500)) }
            } catch {
                report("\(game.name) did not stop", error)
            }
        }
    }

    /// The player agreed to close Steam, so that the game gets its Wine.
    func restartSteam(for game: SteamGame) {
        needsRestart = nil
        guard let steam else { return }
        stop(steam)
        Task {
            let latest = Date.now.addingTimeInterval(60)
            while running.contains(steam.id), Date.now < latest { try? await Task.sleep(for: .milliseconds(200)) }
            if !running.contains(steam.id) { play(game) }
        }
    }

    /// Tells the player why a game in Steam ended, when it was not the player.
    private func explain(_ end: SteamGameEnd, in steam: Game) async {
        guard stoppedInSteam.remove(end.id) == nil else { return }
        guard !stopped.contains(steam.id), let game = steamLibrary.first(where: { $0.id == end.id }),
              let reason = await EndReason.find(status: end.status, started: end.started, ended: end.ended, names: [game.name]),
              !stopped.contains(steam.id)
        else { return }
        let settings = (self.steam ?? steam).settings(for: game)
        problem = Problem(
            title: "\(game.name) closed", message: reason.message, log: paths.folder(for: steam.id).wineLog,
            fix: reason.mayBeWine ? otherWineFix(settings.wine) { wine in
                self.change(steam.id) {
                    var own = settings
                    own.wine = wine
                    $0.steamGames[game.id] = own
                }
            } : nil)
        onProblem()
    }

    private func otherWineFix(_ wine: Wine, use: @escaping @MainActor (Wine) -> Void) -> Fix? {
        guard Wine.native.usable == .native else { return nil }  // this Mac has only one
        let other: Wine = wine == .native ? .rosetta : .native
        return Fix(title: other == .rosetta ? "Try the Classic Engine" : "Try the New Engine") { use(other) }
    }

    private func change(_ id: UUID, _ change: (inout Game) -> Void) {
        guard var game = games.first(where: { $0.id == id }) else { return }
        change(&game)
        update(game)
    }

    func stop(_ game: Game) {
        stopped.insert(game.id)
        tasks[game.id]?.cancel()  // for a game that still waits for its download
        guard let runner = runners[game.id] else { return }
        Task {
            do { try await runner.stop(game) } catch { report("\(game.name) did not stop", error) }
        }
    }

    /// Whether a game runs that cannot go on without Ironveil.
    var hasGamesToClose: Bool { games.contains { $0.kind != .mac && running.contains($0.id) } }

    /// Games for today's Macs stay open.
    func stopAll() async {
        for game in games where running.contains(game.id) && game.kind != .mac {
            stopped.insert(game.id)
            tasks[game.id]?.cancel()
            try? await runners[game.id]?.stop(game)
        }
        // The saves are backed up once a game has ended. One that does not end must not keep Ironveil open.
        let latest = Date.now.addingTimeInterval(10)
        while hasGamesToClose, Date.now < latest { try? await Task.sleep(for: .milliseconds(50)) }
    }

    /// Which of our games this Mac program is, or nil. The stores' own windows are none, but their games are.
    func kindOfGame(_ app: NSRunningApplication) -> FrontGame.Kind? {
        guard !running.isEmpty else { return nil }
        if macPrograms.values.contains(where: { $0.contains(app.processIdentifier) }) { return .mac }
        guard let program = app.executableURL else { return nil }
        if FnKey.isWindowsGame(program, besides: games.filter(\.kind.isStore), in: paths) { return .windows }
        return OldMacRunner.isGame(program, in: paths) ? .oldMac : nil
    }

    // MARK: Ironveil Mouse

    /// The player may have moved or removed it.
    func findMouseApp() { mouseApp = NSWorkspace.shared.urlForApplication(withBundleIdentifier: MouseApp.identifier) }

    /// Opens Ironveil Mouse, and gets it first when it is not there.
    func openMouseApp() {
        findMouseApp()
        guard mouseDownload == nil else { return }
        if let mouseApp { NSWorkspace.shared.openApplication(at: mouseApp, configuration: .init()); return }
        mouseProblem = nil
        mouseDownload = 0
        Task {
            defer { mouseDownload = nil }
            do {
                let place = try await MouseInstaller(paths: paths, identifier: MouseApp.identifier).install { share in
                    Task { @MainActor [weak self] in if let now = self?.mouseDownload { self?.mouseDownload = max(now, share) } }
                }
                mouseApp = place
                try await NSWorkspace.shared.openApplication(at: place, configuration: .init())
            } catch {
                mouseProblem = error.localizedDescription
            }
        }
    }

    // MARK: Saves

    private func backUpSaves(of game: Game) async {
        let backups = SaveBackups(paths: paths, game: game)
        do {
            _ = try await Task.detached { try backups.backUp() }.value
        } catch {
            report("No save backup this time", error)
        }
    }

    func saveBackups(of game: Game) -> [SaveBackups.Group] { SaveBackups(paths: paths, game: game).groups() }

    /// Runs on the main thread on purpose, so that the game cannot start in between. Saves are small.
    func restore(_ backup: SaveBackups.Backup, of game: Game) -> Bool {
        guard !running.contains(game.id) else { return false }
        do {
            try SaveBackups(paths: paths, game: game).restore(backup)
            return true
        } catch {
            report("The save was not restored", error)
            return false
        }
    }

    // MARK: Changing games

    func update(_ game: Game) {
        guard let index = games.firstIndex(where: { $0.id == game.id }), games[index] != game else { return }
        games[index] = game
        save()
        // The games in a running Steam get their new settings with their next start.
        guard game.kind == .steam, running.contains(game.id) else { return }
        passOnSettings(of: game)
    }

    /// Points a game at the program its setup installed.
    func use(_ program: URL, for game: Game) {
        choice = nil
        guard var changed = games.first(where: { $0.id == game.id }) else { return }
        do {
            let (installed, icon) = try Game.open(program)
            changed.name = installed.name
            changed.executable = installed.executable
            changed.sharedFolder = installed.sharedFolder
            if let icon { try icon.write(to: paths.folder(for: game.id).icon) }
            update(changed)
            loadArt()
        } catch {
            report("This won't open", error)
        }
    }

    /// Removes the game from Ironveil with its Windows drive or home folder, saves and shortcut. The game itself stays.
    func remove(_ game: Game) {
        guard !running.contains(game.id) else { return }
        do {
            try shortcuts.remove(for: game)
            let folder = paths.folder(for: game.id).url
            if FileManager.default.fileExists(atPath: folder.path) { try FileManager.default.removeItem(at: folder) }
            for cache in paths.caches(of: game) where FileManager.default.fileExists(atPath: cache.path) {
                try FileManager.default.removeItem(at: cache)
            }
            if game.kind == .oldMac, let oldMac { OldMacRunner(paths: paths, runtime: oldMac).removeSettings(of: game) }
            games.removeAll { $0.id == game.id }
            if game.kind == .steam { refreshSteamGames() }
            try store.save(games)
        } catch {
            report("\(game.name) was not removed", error)
        }
    }

    func showInFinder(_ item: LibraryItem) {
        switch item {
        case .game(let game): NSWorkspace.shared.activateFileViewerSelecting([game.executable])
        case .steam(let game): NSWorkspace.shared.activateFileViewerSelecting([game.folder])
        }
    }

    func findMacGames() {
        let known = Set(games.map(\.executable.path))
        Task {
            let found = await Task.detached { MacGames.find() }.value
            foundGames = FoundGames(games: found.filter { !known.contains($0.game.executable.path) })
        }
    }

    func makeShortcut(_ game: Game) {
        let icon = try? Data(contentsOf: paths.folder(for: game.id).icon)
        Task {
            do {
                NSWorkspace.shared.activateFileViewerSelecting([try await shortcuts.make(for: game, icon: icon)])
            } catch {
                report("That did not work", error)
            }
        }
    }

    // MARK: Controllers

    var controllers: ControllerStore { ControllerStore(paths: paths) }

    func save(_ layout: ControllerLayout) {
        do { try controllers.save(layout) } catch { report("Your buttons were not saved", error) }
    }

    /// Notes the connected controllers, so that a game can have them later.
    func learnControllers() async {
        for runtime in managers.values.compactMap(\.installed) { await controllers.learn(from: runtime) }
    }

    // MARK: Disk space

    struct DiskSpace: Sendable {
        let items: [DiskCleanup.Item]
        let games: [DiskCleanup.GameSize]
        let free: Int64?
    }

    /// A game could be using what is removed, and a download could be writing it. An update waits for the same: games use files
    /// inside the app, and the new start would end a download.
    var canClean: Bool {
        if case .downloading = setup { return false }
        return running.isEmpty && !isCleaning && setup != .installing && otherWine == nil && updating == nil
    }

    private var cleanup: DiskCleanup {
        DiskCleanup(paths: paths, games: games, runtimes: managers.mapValues(\.manifest.id), oldMac: oldMac?.folderName)
    }

    func measureDisk() async -> DiskSpace {
        let cleanup = cleanup, root = paths.root
        return await Task.detached {
            let free = try? root.resourceValues(forKeys: [.volumeAvailableCapacityForImportantUsageKey]).volumeAvailableCapacityForImportantUsage
            return DiskSpace(items: cleanup.items(), games: cleanup.sizes(), free: free)
        }.value
    }

    /// Returns whether everything went.
    func clean(_ kinds: Set<DiskCleanup.Item.Kind>) async -> Bool {
        guard canClean else { return false }
        isCleaning = true
        defer { isCleaning = false }
        let cleanup = cleanup
        do {
            try await Task.detached { try cleanup.remove(kinds) }.value
            return true
        } catch {
            report("Not everything was removed", error)
            return false
        }
    }

    // MARK: Updates of Ironveil

    /// Asks GitHub for a newer version, at most every six hours. Only when the player asked, it also says that there is none.
    func lookForUpdate(asked: Bool = false) {
        guard let updater, updating == nil, asked || Date.now.timeIntervalSince(lastLookForUpdate) > 6 * 3600 else { return }
        lastLookForUpdate = .now
        Task {
            do {
                let found = try await updater.newest()
                guard updating == nil else { return }  // the player was faster
                if asked || found?.version != newVersion?.version { hidesUpdate = false }
                newVersion = found
                if asked, found == nil {
                    problem = Problem(title: "Ironveil is up to date", message: "You have the latest version.", sign: "checkmark")
                }
            } catch {
                lastLookForUpdate = .distantPast  // probably offline, so the next time counts
                if asked { report("No answer from GitHub", error) }
            }
        }
    }

    /// Installs the new version and opens it.
    func installUpdate() {
        guard let updater, let newVersion, canClean else { return }
        updating = .downloading(0)
        Task {
            do {
                try await updater.install(newVersion) { progress in
                    Task { @MainActor in self.showUpdate(progress) }
                }
                try updater.restart()
                // A card that is still open would keep the app from quitting.
                for window in NSApp.windows { window.preventsApplicationTerminationWhenModal = false }
                NSApp.terminate(nil)
            } catch {
                updating = nil
                problem = Problem(
                    title: "Ironveil was not updated", message: error.localizedDescription,
                    fix: Fix(title: "Open Download Page") { NSWorkspace.shared.open(Release.page) })
            }
        }
    }

    private func showUpdate(_ progress: RuntimeManager.Progress) {
        // Reports arrive late and out of order, so never move backwards.
        switch (updating, progress) {
        case (.downloading(let old), .downloading(let new)): updating = .downloading(max(old, new))
        case (.downloading, .installing): updating = .installing
        default: break
        }
    }

    private func save() {
        do { try store.save(games) } catch { report("Your library was not saved", error) }
    }

    private func report(_ title: String, _ error: Error) {
        problem = Problem(title: title, message: error.localizedDescription)
    }
}
