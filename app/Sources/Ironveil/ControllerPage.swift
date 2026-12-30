import IronveilCore
import SwiftUI

/// Shows the connected controller live, and changes what its buttons do.
struct ControllerPage: View {
    @Environment(AppModel.self) private var model
    let close: () -> Void
    @State private var pads = Pads()
    @State private var layout = ControllerLayout()
    @State private var chosen: PadButton?

    var body: some View {
        ZStack {
            Color.night
            RadialGradient(colors: [.ember.opacity(0.24), .clear], center: UnitPoint(x: 0.36, y: 0.72), startRadius: 0, endRadius: 640)
            VStack(alignment: .leading, spacing: 0) {
                Button(action: close) { Label("Library", systemImage: "chevron.left") }
                    .buttonStyle(QuietButton())
                    .padding(.leading, 88).padding(.top, 9)
                HStack(spacing: 0) {
                    PadView(pads: pads, layout: layout, chosen: $chosen)
                        .opacity(pads.state == nil ? 0.45 : 1)
                        .frame(maxWidth: 760, maxHeight: .infinity)
                        .padding(.horizontal, 24)
                        .frame(maxWidth: .infinity)
                    side.frame(width: 320).padding(.trailing, 36)
                }
                .padding(.bottom, 30)
            }
        }
        .animation(.easeOut(duration: 0.3), value: pads.state == nil)
        .animation(.smooth(duration: 0.25), value: chosen)
        .onAppear {
            layout = model.controllers.layout
            pads.start()
        }
        .onDisappear { pads.stop() }
        // Pressing a button is the quickest way to choose it.
        .onChange(of: pads.state?.pressed ?? []) { before, now in
            if let new = now.subtracting(before).first { chosen = new }
        }
        .onChange(of: layout) { model.save(layout) }
        // The games need SDL's name for a controller, which takes a moment to find out.
        .task(id: pads.state?.name) { if pads.state != nil { await model.learnControllers() } }
    }

    private var side: some View {
        ViewThatFits(in: .vertical) {
            sideContent
            ScrollView { sideContent }.scrollIndicators(.never)
        }
        .frame(maxHeight: .infinity)
    }

    private var sideContent: some View {
        VStack(alignment: .leading, spacing: 0) {
            if let state = pads.state {
                Text(state.name).font(.title(24)).lineLimit(2).minimumScaleFactor(0.7)
                HStack(spacing: 14) {
                    if let battery = state.battery { Label("\(Int(battery * 100))%", systemImage: battery > 0.6 ? "battery.100" : battery > 0.25 ? "battery.50" : "battery.25") }
                    Label("Connected", systemImage: "checkmark.circle.fill").foregroundStyle(.green)
                }
                .font(.system(size: 13, weight: .medium)).padding(.top, 8)
            } else {
                Text("No controller").font(.title(24))
                Text("Hold its pairing button until it blinks. Then pick it under Bluetooth.").font(.system(size: 13)).foregroundStyle(.secondary)
                    .lineSpacing(2).padding(.top, 8)
                Button("Open Bluetooth") {
                    if let settings = URL(string: "x-apple.systempreferences:com.apple.BluetoothSettings") { NSWorkspace.shared.open(settings) }
                }
                .buttonStyle(EmberButton()).padding(.top, 14)
            }
            Divider().overlay(.white.opacity(0.08)).padding(.vertical, 20)
            if let chosen { choices(for: chosen) } else { hint }
            Divider().overlay(.white.opacity(0.08)).padding(.vertical, 20)
            toggle("Swap sticks", "Look with the left, walk with the right.", $layout.swapsSticks)
            toggle("Flip camera", "Push up to look down.", $layout.flipsCamera).padding(.top, 16)
            HStack(spacing: 10) {
                if pads.state?.canRumble == true { Button("Test rumble") { pads.rumble() }.buttonStyle(QuietButton()) }
                Button("Reset all") { layout = ControllerLayout() }.buttonStyle(QuietButton()).disabled(layout.isUsual)
            }
            .padding(.top, 22)
            Text("For all Windows games. Works from the next start\(model.steam.map { model.running.contains($0.id) } == true ? ", so close Steam once" : "").")
                .font(.system(size: 12)).foregroundStyle(.secondary).padding(.top, 16)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    private var hint: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text("Change a button").font(.system(size: 14, weight: .semibold))
            Text((pads.state == nil ? "Click it in the picture." : "Press it, or click it in the picture.") + (layout.isUsual ? "" : " Orange ones are changed.")).font(.system(size: 12)).foregroundStyle(.secondary)
        }
    }

    private func choices(for button: PadButton) -> some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 8) {
                SignView(sign: pads.sign(of: button), size: 14).padding(.horizontal, 9).frame(minWidth: 30).frame(height: 28)
                    .background(.white.opacity(0.14), in: .rect(cornerRadius: 8))
                Text("works as").font(.system(size: 14, weight: .semibold))
                Spacer()
                Button("Done") { chosen = nil }.buttonStyle(.plain).font(.system(size: 13, weight: .semibold)).foregroundStyle(Color.ember)
            }
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 6), count: 6), spacing: 6) {
                ForEach(Self.order, id: \.self) { function in
                    let isOn = layout.function(of: button) == function
                    Button { layout.set(button, to: function) } label: {
                        SignView(sign: pads.sign(of: function), size: 13).foregroundStyle(isOn ? .black : .white)
                            .frame(maxWidth: .infinity).frame(height: 34)
                            .background(isOn ? AnyShapeStyle(Color.ember) : AnyShapeStyle(.white.opacity(0.08)), in: .rect(cornerRadius: 8))
                            .contentShape(.rect)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(function.rawValue).accessibilityAddTraits(isOn ? .isSelected : [])
                }
            }
        }
    }

    private static let order: [PadButton] = [
        .a, .b, .x, .y, .leftshoulder, .rightshoulder, .lefttrigger, .righttrigger, .leftstick, .rightstick, .back, .start, .dpup, .dpdown, .dpleft, .dpright,
    ]

    private func toggle(_ title: String, _ note: String, _ isOn: Binding<Bool>) -> some View {
        Toggle(isOn: isOn) {
            VStack(alignment: .leading, spacing: 2) {
                Text(title).font(.system(size: 14, weight: .semibold))
                Text(note).font(.system(size: 12)).foregroundStyle(.secondary)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .toggleStyle(.switch)
    }
}

/// A letter or a picture, as on a button.
private struct SignView: View {
    let sign: Pads.Sign
    let size: CGFloat

    var body: some View {
        switch sign {
        case .text(let text): Text(text).font(.system(size: size, weight: .bold, design: .rounded))
        case .picture(let name): Image(systemName: name).font(.system(size: size * 0.9, weight: .bold))
        }
    }
}

/// The controller, with everything that is pressed glowing. Drawn by tools/controller.cpp, whose coordinates are used here.
private struct PadView: View {
    let pads: Pads
    let layout: ControllerLayout
    @Binding var chosen: PadButton?

    private static let picture = NSImage(named: "Controller"), stick = NSImage(named: "Stick")
    private static let width = 2.24, height = 1.58

    /// Where each button is, and how large.
    private static let places: [PadButton: (x: Double, y: Double, size: Double)] = [
        .y: (0.555, 0.340, 0.125), .a: (0.555, 0.090, 0.125), .x: (0.430, 0.215, 0.125), .b: (0.680, 0.215, 0.125),
        .leftstick: (-0.555, 0.215, 0.29), .rightstick: (0.285, -0.090, 0.29), .back: (-0.125, 0.225, 0.11), .start: (0.125, 0.225, 0.11),
        .dpup: (-0.285, -0.002, 0.085), .dpdown: (-0.285, -0.178, 0.085), .dpleft: (-0.373, -0.090, 0.085), .dpright: (-0.197, -0.090, 0.085),
        .lefttrigger: (-0.583, 0.530, 0.24), .righttrigger: (0.583, 0.530, 0.24), .leftshoulder: (-0.905, 0.425, 0.15), .rightshoulder: (0.905, 0.425, 0.15),
    ]

    var body: some View {
        GeometryReader { space in
            let unit = min(space.size.width / Self.width, space.size.height / Self.height)
            ZStack {
                if let picture = Self.picture { Image(nsImage: picture).resizable().frame(width: Self.width * unit, height: Self.height * unit) }
                ForEach([PadButton.leftstick, .rightstick], id: \.self) { stick(at: $0, unit) }
                ForEach(PadButton.allCases, id: \.self) { button($0, unit) }
            }
            .frame(width: Self.width * unit, height: Self.height * unit)
            .position(x: space.size.width / 2, y: space.size.height / 2)
        }
        .aspectRatio(Self.width / Self.height, contentMode: .fit)
    }

    private func at(_ x: Double, _ y: Double, _ unit: Double) -> CGPoint { CGPoint(x: (x + 1.12) * unit, y: (0.78 - y) * unit) }

    /// The cap moves as the player moves it.
    @ViewBuilder private func stick(at button: PadButton, _ unit: Double) -> some View {
        if let picture = Self.stick, let place = Self.places[button] {
            let moved = (button == .leftstick ? pads.state?.left : pads.state?.right) ?? .zero, isDown = pads.state?.pressed.contains(button) == true
            Image(nsImage: picture).resizable().frame(width: place.size * unit, height: place.size * unit)
                .scaleEffect(isDown ? 0.93 : 1)
                .shadow(color: .black.opacity(0.7), radius: 0.02 * unit, x: -moved.x * 0.02 * unit, y: 0.02 * unit)
                .position(at(place.x + moved.x * 0.045, place.y + moved.y * 0.045, unit))
                .animation(.linear(duration: 0.04), value: moved)
        }
    }

    @ViewBuilder private func button(_ button: PadButton, _ unit: Double) -> some View {
        if let place = Self.places[button] {
            let isDown = pads.state?.pressed.contains(button) == true, size = place.size * unit, function = layout.function(of: button)
            let isTrigger = button == .lefttrigger || button == .righttrigger
            // The triggers lie aslant.
            let form = isTrigger ? CGSize(width: size * 1.45, height: size * 0.80) : CGSize(width: size, height: size), turn = Angle.degrees(button == .lefttrigger ? -14 : button == .righttrigger ? 14 : 0)
            let isShoulder = button == .leftshoulder || button == .rightshoulder, isStick = button == .leftstick || button == .rightstick
            Button { chosen = chosen == button ? nil : button } label: {
                ZStack {
                    Capsule().fill(Color.ember).blur(radius: size * 0.18).frame(width: form.width * 0.95, height: form.height * 0.95).rotationEffect(turn)
                        .opacity(isDown ? 0.95 : 0).blendMode(.plusLighter)
                    // A changed button shows what it does now, in orange. A stick only then has a sign.
                    if !isStick || function != button {
                        SignView(sign: pads.sign(of: function), size: max(size * (isShoulder ? 0.26 : place.size > 0.2 ? 0.20 : 0.44), 9))
                            .foregroundStyle(isDown ? .black : function == button ? .white.opacity(0.9) : .ember)
                            .shadow(color: .black.opacity(isDown ? 0 : 0.8), radius: 2)
                            .padding(.horizontal, isShoulder ? 7 : 0).padding(.vertical, isShoulder ? 3 : 0)
                            .background { if isShoulder { Capsule().fill(isDown ? AnyShapeStyle(Color.ember) : AnyShapeStyle(.white.opacity(0.13))) } }
                    }
                    if chosen == button {
                        Capsule().strokeBorder(.white, lineWidth: 2).frame(width: form.width + 4, height: form.height + 4).rotationEffect(turn)
                    }
                }
                .frame(width: size, height: size)
                .contentShape(.circle)
            }
            .buttonStyle(.plain)
            .position(at(place.x, place.y, unit))
            .animation(.easeOut(duration: 0.08), value: isDown)
            .accessibilityLabel(button.rawValue)
        }
    }
}
