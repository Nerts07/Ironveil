import Foundation

/// How the player has put the library in order. It only knows the ids of the games, so nothing here can harm a game or its saves.
/// A game that is gone keeps its place, for example when Steam installs it again.
public struct Shelf: Codable, Equatable, Sendable {
    public enum Order: String, Codable, CaseIterable, Sendable {
        case played, name, added
        /// As the player has dragged them.
        case own
    }

    public struct Folder: Codable, Identifiable, Equatable, Sendable {
        public let id: UUID
        public var name: String
        public fileprivate(set) var games: [String] = []
    }

    /// What the order needs to know about a game.
    public struct Entry: Sendable {
        let id: String, name: String, played: Date?, added: Date?

        public init(id: String, name: String, played: Date?, added: Date?) {
            (self.id, self.name, self.played, self.added) = (id, name, played, added)
        }
    }

    public var order = Order.played
    private var own: [String] = []
    public private(set) var folders: [Folder] = []
    public private(set) var favorites: Set<String> = []
    public private(set) var hidden: Set<String> = []

    public init() {}

    public init(from decoder: any Decoder) throws {
        // A later version may add something, and an earlier one may not have it.
        let values = try decoder.container(keyedBy: CodingKeys.self)
        order = (try? values.decodeIfPresent(Order.self, forKey: .order)) ?? .played
        own = try values.decodeIfPresent([String].self, forKey: .own) ?? []
        folders = try values.decodeIfPresent([Folder].self, forKey: .folders) ?? []
        favorites = try values.decodeIfPresent(Set<String>.self, forKey: .favorites) ?? []
        hidden = try values.decodeIfPresent(Set<String>.self, forKey: .hidden) ?? []
    }

    // MARK: Order

    /// The ids in the chosen order. Games that the player has not placed yet are new, so they come first.
    public func sorted(_ entries: [Entry]) -> [String] {
        func byName(_ a: Entry, _ b: Entry) -> Bool {
            let order = a.name.localizedStandardCompare(b.name)
            return order == .orderedSame ? a.id < b.id : order == .orderedAscending
        }
        func newest(_ date: (Entry) -> Date?) -> [Entry] {
            entries.sorted { a, b in
                let (first, second) = (date(a) ?? .distantPast, date(b) ?? .distantPast)
                return first == second ? byName(a, b) : first > second
            }
        }
        switch order {
        case .played: return newest(\.played).map(\.id)
        case .name: return entries.sorted(by: byName).map(\.id)
        case .added: return newest(\.added).map(\.id)
        case .own:
            let places = Dictionary(own.enumerated().map { ($1, $0) }) { first, _ in first }
            return newest(\.added).enumerated()
                .sorted { (places[$0.element.id] ?? -1, $0.offset) < (places[$1.element.id] ?? -1, $1.offset) }.map(\.element.id)
        }
    }

    /// The player dragged a game. `visible` may be only a part, such as a folder. The others stay where they are in `all`.
    public mutating func arrange(_ visible: [String], within all: [String]) {
        let moving = Set(visible)
        var next = visible.filter(Set(all).contains).makeIterator()
        let placed = all.map { moving.contains($0) ? next.next() ?? $0 : $0 }, known = Set(placed)
        own = placed + own.filter { !known.contains($0) }
        order = .own
    }

    // MARK: Folders

    public func folder(of game: String) -> Folder? { folders.first { $0.games.contains(game) } }

    /// Returns the id of the new folder.
    public mutating func addFolder(named name: String) -> UUID {
        let folder = Folder(id: UUID(), name: free(name))
        folders.append(folder)
        return folder.id
    }

    /// Puts a game into one folder, and takes it out of the one where it was. Nil only takes it out.
    public mutating func put(_ game: String, into folder: UUID?) {
        for index in folders.indices {
            folders[index].games.removeAll { $0 == game }
            if folders[index].id == folder { folders[index].games.append(game) }
        }
        if folder != nil { hidden.remove(game) }
    }

    public mutating func rename(_ folder: UUID, to name: String) {
        let name = name.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !name.isEmpty, let index = folders.firstIndex(where: { $0.id == folder }), folders[index].name != name else { return }
        folders[index].name = free(name)
    }

    public mutating func move(_ folder: UUID, by step: Int) {
        guard let index = folders.firstIndex(where: { $0.id == folder }), folders.indices.contains(index + step) else { return }
        folders.swapAt(index, index + step)
    }

    /// The games in it stay in the library.
    public mutating func removeFolder(_ folder: UUID) { folders.removeAll { $0.id == folder } }

    /// Two folders with one name would be a riddle.
    private func free(_ name: String) -> String {
        let taken = Set(folders.map { $0.name.lowercased() })
        guard taken.contains(name.lowercased()) else { return name }
        return (2...).lazy.map { "\(name) \($0)" }.first { !taken.contains($0.lowercased()) }!
    }

    // MARK: Favorites and hidden games

    public mutating func setFavorite(_ game: String, _ wanted: Bool) {
        if wanted {
            favorites.insert(game)
            hidden.remove(game)
        } else {
            favorites.remove(game)
        }
    }

    public mutating func setHidden(_ game: String, _ wanted: Bool) {
        if wanted { hidden.insert(game) } else { hidden.remove(game) }
    }
}

/// Reads and writes it, in a file of its own beside the list of games.
public struct ShelfStore: Sendable {
    public let url: URL
    public init(paths: AppPaths) { url = paths.root.appending(path: "shelf.json") }

    /// A file that cannot be read is kept beside the new one. The games are not in it, so the library only loses its order.
    public func load() -> Shelf {
        guard let data = try? Data(contentsOf: url) else { return Shelf() }
        if let shelf = try? JSONDecoder().decode(Shelf.self, from: data) { return shelf }
        let copy = url.deletingLastPathComponent().appending(path: "shelf-damaged-\(Int(Date.now.timeIntervalSince1970)).json")
        try? FileManager.default.moveItem(at: url, to: copy)
        return Shelf()
    }

    public func save(_ shelf: Shelf) throws {
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        try encoder.encode(shelf).write(to: url, options: .atomic)
    }
}
