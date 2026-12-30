import Foundation
import Testing
@testable import IronveilCore

@Suite struct ControllerTests {
    private static let pad = "030000005e040000120b000001050000,Xbox Series Controller,a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,lefttrigger:a2,dpup:h0.1,"
        + "leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Mac OS X,"

    private func fields(_ layout: ControllerLayout, _ mapping: String = pad) -> Set<String> {
        Set(layout.applied(to: mapping).split(separator: ",").dropFirst(2).map(String.init))
    }

    @Test func swapsButtonsWithoutLosingOne() {
        var layout = ControllerLayout()
        #expect(layout.isUsual && layout.applied(to: Self.pad) == Self.pad)
        layout.set(.a, to: .b)
        #expect(layout.function(of: .a) == .b && layout.function(of: .b) == .a)
        layout.set(.a, to: .lefttrigger)
        // Now B has what the trigger did before the change, and each function is still there once.
        #expect(Set(PadButton.allCases.map(layout.function)) == Set(PadButton.allCases))
        #expect(layout.function(of: .a) == .lefttrigger && layout.function(of: .lefttrigger) == .b && layout.function(of: .b) == .a)
        #expect(fields(layout).isSuperset(of: ["lefttrigger:b0", "a:b1", "b:a2", "x:b2", "platform:Mac OS X", "dpup:h0.1"]))
        layout.set(.a, to: .a)
        layout.set(.b, to: .b)
        #expect(layout.isUsual)
    }

    @Test func swapsTheSticksAndFlipsTheCamera() {
        var layout = ControllerLayout()
        layout.flipsCamera = true
        #expect(fields(layout).isSuperset(of: ["righty:a4~", "lefty:a1"]))
        layout.swapsSticks = true
        #expect(fields(layout).isSuperset(of: ["righty:a1~", "lefty:a4", "rightx:a0", "leftx:a3"]))
        #expect(fields(layout, "0,Old,-righty:b1,+righty:b2,righty:a4~,") == ["-lefty:b1", "+lefty:b2", "lefty:a4~"])
        layout.swapsSticks = false
        #expect(fields(layout, "0,Old,-righty:b1,+righty:b2,rightx:a3,") == ["+righty:b1", "-righty:b2", "rightx:a3"])
        #expect(layout.applied(to: "broken") == "broken")
    }

    @Test func keepsTheLayoutAndTellsOnlyWhatIsNeeded() async throws {
        let scratch = try Scratch(), store = ControllerStore(paths: AppPaths(root: scratch.url))
        try scratch.write("w-arm64/wine/lib/external/libSDL2-2.0.0.dylib")
        let runtime = Runtime(id: "w-arm64", url: scratch.url.appending(path: "w-arm64"))
        // A stand-in for the helper that knows one controller, and says something else, too.
        let helper = try scratch.write("helper", "#!/bin/sh\necho hello\necho '\(Self.pad)'\n")
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: helper.path)
        #expect(await store.environment(for: runtime, helper: helper).isEmpty)  // nothing changed, so nothing to do

        var layout = ControllerLayout()
        layout.set(.x, to: .y)
        try store.save(layout)
        #expect(store.layout == layout)
        #expect(try String(contentsOf: scratch.url.appending(path: "controller.json"), encoding: .utf8).contains(#""x" : "y""#))  // readable by a person
        let text = await store.environment(for: runtime, helper: helper)["SDL_GAMECONTROLLERCONFIG"]
        let lines = text?.split(separator: "\n") ?? []
        #expect(lines.count == 2 && lines[0].hasPrefix("ffff") && lines[1].contains("y:b2,x:b3,"))
        // The controller is known now, also while it is not connected.
        #expect(await store.environment(for: runtime, helper: nil)["SDL_GAMECONTROLLERCONFIG"] == text)
    }
}
