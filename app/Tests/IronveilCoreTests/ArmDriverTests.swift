import Foundation
import Testing
@testable import IronveilCore

struct ArmDriverTests {
    let scratch: Scratch
    let paths: AppPaths
    let driver: URL
    init() throws {
        scratch = try Scratch()
        paths = AppPaths(root: scratch.url.appending(path: "home"))
        driver = scratch.url.appending(path: "driver")
        try scratch.write("driver/aarch64-unix/wineironveil.so", "mac")
        try scratch.write("driver/aarch64-windows/wineironveil.drv", "wide")
        try scratch.write("driver/i386-windows/wineironveil.drv", "narrow")
    }

    @Test func preparesAWindowsDrive() throws {
        let prefix = scratch.url.appending(path: "prefix"), registry = prefix.appending(path: "user.reg")
        try scratch.write("prefix/user.reg", "WINE REGISTRY Version 2\n\n[Software\\\\Wine\\\\Drivers\\\\x] 1\n\"Graphics\"=\"other\"\n")
        try ArmDriver.prepare(prefix, from: driver)
        #expect(try String(contentsOf: prefix.appending(path: "drive_c/windows/system32/wineironveil.drv"), encoding: .utf8) == "wide")
        #expect(try String(contentsOf: prefix.appending(path: "drive_c/windows/syswow64/wineironveil.drv"), encoding: .utf8) == "narrow")
        let text = try String(contentsOf: registry, encoding: .utf8)
        #expect(text.contains("\"Graphics\"=\"other\"\n"))
        #expect(text.contains(#/\[Software\\\\Wine\\\\Drivers\] \d+\n"Graphics"="ironveil,mac"\n/#))
        try ArmDriver.prepare(prefix, from: driver)
        #expect(try String(contentsOf: registry, encoding: .utf8) == text)
    }

    @Test func tellsWineWhereTheDriverIs() throws {
        let game = Game(name: "A: b", executable: scratch.url.appending(path: "a.exe"))
        let environment = ArmDriver.environment(for: game, in: paths, runtime: "w-arm64", driver: driver)
        #expect(environment == [
            "WINE_COMPATDB": "exe=*;opengl=cgl;dxgi=dxmt-mullion", "WINEDLLPATH": paths.root.appending(path: "driver").path,
            "IRONVEIL_APP_NAME": "A- b", "IRONVEIL_APP_NAME_FOLDER": paths.root.appending(path: "names/w-arm64").path,
        ])
        #expect(try String(contentsOf: paths.root.appending(path: "driver/aarch64-unix/wineironveil.so"), encoding: .utf8) == "mac")
        var slow = game
        slow.settings.lessLag = false
        #expect(ArmDriver.environment(for: slow, in: paths, runtime: "w-arm64", driver: driver)["IRONVEIL_LESS_LAG"] == "off")
        #expect(ArmDriver.environment(for: game, in: paths, runtime: "w-arm64", driver: nil)
            == ["WINE_COMPATDB": "exe=*;opengl=cgl;dxgi=dxmt-mullion"])
    }

    /// Mach9's Wine: an app that holds everything, and a link beside it.
    private func wine() throws -> URL {
        let program = try scratch.write("wine/wine.app/Contents/MacOS/wine", "program"), manager = FileManager.default
        try manager.setAttributes([.posixPermissions: 0o755], ofItemAtPath: program.path)
        let tree = "wine/wine.app/Contents/SharedSupport/wine/"
        for file in ["lib/wine/aarch64-unix/ntdll.so", "lib/wine/aarch64-windows/a.dll", "lib/wine/dxgi/x/aarch64-unix/m.so",
                     "lib/wine/dxgi/x/i386-windows/d.dll", "share/wine/w.inf"] { try scratch.write(tree + file) }
        let link = scratch.url.appending(path: "wine/bin/wine")
        try manager.createDirectory(at: link.deletingLastPathComponent(), withIntermediateDirectories: true)
        try manager.createSymbolicLink(at: link, withDestinationURL: program)
        return link
    }

    @Test func startsAGameFromACopyWithItsName() throws {
        let game = Game(name: "Ünï: 冒険/2", executable: scratch.url.appending(path: "a.exe")), wine = try wine()
        let starter = ArmDriver.starter(wine, for: game, in: paths, runtime: "w-arm64")
        let app = paths.root.appending(path: "names/w-arm64/Ünï- 冒険-2.app")
        #expect(starter.path == app.appending(path: "Contents/MacOS/wine").path)
        #expect(try String(contentsOf: starter, encoding: .utf8) == "program")
        func isLink(_ path: String) -> Bool {
            (try? FileManager.default.destinationOfSymbolicLink(atPath: app.appending(path: "Contents/SharedSupport/wine/" + path).path)) != nil
        }
        // Everything for the Mac is a copy, everything for Windows a link to the one original.
        #expect(["lib/wine/aarch64-windows", "lib/wine/dxgi/x/i386-windows", "share"].allSatisfy(isLink))
        #expect(!["lib", "lib/wine/aarch64-unix", "lib/wine/aarch64-unix/ntdll.so", "lib/wine/dxgi/x/aarch64-unix"].contains(where: isLink))
        #expect(ArmDriver.starter(wine, for: game, in: paths, runtime: "w-arm64") == starter)
        #expect(try FileManager.default.contentsOfDirectory(atPath: app.deletingLastPathComponent().path).count == 1)
    }

    @Test func startsTheOriginalWhenThereIsNoApp() throws {
        let wine = try scratch.write("bin/wine")
        let game = Game(name: "a", executable: scratch.url.appending(path: "a.exe"))
        #expect(ArmDriver.starter(wine, for: game, in: paths, runtime: "w-arm64") == wine)
    }
}
