import Foundation
import Testing
@testable import IronveilCore

@Suite struct ShelfTests {
    private let games = [
        Shelf.Entry(id: "a", name: "Zeta", played: Date(timeIntervalSince1970: 30), added: Date(timeIntervalSince1970: 1)),
        Shelf.Entry(id: "b", name: "alpha 10", played: nil, added: Date(timeIntervalSince1970: 3)),
        Shelf.Entry(id: "c", name: "Alpha 9", played: Date(timeIntervalSince1970: 50), added: Date(timeIntervalSince1970: 2)),
        Shelf.Entry(id: "d", name: "Beta", played: nil, added: nil),
    ]

    @Test func sortsInFourWays() {
        var shelf = Shelf()
        #expect(shelf.sorted(games) == ["c", "a", "b", "d"])  // played last, then the others by name
        shelf.order = .name
        #expect(shelf.sorted(games) == ["c", "b", "d", "a"])
        shelf.order = .added
        #expect(shelf.sorted(games) == ["b", "c", "a", "d"])
        shelf.arrange(["d", "a", "c", "b"], within: ["b", "c", "a", "d"])
        #expect(shelf.order == .own && shelf.sorted(games) == ["d", "a", "c", "b"])
    }

    @Test func movesGamesInAPartOfTheLibrary() {
        var shelf = Shelf()
        shelf.arrange(["d", "a"], within: ["a", "b", "c", "d"])  // a folder with two of them
        #expect(shelf.sorted(games) == ["d", "b", "c", "a"])
        // One that came later stands first, until the player moves it. One that is gone keeps its place.
        let new = Shelf.Entry(id: "e", name: "New", played: nil, added: Date(timeIntervalSince1970: 9))
        #expect(shelf.sorted(games + [new]) == ["e", "d", "b", "c", "a"])
        shelf.arrange(["d", "c", "a"], within: ["d", "c", "a"])
        #expect(Set(shelf.sorted(games).prefix(3)) == ["d", "c", "a"] && shelf.sorted(games).last == "b")
    }

    @Test func keepsAGameInOneFolder() {
        var shelf = Shelf()
        let first = shelf.addFolder(named: "Shooters"), second = shelf.addFolder(named: "shooters")
        #expect(shelf.folders.map(\.name) == ["Shooters", "shooters 2"])
        shelf.setHidden("a", true)
        shelf.put("a", into: first)
        #expect(shelf.folder(of: "a")?.id == first && shelf.hidden.isEmpty)
        shelf.put("a", into: second)
        shelf.put("a", into: second)
        #expect(shelf.folders.map(\.games) == [[], ["a"]])
        shelf.rename(second, to: "  ")
        shelf.rename(second, to: " Old ones ")
        shelf.move(second, by: -1)
        shelf.move(second, by: -1)
        #expect(shelf.folders.map(\.name) == ["Old ones", "Shooters"])
        shelf.removeFolder(second)
        #expect(shelf.folder(of: "a") == nil && shelf.folders.count == 1)
    }

    @Test func savesAndSurvivesDamage() throws {
        let scratch = try Scratch(), store = ShelfStore(paths: AppPaths(root: scratch.url.appending(path: "home")))
        #expect(store.load() == Shelf())
        var shelf = Shelf()
        shelf.setFavorite("a", true)
        shelf.setHidden("b", true)
        shelf.put("c", into: shelf.addFolder(named: "Ünïcode 冒険"))
        shelf.arrange(["c", "a"], within: ["a", "c"])
        try store.save(shelf)
        #expect(store.load() == shelf)
        try Data(#"{"order": "from the future", "hidden": ["b"]}"#.utf8).write(to: store.url)
        #expect(store.load().hidden == ["b"] && store.load().order == .played)
        try Data("{ not json".utf8).write(to: store.url)
        #expect(store.load() == Shelf())
        #expect(try FileManager.default.contentsOfDirectory(atPath: store.url.deletingLastPathComponent().path).first?.hasPrefix("shelf-damaged-") == true)
    }
}
