import IronveilCore
import Observation
import SwiftUI

// How the player puts the library in order. What it means is in `Shelf`, in the core.

extension AppModel {
    /// A part of the library.
    enum Tab: Hashable {
        case all, favorites, hidden
        case folder(UUID)
    }

    /// Says what has just changed, with a way back.
    struct Notice: Identifiable {
        let id = UUID()
        let text: String
        let before: Shelf
    }

    func items(in tab: Tab) -> [LibraryItem] {
        let everything = everything
        switch tab {
        case .all: return everything.filter { !shelf.hidden.contains($0.id) }
        case .favorites: return everything.filter { shelf.favorites.contains($0.id) && !shelf.hidden.contains($0.id) }
        case .hidden: return everything.filter { shelf.hidden.contains($0.id) }
        case .folder(let id):
            let games = Set(shelf.folders.first { $0.id == id }?.games ?? [])
            return everything.filter { games.contains($0.id) && !shelf.hidden.contains($0.id) }
        }
    }

    /// Opens a part of the library, with a game of it in the window.
    func open(_ tab: Tab) {
        self.tab = tab
        let items = items
        if !items.contains(where: { $0.id == selection }), let first = items.first { selection = first.id }
    }

    /// Whether there is enough to put in order. With one or two games, tabs would only be in the way.
    var showsTabs: Bool { everything.count > 3 || !shelf.folders.isEmpty || !shelf.favorites.isEmpty || !shelf.hidden.isEmpty }

    /// Changes the order of things. With a text, the player sees it and can take it back.
    func organize(_ text: String? = nil, _ change: (inout Shelf) -> Void) {
        var new = shelf
        change(&new)
        guard new != shelf else { return }
        let before = shelf, place = items.firstIndex { $0.id == selected?.id } ?? 0
        apply(new, near: place)
        // An older notice goes in any case, because its Undo would take back this change, too.
        notice = text.map { Notice(text: $0, before: before) }
    }

    func undo(_ notice: Notice) {
        self.notice = nil
        apply(notice.before, near: 0)
    }

    private func apply(_ new: Shelf, near place: Int) {
        setShelf(new)
        switch tab {
        case .folder(let id) where !new.folders.contains { $0.id == id }: tab = .all
        case .hidden where items.isEmpty: tab = .all
        default: break
        }
        // The game in the window has left this part, so its neighbour takes the place.
        let items = items
        if !items.isEmpty, !items.contains(where: { $0.id == selection }) { selection = items[min(place, items.count - 1)].id }
    }

    // MARK: What the menus and dragging do

    /// The stores always stand first, so they cannot be moved, hidden or put away.
    func canOrganize(_ item: LibraryItem) -> Bool { item.store == nil }

    func setFavorite(_ item: LibraryItem, _ wanted: Bool) {
        organize(wanted ? "\(item.name) is a favorite now" : "\(item.name) is no longer a favorite") { $0.setFavorite(item.id, wanted) }
    }

    func setHidden(_ item: LibraryItem, _ wanted: Bool) {
        organize(wanted ? "\(item.name) is hidden" : "\(item.name) is back in your library") { $0.setHidden(item.id, wanted) }
    }

    func put(_ item: LibraryItem, into folder: Shelf.Folder?) {
        organize(folder.map { "\(item.name) is in \($0.name)" } ?? "\(item.name) is out of the folder") { $0.put(item.id, into: folder?.id) }
    }

    /// A new folder can be named at once, right where it stands.
    func addFolder(with item: LibraryItem? = nil) {
        organize { shelf in
            let id = shelf.addFolder(named: "New Folder")
            if let item { shelf.put(item.id, into: id) }
            renaming = id
        }
    }

    func drop(_ item: LibraryItem, on target: Dragging.Target) {
        switch target {
        case .all:
            if tab == .hidden { setHidden(item, false) } else if shelf.folder(of: item.id) != nil { put(item, into: nil) }
        case .favorites: setFavorite(item, true)
        case .hidden: setHidden(item, true)
        case .newFolder: addFolder(with: item)
        case .folder(let id): put(item, into: shelf.folders.first { $0.id == id })
        }
    }

    func arrange(_ order: [String]) {
        let all = everything.map(\.id)
        organize(shelf.order == .own ? nil : "Your games are in your own order now") { $0.arrange(order, within: all) }
    }
}

extension Shelf.Order {
    var name: String {
        switch self {
        case .played: "Last played"
        case .name: "Name"
        case .added: "Newest"
        case .own: "My order"
        }
    }
}

/// A box in the player's hand. Places are in the window, see `space`.
@MainActor @Observable
final class Dragging {
    enum Target: Hashable {
        case all, favorites, newFolder, hidden
        case folder(UUID)
    }

    nonisolated static var space: NamedCoordinateSpace { .named("library") }

    private(set) var item: LibraryItem?
    private(set) var place = CGPoint.zero
    /// The ids as they would be if the player let go now.
    private(set) var order: [String] = []
    private(set) var target: Target?
    @ObservationIgnored private var before: [String] = []
    @ObservationIgnored private var last: (items: [LibraryItem], canSort: Bool) = ([], false)
    /// Where the boxes and the tabs are.
    @ObservationIgnored fileprivate var boxes: [String: Spot] = [:]
    @ObservationIgnored fileprivate var tabs: [Target: Spot] = [:]

    fileprivate struct Spot {
        let frame: CGRect
        /// The view that stands there.
        let owner: UUID
    }

    func frame(of box: String) -> CGRect? { boxes[box]?.frame }

    /// The boxes make room while one is held over them.
    func shown(_ items: [LibraryItem]) -> [LibraryItem] {
        guard item != nil else { return items }
        let known = Dictionary(items.map { ($0.id, $0) }) { first, _ in first }
        return order.compactMap { known[$0] }
    }

    func move(_ item: LibraryItem, to place: CGPoint, among items: [LibraryItem], canSort: Bool) {
        if self.item == nil {
            self.item = item
            before = items.map(\.id)
            order = before
        }
        self.place = place
        last = (items, canSort)
        let target = tabs.first { $0.value.frame.insetBy(dx: -4, dy: -6).contains(place) }?.key
        if target != self.target { self.target = target }
        guard target == nil else {
            if order != before { order = before }
            return
        }
        // Only one that shows itself here can be passed. The stores stay first.
        guard canSort, let over = boxes.first(where: { $0.value.frame.contains(place) && order.contains($0.key) })?.key, over != item.id,
              items.first(where: { $0.id == over }).map({ $0.store == nil }) == true,
              let from = order.firstIndex(of: item.id), let to = order.firstIndex(of: over)
        else { return }
        let places = order.map { boxes[$0] }
        order.move(fromOffsets: [from], toOffset: to > from ? to + 1 : to)
        // The window tells the new places only later. With the old ones, the next move would change it back.
        for (id, place) in zip(order, places) { boxes[id] = place }
    }

    /// The boxes have moved under a hand that is still.
    func scrolled() {
        if let item { move(item, to: place, among: last.items, canSort: last.canSort) }
    }

    func end(in model: AppModel) {
        guard let item else { return }
        let (target, order, moved) = (target, order, order != before)
        self.item = nil
        self.target = nil
        if let target { model.drop(item, on: target) } else if moved { model.arrange(order) }
    }
}

/// Notes where something stands. When the page with all games opens, the shelf still fades out, so the same game is there
/// twice for a moment. The one that goes only forgets what it noted itself.
private struct Place<ID: Hashable>: ViewModifier {
    @Environment(Dragging.self) private var dragging
    let id: ID?
    let places: ReferenceWritableKeyPath<Dragging, [ID: Dragging.Spot]>
    @State private var frame: CGRect?
    @State private var owner = UUID()

    func body(content: Content) -> some View {
        content
            .onGeometryChange(for: CGRect.self) { $0.frame(in: Dragging.space) } action: { new in
                frame = new
                note(id)
            }
            .onChange(of: id) { old, new in
                forget(old)
                note(new)
            }
            .onDisappear { forget(id) }
    }

    private func note(_ id: ID?) {
        if let id, let frame { dragging[keyPath: places][id] = Dragging.Spot(frame: frame, owner: owner) }
    }

    private func forget(_ id: ID?) {
        if let id, dragging[keyPath: places][id]?.owner == owner { dragging[keyPath: places][id] = nil }
    }
}

// MARK: Tabs

/// The parts of the library, how it is sorted, and the way to all games. Each tab also takes a box that is dropped on it.
struct TabBar: View {
    @Environment(AppModel.self) private var model
    @Environment(Dragging.self) private var dragging
    /// On the page with all games, the button that opens it is not needed.
    var isOnPage = false

    var body: some View {
        let holds = dragging.item != nil, shelf = model.shelf
        HStack(spacing: 10) {
            ScrollView(.horizontal) {
                HStack(spacing: 6) {
                    TabChip(tab: .all, target: model.tab == .all ? nil : .all, symbol: "square.grid.2x2.fill", title: "All")
                    // Always here, or the folders would move away as soon as the player picks up a box.
                    TabChip(tab: .favorites, target: .favorites, symbol: "star.fill", title: "Favorites")
                    ForEach(shelf.folders) { folder in
                        TabChip(tab: .folder(folder.id), target: .folder(folder.id), symbol: "folder.fill", title: folder.name, folder: folder)
                    }
                    NewFolderButton()
                    if holds && model.tab != .hidden || !shelf.hidden.isEmpty && !model.items(in: .hidden).isEmpty {
                        TabChip(tab: .hidden, target: model.tab == .hidden ? nil : .hidden, symbol: "eye.slash.fill", title: holds ? "Hide" : "Hidden")
                    }
                }
                .padding(.vertical, 5).padding(.horizontal, 3)
            }
            .scrollIndicators(.never)
            Menu {
                Picker("Sort by", selection: Binding { shelf.order } set: { order in model.organize { $0.order = order } }) {
                    ForEach(Shelf.Order.allCases, id: \.self) { Text($0.name) }
                }
                .pickerStyle(.inline)
            } label: {
                Label(shelf.order.name, systemImage: "arrow.up.arrow.down")
            }
            .menuStyle(.button).buttonStyle(ChipButton()).menuIndicator(.hidden).fixedSize()
            .help("How your games are sorted").accessibilityLabel("Sort by").accessibilityValue(shelf.order.name)
            if !isOnPage {
                Button { model.showsAll = true } label: { Label("Search", systemImage: "magnifyingglass") }
                    .buttonStyle(ChipButton()).keyboardShortcut("f").help("See and search all games")
            }
        }
        .animation(.smooth(duration: 0.25), value: holds)
        .animation(.smooth(duration: 0.25), value: shelf)
    }
}

private struct TabChip: View {
    @Environment(AppModel.self) private var model
    @Environment(Dragging.self) private var dragging
    let tab: AppModel.Tab
    /// What happens to a box that is dropped here.
    let target: Dragging.Target?
    let symbol: String
    let title: String
    var folder: Shelf.Folder?
    @State private var name = ""
    @FocusState private var typing: Bool

    var body: some View {
        let isOn = model.tab == tab, items = model.items(in: tab), isTarget = target != nil && dragging.target == target
        let isRenaming = folder != nil && model.renaming == folder?.id
        HStack(spacing: 7) {
            sign(items, isOn: isOn)
            if isRenaming {
                TextField("Name", text: $name).textFieldStyle(.plain).focused($typing).frame(width: 110)
                    .onSubmit { finish() }
                    .onExitCommand { model.renaming = nil }
                    .onChange(of: typing) { _, now in if !now { finish() } }
                    .onAppear {
                        name = title
                        typing = true
                    }
            } else {
                Text(title).lineLimit(1)
                if !items.isEmpty, tab != .hidden || dragging.item == nil { Text("\(items.count)").monospacedDigit().opacity(0.55) }
            }
        }
        .font(.system(size: 12.5, weight: .semibold))
        .foregroundStyle(isOn && !isTarget ? .black : .white)
        .padding(.horizontal, 12).frame(height: 30)
        .background(isTarget ? AnyShapeStyle(Color.ember.opacity(0.55)) : isOn ? AnyShapeStyle(.white) : AnyShapeStyle(.ultraThinMaterial), in: .capsule)
        .overlay(Capsule().strokeBorder(isTarget ? Color.ember : .white.opacity(isOn ? 0 : dragging.item != nil && target != nil ? 0.45 : 0.13), lineWidth: isTarget ? 2 : 1))
        .scaleEffect(isTarget ? 1.08 : 1)
        .animation(.snappy(duration: 0.2), value: isTarget)
        .contentShape(.capsule)
        .onTapGesture(count: 2) { model.renaming = folder?.id }
        .simultaneousGesture(TapGesture().onEnded { if !isRenaming { model.open(tab) } })
        .modifier(Place(id: target, places: \.tabs))
        .contextMenu { if let folder { menu(folder) } }
        .help(folder == nil ? title : "Double-click to rename")
        .accessibilityElement(children: isRenaming ? .contain : .ignore)
        .accessibilityLabel(title).accessibilityValue("\(items.count)").accessibilityAddTraits(isOn ? [.isButton, .isSelected] : .isButton)
        .accessibilityAction { model.open(tab) }
    }

    /// A folder shows the first games in it.
    @ViewBuilder private func sign(_ items: [LibraryItem], isOn: Bool) -> some View {
        let covers = folder == nil ? [] : items.lazy.compactMap { model.art[$0.id]?.cover ?? model.boxes[$0.id] }.prefix(3)
        if covers.isEmpty {
            Image(systemName: symbol).font(.system(size: 11, weight: .bold)).opacity(isOn ? 1 : 0.8)
        } else {
            HStack(spacing: -6) {
                ForEach(Array(covers.enumerated()), id: \.offset) { index, cover in
                    Image(decorative: cover, scale: 1).resizable().scaledToFill().frame(width: 14, height: 20).clipShape(.rect(cornerRadius: 3))
                        .overlay(RoundedRectangle(cornerRadius: 3).strokeBorder(isOn ? .white : .black.opacity(0.6), lineWidth: 1))
                        .zIndex(Double(-index))
                }
            }
        }
    }

    @ViewBuilder private func menu(_ folder: Shelf.Folder) -> some View {
        let folders = model.shelf.folders
        Button("Rename") { model.renaming = folder.id }
        Button("Move Left") { model.organize { $0.move(folder.id, by: -1) } }.disabled(folders.first?.id == folder.id)
        Button("Move Right") { model.organize { $0.move(folder.id, by: 1) } }.disabled(folders.last?.id == folder.id)
        Divider()
        Button("Delete Folder") { model.organize("\(folder.name) is gone. Its games are still here.") { $0.removeFolder(folder.id) } }
    }

    private func finish() {
        guard let folder, model.renaming == folder.id else { return }
        model.renaming = nil
        model.organize { $0.rename(folder.id, to: name) }
    }
}

private struct NewFolderButton: View {
    @Environment(AppModel.self) private var model
    @Environment(Dragging.self) private var dragging

    var body: some View {
        let holds = dragging.item != nil, isTarget = dragging.target == .newFolder
        Button { model.addFolder() } label: {
            HStack(spacing: 7) {
                Image(systemName: "folder.badge.plus").font(.system(size: 12, weight: .bold))
                if holds { Text("New folder").font(.system(size: 12.5, weight: .semibold)) }
            }
            .foregroundStyle(.white.opacity(holds ? 1 : 0.7)).padding(.horizontal, 11).frame(height: 30)
            .background(isTarget ? Color.ember.opacity(0.55) : .white.opacity(0.05), in: .capsule)
            .overlay(Capsule().strokeBorder(isTarget ? Color.ember : .white.opacity(holds ? 0.45 : 0.2), style: StrokeStyle(lineWidth: isTarget ? 2 : 1, dash: [4, 3])))
            .contentShape(.capsule)
        }
        .buttonStyle(.plain)
        .scaleEffect(isTarget ? 1.08 : 1).animation(.snappy(duration: 0.2), value: isTarget)
        .modifier(Place(id: .newFolder, places: \.tabs))
        .help("New folder").accessibilityLabel("New folder")
    }
}

/// Small and round, beside the tabs.
struct ChipButton: ButtonStyle {
    @State private var hovering = false

    func makeBody(configuration: Configuration) -> some View {
        configuration.label.font(.system(size: 12.5, weight: .semibold)).foregroundStyle(.white)
            .padding(.horizontal, 12).frame(height: 30)
            .background(.ultraThinMaterial, in: .capsule)
            .overlay(Capsule().strokeBorder(.white.opacity(0.13)))
            .brightness(configuration.isPressed ? -0.1 : hovering ? 0.1 : 0)
            .onHover { hovering = $0 }
            .contentShape(.capsule)
    }
}

// MARK: Boxes

/// A box with everything that a player can do with it. The shelf and the page with all games have the same.
struct GameBox: View {
    @Environment(AppModel.self) private var model
    @Environment(Dragging.self) private var dragging
    let item: LibraryItem
    let isSelected: Bool
    /// All that stand here, for a new order. While a search is on, there is none.
    let items: [LibraryItem]
    var canSort = true
    let open: () -> Void
    let showOptions: (LibraryItem) -> Void
    let remove: (Game) -> Void

    var body: some View {
        let isHeld = dragging.item?.id == item.id
        Cover(item: item, isSelected: isSelected && !isHeld)
            .opacity(isHeld ? 0.22 : 1)
            .onTapGesture(count: 2) { model.play(item) }
            .simultaneousGesture(TapGesture().onEnded(open))
            .gesture(
                DragGesture(minimumDistance: 7, coordinateSpace: Dragging.space)
                    .onChanged { dragging.move(item, to: $0.location, among: items, canSort: canSort) }
                    .onEnded { _ in withAnimation(.smooth(duration: 0.3)) { dragging.end(in: model) } },
                isEnabled: model.canOrganize(item)
            )
            .modifier(Place(id: item.id, places: \.boxes))
            .accessibilityAddTraits(.isButton)
            .accessibilityAction(.default, open)
            .contextMenu { menu }
    }

    @ViewBuilder private var menu: some View {
        let state = model.state(of: item)
        if state.isActive {
            Button("Stop") { model.stop(item) }
        } else {
            Button(item.store.map { "Open \($0)" } ?? "Play") {
                model.selection = item.id
                model.play(item)
            }
            .disabled(state != .ready)
        }
        if let other = model.picture(of: item).map({ $0 == .sharp ? PictureSize.original : .sharp }) {
            Button("Switch to \(other.name)") { model.setPicture(other, of: item) }
        }
        Button("Options…") { showOptions(item) }
        if model.canOrganize(item) {
            Divider()
            let shelf = model.shelf, folder = shelf.folder(of: item.id)
            if shelf.favorites.contains(item.id) {
                Button("Remove from Favorites") { model.setFavorite(item, false) }
            } else {
                Button("Add to Favorites") { model.setFavorite(item, true) }
            }
            Menu("Move to Folder") {
                ForEach(shelf.folders) { other in Button(other.name) { model.put(item, into: other) }.disabled(other.id == folder?.id) }
                if !shelf.folders.isEmpty { Divider() }
                Button("New Folder") { model.addFolder(with: item) }
            }
            if let folder { Button("Take Out of \(folder.name)") { model.put(item, into: nil) } }
            if shelf.hidden.contains(item.id) {
                Button("Show Again") { model.setHidden(item, false) }
            } else {
                Button("Hide") { model.setHidden(item, true) }
            }
        }
        Divider()
        Button("Show in Finder") { model.showInFinder(item) }
        if model.looks[item.id] != nil, model.art[item.id]?.hero == nil, !item.isSteamItself {
            Button("New Background") { Task { await model.drawBackground(for: item) } }
        }
        if case .game(let game) = item {
            Button("Put in Applications") { model.makeShortcut(game) }
            Divider()
            Button("Remove…", role: .destructive) { remove(game) }.disabled(model.running.contains(game.id))
        }
    }
}

/// The box that the player holds, above everything else.
struct HeldBox: View {
    @Environment(Dragging.self) private var dragging
    @Environment(\.accessibilityReduceMotion) private var still

    var body: some View {
        ZStack {
            if let item = dragging.item {
                Cover(item: item, isSelected: false)
                    .scaleEffect(dragging.target == nil ? 1.08 : 0.42)
                    .rotationEffect(.degrees(still ? 0 : 3))
                    .offset(y: dragging.target == nil ? 0 : 52)  // below the tab, or it would cover its name
                    .shadow(color: .black.opacity(0.6), radius: 22, y: 14)
                    .animation(.snappy(duration: 0.22), value: dragging.target)
                    .position(dragging.place)
                    .transition(.opacity)
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .allowsHitTesting(false).accessibilityHidden(true)
    }
}

/// Scrolls on while a box is held at the edge.
struct EdgeScroll: ViewModifier {
    @Environment(Dragging.self) private var dragging
    let items: [LibraryItem]
    let axis: Axis
    /// How many boxes a step is.
    let step: Int
    let scroll: (_ id: String, _ anchor: UnitPoint) -> Void
    @State private var frame = CGRect.zero

    func body(content: Content) -> some View {
        content
            .onGeometryChange(for: CGRect.self) { $0.frame(in: Dragging.space) } action: { frame = $0 }
            .task(id: way) {
                guard way != 0 else { return }
                while !Task.isCancelled {
                    let seen = items.indices.filter { dragging.frame(of: items[$0].id).map { frame.insetBy(dx: -4, dy: -4).contains($0) } ?? false }
                    guard let edge = way > 0 ? seen.last : seen.first else { return }
                    let next = min(max(edge + way * step, 0), items.count - 1)
                    let end: UnitPoint = axis == .horizontal ? (way > 0 ? .trailing : .leading) : (way > 0 ? .bottom : .top)
                    withAnimation(.linear(duration: 0.28)) { scroll(items[next].id, end) }
                    try? await Task.sleep(for: .milliseconds(300))
                    if !Task.isCancelled { dragging.scrolled() }
                }
            }
    }

    /// 1 towards the end, -1 towards the beginning, 0 for not at all.
    private var way: Int {
        guard dragging.item != nil, dragging.target == nil, frame.contains(dragging.place) else { return 0 }
        let (place, low, high) = axis == .horizontal
            ? (dragging.place.x, frame.minX, frame.maxX) : (dragging.place.y, frame.minY, frame.maxY)
        return place > high - 70 ? 1 : place < low + 70 ? -1 : 0
    }
}

// MARK: Around it

/// What has just changed, and the way back.
struct NoticeView: View {
    @Environment(AppModel.self) private var model
    let notice: AppModel.Notice

    var body: some View {
        HStack(spacing: 14) {
            Text(notice.text).font(.system(size: 13, weight: .medium)).lineLimit(1)
            Button("Undo") { model.undo(notice) }
                .buttonStyle(.plain).font(.system(size: 13, weight: .bold)).foregroundStyle(Color.ember).keyboardShortcut("z")
        }
        .padding(.horizontal, 18).frame(height: 40)
        .background(.regularMaterial, in: .capsule)
        .overlay(Capsule().strokeBorder(.white.opacity(0.15)))
        .shadow(color: .black.opacity(0.4), radius: 16, y: 6)
        .task(id: notice.id) {
            AccessibilityNotification.Announcement(notice.text).post()
            try? await Task.sleep(for: .seconds(6))
            if !Task.isCancelled, model.notice?.id == notice.id { model.notice = nil }
        }
    }
}

/// An empty part of the library says how something gets into it.
struct EmptyTab: View {
    let tab: AppModel.Tab

    var body: some View {
        HStack(spacing: 14) {
            Image(systemName: tab == .favorites ? "star" : "folder").font(.system(size: 22, weight: .semibold)).foregroundStyle(Color.ember)
            VStack(alignment: .leading, spacing: 3) {
                Text("Nothing here yet").font(.system(size: 14, weight: .semibold))
                Text(tab == .favorites ? "Drag a game onto Favorites, or right-click it." : "Go to All and drag games onto this folder.")
                    .font(.system(size: 12)).foregroundStyle(.white.opacity(0.65))
            }
        }
        .padding(.horizontal, 22).frame(height: Cover.height)
        .background(.white.opacity(0.05), in: .rect(cornerRadius: 9))
        .overlay(RoundedRectangle(cornerRadius: 9).strokeBorder(.white.opacity(0.22), style: StrokeStyle(lineWidth: 1.5, dash: [5, 5])))
    }
}

/// The window moves when its background is dragged. Not where boxes are, or it would go with them.
struct HoldsWindow: NSViewRepresentable {
    let holds: Bool
    func makeNSView(context: Context) -> NSView { NSView() }
    func updateNSView(_ view: NSView, context: Context) { view.window?.isMovableByWindowBackground = !holds }
}
