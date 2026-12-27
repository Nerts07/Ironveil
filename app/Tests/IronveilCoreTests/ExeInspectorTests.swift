import Foundation
import Testing
@testable import IronveilCore

@Suite struct ExeInspectorTests {
    @Test func readsA64BitGame() throws {
        let icon = Data((0..<40).map { UInt8($0) })
        let exe = FakeExe(imports: ["KERNEL32.dll", "d3d12.dll"], productName: "Sky Émile 冒険", iconImages: [icon, icon + [1]])
        let info = try ExeInspector.inspect(exe.data(), name: "game.exe")
        #expect(info.machine == .x64)
        #expect(info.imports == ["kernel32.dll", "d3d12.dll"])
        #expect(info.productName == "Sky Émile 冒険")
        try ExeInspector.checkSupported(info, name: "game.exe")

        let ico = try #require(info.icon)
        #expect(ico.prefix(6) == Data([0, 0, 1, 0, 2, 0]))
        #expect(ico.count == 6 + 2 * 16 + 40 + 41)
        #expect(ico.suffix(41) == icon + [1])
    }

    @Test func allows32BitUnlessItNeedsDX12() throws {
        let dx11 = try ExeInspector.inspect(FakeExe(machine: 0x14c, imports: ["d3d11.dll"]).data(), name: "a.exe")
        #expect(dx11.machine == .x86)
        try ExeInspector.checkSupported(dx11, name: "a.exe")
        let dx12 = try ExeInspector.inspect(FakeExe(machine: 0x14c, imports: ["D3D12.dll"]).data(), name: "b.exe")
        #expect(throws: IronveilError.dx12Needs64Bit(name: "b.exe")) {
            try ExeInspector.checkSupported(dx12, name: "b.exe")
        }
    }

    @Test func refusesArmPrograms() throws {
        let info = try ExeInspector.inspect(FakeExe(machine: 0xaa64).data(), name: "arm.exe")
        #expect(throws: IronveilError.armProgram(name: "arm.exe")) {
            try ExeInspector.checkSupported(info, name: "arm.exe")
        }
    }

    @Test(arguments: [Data(), Data("MZ".utf8), Data("#!/bin/sh\necho hi".utf8), Data(count: 4096)])
    func refusesOtherFiles(_ data: Data) {
        #expect(throws: IronveilError.notWindowsProgram(name: "x.exe")) {
            try ExeInspector.inspect(data, name: "x.exe")
        }
    }

    @Test func refusesATruncatedFile() {
        let data = FakeExe(imports: ["d3d11.dll"], productName: "Cut short").data()
        #expect(throws: IronveilError.damagedProgram(name: "cut.exe")) {
            try ExeInspector.inspect(data.dropLast(8), name: "cut.exe")
        }
    }

    /// Damages every byte in turn. The parser may refuse the file, but it must not crash or hang.
    @Test func survivesDamagedFiles() {
        let good = FakeExe(imports: ["d3d11.dll", "dxgi.dll"], productName: "Name", iconImages: [Data(count: 20)]).data()
        for index in 0..<good.count {
            for value: UInt8 in [0x00, 0x7f, 0xff] {
                var bad = good
                bad[index] = value
                _ = try? ExeInspector.inspect(bad, name: "bad.exe")
            }
        }
        for length in stride(from: 0, to: good.count, by: 7) {
            _ = try? ExeInspector.inspect(good.prefix(length), name: "bad.exe")
        }
    }
}
