import SwiftUI

/// What may move in Ironveil's window. Each can be turned off without the others.
struct Motion: Equatable {
    var intro = true
    var background = true
    var transitions = true

    /// On, until the player has turned something off.
    static var saved: Motion {
        func isOn(_ key: String) -> Bool { UserDefaults.standard.object(forKey: key) as? Bool ?? true }
        return Motion(intro: isOn("showsIntro"), background: isOn("movesBackground"), transitions: isOn("showsTransitions"))
    }

    func save() {
        UserDefaults.standard.set(intro, forKey: "showsIntro")
        UserDefaults.standard.set(background, forKey: "movesBackground")
        UserDefaults.standard.set(transitions, forKey: "showsTransitions")
    }
}

/// The settings of Ironveil itself. Those of a game are in its options.
struct SettingsView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss
    @Environment(\.accessibilityReduceMotion) private var still

    var body: some View {
        @Bindable var model = model
        VStack(alignment: .leading, spacing: 0) {
            HStack(alignment: .top) {
                VStack(alignment: .leading, spacing: 4) {
                    Text("Settings").font(.title(28)).accessibilityAddTraits(.isHeader)
                    Text("For Ironveil and all your games.").font(.system(size: 13)).foregroundStyle(.secondary)
                }
                Spacer()
                Button("Close", systemImage: "xmark") { dismiss() }
                    .labelStyle(.iconOnly).buttonStyle(.plain).font(.system(size: 14, weight: .bold)).foregroundStyle(.secondary)
                    .padding(6).contentShape(.rect).keyboardShortcut(.cancelAction)
            }
            .padding(.bottom, 14)
            Row("Windows mouse", "In games, the mouse moves evenly and each wheel notch counts once. On a trackpad, a short swipe is one step.", $model.windowsMouse)
            if model.windowsMouse {
                VStack(alignment: .leading, spacing: 0) {
                    VStack(alignment: .leading, spacing: 10) {
                        Label2("Long swipes on the trackpad", "How fast the steps follow each other in Windows games.")
                        Choices(options: [(0, "Slow"), (1, "Normal"), (2, "Fast")], value: $model.trackpadPace)
                    }
                    .padding(.vertical, 13)
                    Line()
                    Row("Invert trackpad", model.invertsTrackpad ? "Fingers up is wheel down." : "Fingers up is wheel up.", $model.invertsTrackpad)
                }
                .padding(.leading, 20)
            }
            HStack {
                Label2("Ironveil Mouse", model.mouseProblem ?? "A steady wheel and exact movement in every other game and app, too. An app of its own.")
                Spacer(minLength: 16)
                if let share = model.mouseDownload {
                    ProgressView(value: share).frame(width: 80)
                } else {
                    Button(model.mouseApp == nil ? "Get" : "Open") { model.openMouseApp() }.buttonStyle(QuietButton())
                }
            }
            .padding(.vertical, 13)
            .onAppear { model.findMouseApp() }
            Line()
            Row("Intro", "The short film when Ironveil opens.", $model.motion.intro)
            Row("Moving background", "Turning wheels, light, sparks and smoke. Off saves battery.", $model.motion.background)
            Row("Transitions", "Fades, slides and waves when you choose a game or open a page.", $model.motion.transitions)
            if still {
                Text("“Reduce motion” is on in macOS, so the intro and the background rest anyway.")
                    .font(.system(size: 12)).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true).padding(.top, 14)
            }
        }
        .padding(28)
        .frame(width: 440)
        .background(Color.night)
        .preferredColorScheme(.dark)
        .tint(.ember)
    }
}
