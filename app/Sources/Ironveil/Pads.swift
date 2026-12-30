import CoreHaptics
import Foundation
import GameController
import IronveilCore
import Observation

/// The connected controller, live. macOS tells about it through its own library, so this also works without any game.
@MainActor @Observable
final class Pads {
    struct State: Equatable {
        var name = ""
        /// From 0 to 1. Nil when the controller does not tell, for example with a cable.
        var battery: Double?
        var pressed: Set<PadButton> = []
        var left = CGPoint.zero, right = CGPoint.zero
        var canRumble = false
    }

    /// For looking at the page: IRONVEIL_SAMPLE_CONTROLLER=on opens it with a controller that is not there, and =off without one.
    static let sample = ProcessInfo.processInfo.environment["IRONVEIL_SAMPLE_CONTROLLER"]

    private(set) var state: State?
    /// The signs that are on its buttons, as macOS names them: "a.circle" or "triangle.circle".
    private(set) var signs: [PadButton: String] = [:]
    @ObservationIgnored private var controller: GCController?
    @ObservationIgnored private var observers: [any NSObjectProtocol] = []
    @ObservationIgnored private var haptics: CHHapticEngine?

    /// Call `stop` when nobody looks any more.
    func start() {
        guard observers.isEmpty else { return }
        for name in [Notification.Name.GCControllerDidConnect, .GCControllerDidDisconnect, .GCControllerDidBecomeCurrent] {
            observers.append(NotificationCenter.default.addObserver(forName: name, object: nil, queue: .main) { [weak self] _ in
                MainActor.assumeIsolated { self?.choose() }
            })
        }
        choose()
    }

    func stop() {
        observers.forEach(NotificationCenter.default.removeObserver)
        observers = []
        controller?.extendedGamepad?.valueChangedHandler = nil
        controller = nil
        state = nil
        haptics = nil
    }

    private func choose() {
        controller?.extendedGamepad?.valueChangedHandler = nil
        haptics = nil
        controller = [GCController.current].compactMap { $0 }.first { $0.extendedGamepad != nil } ?? GCController.controllers().first { $0.extendedGamepad != nil }
        if controller == nil, Self.sample == "on" {
            let sample = GCController.withExtendedGamepad()
            sample.extendedGamepad?.buttonA.setValue(1)
            sample.extendedGamepad?.rightTrigger.setValue(1)
            sample.extendedGamepad?.leftThumbstick.setValueForXAxis(0.6, yAxis: 0.5)
            controller = sample
        }
        guard let pad = controller?.extendedGamepad else { return state = nil }
        signs = Self.buttons(of: pad).compactMapValues { $0.unmappedSfSymbolsName ?? $0.sfSymbolsName }
        pad.valueChangedHandler = { [weak self] _, _ in MainActor.assumeIsolated { self?.read() } }
        read()
    }

    private func read() {
        guard let controller, let pad = controller.extendedGamepad else { return }
        func place(_ stick: GCControllerDirectionPad) -> CGPoint { CGPoint(x: Double(stick.xAxis.value), y: Double(stick.yAxis.value)) }
        state = State(
            name: controller.vendorName ?? "Controller", battery: controller.battery.map { Double($0.batteryLevel) }.flatMap { $0 > 0 ? $0 : nil },
            pressed: Set(Self.buttons(of: pad).filter { $0.value.value > 0.25 }.keys), left: place(pad.leftThumbstick), right: place(pad.rightThumbstick),
            canRumble: controller.haptics != nil)
    }

    private static func buttons(of pad: GCExtendedGamepad) -> [PadButton: GCControllerButtonInput] {
        var all: [PadButton: GCControllerButtonInput] = [
            .a: pad.buttonA, .b: pad.buttonB, .x: pad.buttonX, .y: pad.buttonY, .leftshoulder: pad.leftShoulder, .rightshoulder: pad.rightShoulder,
            .lefttrigger: pad.leftTrigger, .righttrigger: pad.rightTrigger, .start: pad.buttonMenu, .dpup: pad.dpad.up, .dpdown: pad.dpad.down,
            .dpleft: pad.dpad.left, .dpright: pad.dpad.right,
        ]
        all[.back] = pad.buttonOptions
        all[.leftstick] = pad.leftThumbstickButton
        all[.rightstick] = pad.rightThumbstickButton
        return all
    }

    /// Half a second, so that the player feels whether it works.
    func rumble() {
        haptics = haptics ?? controller?.haptics?.createEngine(withLocality: .default)
        let strong = [CHHapticEventParameter(parameterID: .hapticIntensity, value: 1), CHHapticEventParameter(parameterID: .hapticSharpness, value: 0.4)]
        let event = CHHapticEvent(eventType: .hapticContinuous, parameters: strong, relativeTime: 0, duration: 0.5)
        guard let haptics, let pattern = try? CHHapticPattern(events: [event], parameters: []) else { return }
        try? haptics.start()
        try? haptics.makePlayer(with: pattern).start(atTime: 0)
    }

    // MARK: Names

    /// The sign on a button: a letter or two, or a picture.
    enum Sign: Equatable {
        case text(String), picture(String)
    }

    func sign(of button: PadButton) -> Sign {
        let usual: [PadButton: String] = [
            .a: "A", .b: "B", .x: "X", .y: "Y", .leftshoulder: "LB", .rightshoulder: "RB", .lefttrigger: "LT", .righttrigger: "RT", .leftstick: "LS", .rightstick: "RS",
        ]
        let pictures: [PadButton: String] = [
            .back: "rectangle.on.rectangle", .start: "line.3.horizontal", .dpup: "arrowtriangle.up.fill", .dpdown: "arrowtriangle.down.fill",
            .dpleft: "arrowtriangle.left.fill", .dpright: "arrowtriangle.right.fill",
        ]
        if let picture = pictures[button] { return .picture(picture) }
        guard let name = signs[button]?.split(separator: ".").first.map(String.init), button != .leftstick, button != .rightstick else {
            return .text(usual[button] ?? "")
        }
        // PlayStation's are pictures. All others are letters, such as "a", "lb" or "zr".
        return ["xmark", "circle", "square", "triangle"].contains(name) ? .picture(name) : .text(name.count <= 2 ? name.uppercased() : usual[button] ?? "")
    }
}
