import Foundation
import Testing
@testable import IronveilCore

struct FnKeyTests {
    @Test func leavesOtherChangedKeysAlone() {
        let source = "HIDKeyboardModifierMappingSrc", target = "HIDKeyboardModifierMappingDst"
        let capsLock: FnKey.Mapping = [[source: 0x7_0000_0039, target: 0x7_0000_0029]]
        #expect(FnKey.own == [source: 0xFF_0000_0003, target: 0x7_0000_00E0])
        #expect(FnKey.mapping([], isControl: true) == [FnKey.own])
        #expect(FnKey.mapping(capsLock, isControl: true) == capsLock + [FnKey.own])
        #expect(FnKey.mapping(capsLock + [FnKey.own], isControl: true) == capsLock + [FnKey.own])
        #expect(FnKey.mapping(capsLock + [FnKey.own], isControl: false) == capsLock)
        // The player has already made another key of fn.
        let option: FnKey.Mapping = [[source: 0xFF_0000_0003, target: 0x7_0000_00E2]]
        #expect(FnKey.mapping(option, isControl: true) == option && FnKey.mapping(option, isControl: false) == option)
    }

    @Test func knowsWindowsGamesFromTheirPlace() {
        let paths = AppPaths(root: URL(filePath: "/i/Ironveil"))
        let steam = [Game(kind: .steam, name: "Steam", executable: URL(filePath: "/s/steam.exe"))]
        func isGame(_ path: String) -> Bool { FnKey.isWindowsGame(URL(filePath: path), besides: steam, in: paths) }
        #expect(isGame("/i/Ironveil/names/w-arm64/Half-Life.app/Contents/MacOS/wine"))
        #expect(isGame("/i/Ironveil/names/Half-Life/Half-Life"))
        #expect(!isGame("/i/Ironveil/names/w-arm64/Steam.app/Contents/MacOS/wine"))
        #expect(!isGame("/i/Ironveil/names/Steam/Steam"))
        #expect(!isGame("/i/Ironveil/runtimes/32silicon-1/32Silicon.app/Contents/MacOS/32Silicon"))
        #expect(!isGame("/Applications/Safari.app/Contents/MacOS/Safari"))
        #expect(!isGame("/i/Ironveil/names"))
    }

    /// macOS has its setting for the Touch Bar for apps only, and the older Wine is none.
    @Test func findsTheIdentifierForTheTouchBar() throws {
        let scratch = try Scratch(), manager = FileManager.default
        let program = try scratch.write("new-arm64/wine/wine.app/Contents/MacOS/wine")
        try scratch.write("new-arm64/wine/wine.app/Contents/Info.plist", """
            <?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict><key>CFBundleIdentifier</key><string>a.wine</string></dict></plist>
            """)
        let link = scratch.url.appending(path: "new-arm64/wine/bin/wine")
        try manager.createDirectory(at: link.deletingLastPathComponent(), withIntermediateDirectories: true)
        try manager.createSymbolicLink(at: link, withDestinationURL: program)
        try scratch.write("old/wine/bin/wine")
        #expect(Runtime(id: "new-arm64", url: scratch.url.appending(path: "new-arm64")).appIdentifier == "a.wine")
        #expect(Runtime(id: "old", url: scratch.url.appending(path: "old")).appIdentifier == nil)
    }
}
