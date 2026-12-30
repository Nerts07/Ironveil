import SwiftUI

/// The look of Ironveil: the games' own pictures on black, and one colour, the fire of the icon.
extension Color {
    static let ember = Color(red: 1.0, green: 0.48, blue: 0.13)
    static let night = Color(red: 0.035, green: 0.033, blue: 0.038)
}

extension Font {
    /// Wide and heavy, for names and headlines.
    static func title(_ size: CGFloat) -> Font { .system(size: size, weight: .heavy).width(.expanded) }
}

/// The one button that matters.
struct EmberButton: ButtonStyle {
    var large = false
    @Environment(\.isEnabled) private var isEnabled

    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(.system(size: large ? 18 : 13, weight: .bold))
            .foregroundStyle(Color(red: 0.12, green: 0.04, blue: 0))
            .padding(.horizontal, large ? 30 : 18)
            .frame(height: large ? 54 : 34)
            .background(Color.ember, in: .rect(cornerRadius: large ? 15 : 10))
            .opacity(isEnabled ? 1 : 0.35)
            .modifier(Press(pressed: configuration.isPressed))
    }
}

/// One half of a button like `EmberButton` that has two.
struct EmberHalf: ButtonStyle {
    let edge: HorizontalEdge
    @State private var hovering = false

    func makeBody(configuration: Configuration) -> some View {
        let outer = 15.0, left = edge == .leading ? outer : 0, right = edge == .trailing ? outer : 0
        let shape = UnevenRoundedRectangle(topLeadingRadius: left, bottomLeadingRadius: left, bottomTrailingRadius: right, topTrailingRadius: right)
        configuration.label
            .foregroundStyle(Color(red: 0.12, green: 0.04, blue: 0))
            .frame(height: 54)
            .background(Color.ember, in: shape)
            .brightness(configuration.isPressed ? -0.08 : hovering ? 0.07 : 0)
            .animation(.snappy(duration: 0.15), value: hovering)
            .onHover { hovering = $0 }
            .contentShape(.rect)
    }
}

/// Everything else. Lets the picture behind it shine through.
struct QuietButton: ButtonStyle {
    var large = false
    @Environment(\.isEnabled) private var isEnabled

    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(.system(size: large ? 16 : 13, weight: .semibold))
            .foregroundStyle(.white)
            .padding(.horizontal, large ? 22 : 14)
            .frame(height: large ? 54 : 34)
            .background(.ultraThinMaterial, in: .rect(cornerRadius: large ? 15 : 10))
            .overlay(RoundedRectangle(cornerRadius: large ? 15 : 10).strokeBorder(.white.opacity(0.13)))
            .opacity(isEnabled ? 1 : 0.45)
            .modifier(Press(pressed: configuration.isPressed))
    }
}

private struct Press: ViewModifier {
    let pressed: Bool
    @State private var hovering = false
    @Environment(\.accessibilityReduceMotion) private var still

    func body(content: Content) -> some View {
        content
            .brightness(hovering ? 0.07 : 0)
            .scaleEffect(pressed ? 0.97 : hovering && !still ? 1.02 : 1)
            .animation(.snappy(duration: 0.18), value: hovering)
            .animation(.snappy(duration: 0.12), value: pressed)
            .onHover { hovering = $0 }
            .contentShape(.rect)
    }
}

/// A part of the window comes in: it rises out of a blur, each step a little later than the one before.
struct Arrival: ViewModifier {
    @Environment(\.accessibilityReduceMotion) private var still
    let step: Int
    var from: CGFloat = 24
    let isHere: Bool

    func body(content: Content) -> some View {
        content
            .opacity(isHere ? 1 : 0).blur(radius: isHere || still ? 0 : 9).offset(y: isHere || still ? 0 : from)
            .animation(.smooth(duration: 0.65).delay(Double(step) * 0.07), value: isHere)
    }
}

/// Boxes come in as a wave: they rise and stand up, one shortly after the other. The later ones come together, so nobody waits.
struct Wave: ViewModifier {
    @Environment(\.accessibilityReduceMotion) private var still
    let index: Int
    let isHere: Bool

    func body(content: Content) -> some View {
        let away = !isHere && !still
        content
            .rotation3DEffect(.degrees(away ? -38 : 0), axis: (1, 0, 0), anchor: .bottom, perspective: 0.6)
            .scaleEffect(away ? 0.86 : 1, anchor: .bottom)
            .offset(y: away ? 90 : 0)
            .opacity(isHere ? 1 : 0)
            .animation(.spring(duration: 0.6, bounce: 0.24).delay(Double(min(index, 22)) * 0.022), value: isHere)
    }
}

/// A background that the graphics chip draws, for everything without a picture of its own. See Scenery.swift.
struct Vista: View {
    let look: Scenery.Look
    /// The last few, because the player often goes back and forth.
    @MainActor private static var drawn: [(look: Scenery.Look, picture: CGImage)] = []
    @State private var picture: CGImage?

    var body: some View {
        ZStack {
            Color.night
            if let picture {
                Color.clear.overlay { Image(decorative: picture, scale: 1).resizable().scaledToFill() }.clipped().transition(.opacity)
            }
        }
        .animation(.easeOut(duration: 0.3), value: picture == nil)
        .task(id: look) {
            if let known = Self.drawn.first(where: { $0.look == look }) { return picture = known.picture }
            let new = await Task.detached(priority: .userInitiated) { [look] in Scenery.shared?.picture(of: look, width: 2240, height: 1400) }.value
            guard let new, !Task.isCancelled else { return }
            Self.drawn = Array(([(look, new)] + Self.drawn).prefix(3))
            picture = new
        }
    }
}

/// A window on top of the library: a picture, one headline, one or two sentences and the buttons.
struct Card<Picture: View, Content: View, Buttons: View>: View {
    let title: String
    var text: String?
    var width: CGFloat = 400
    @ViewBuilder let picture: Picture
    @ViewBuilder let content: Content
    @ViewBuilder let buttons: Buttons

    var body: some View {
        VStack(spacing: 0) {
            picture.padding(.bottom, 16)
            Text(title).font(.title(20)).multilineTextAlignment(.center)
            if let text {
                Text(text).font(.system(size: 13)).foregroundStyle(.secondary).multilineTextAlignment(.center).lineSpacing(2)
                    .padding(.top, 8)
            }
            content.padding(.top, 16)
            HStack(spacing: 10) { buttons }.padding(.top, 22)
        }
        .fixedSize(horizontal: false, vertical: true)
        .padding(28)
        .frame(width: width)
        .background(Color.night)
        .preferredColorScheme(.dark)
    }
}

extension Card where Content == EmptyView {
    init(title: String, text: String?, width: CGFloat = 400, @ViewBuilder picture: () -> Picture, @ViewBuilder buttons: () -> Buttons) {
        self.init(title: title, text: text, width: width, picture: picture, content: { EmptyView() }, buttons: buttons)
    }
}

/// A sign in a soft square, where a card has no better picture.
struct Sign: View {
    let name: String
    var body: some View {
        Image(systemName: name).font(.system(size: 26, weight: .semibold)).foregroundStyle(Color.ember)
            .frame(width: 60, height: 60).background(.white.opacity(0.07), in: .rect(cornerRadius: 16))
    }
}

/// Lies over the intro, which the projector shows. Any key or click goes straight to the library.
struct IntroSkip: View {
    let projector: Projector

    var body: some View {
        Color.clear.contentShape(.rect).onTapGesture { projector.skip() }
            .accessibilityElement().accessibilityLabel("Ironveil").accessibilityAddTraits(.isButton).accessibilityAction { projector.skip() }
    }
}

/// The helmet.
struct Helmet: View {
    let size: CGFloat
    var body: some View { Image(nsImage: NSApp.applicationIconImage).resizable().interpolation(.high).frame(width: size, height: size) }
}
