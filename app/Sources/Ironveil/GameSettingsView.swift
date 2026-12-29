import IronveilCore
import SwiftUI

struct GameSettingsView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss
    let game: Game
    let remove: () -> Void

    @State private var name: String
    @State private var frameCap: Int?
    @State private var arguments: String
    @State private var fasterLights: Bool
    @State private var sharpPicture: Bool
    @State private var lessLag: Bool
    @State private var storage: AppModel.Storage?

    init(game: Game, remove: @escaping () -> Void) {
        self.game = game
        self.remove = remove
        _name = State(initialValue: game.name)
        _frameCap = State(initialValue: game.settings.frameCap)
        _arguments = State(initialValue: game.settings.arguments.joined(separator: " "))
        _fasterLights = State(initialValue: game.settings.fasterLights)
        _sharpPicture = State(initialValue: game.settings.sharpPicture)
        _lessLag = State(initialValue: game.settings.lessLag)
    }

    var body: some View {
        VStack(spacing: 0) {
            Form {
                Section {
                    TextField("Name", text: $name)
                    if game.kind != .oldMac {
                        Picker("Frame rate", selection: $frameCap) {
                            Text("30, longest battery life").tag(Int?.some(30))
                            Text("60, recommended").tag(Int?.some(60))
                            Text("120").tag(Int?.some(120))
                            Text("Match the display").tag(Int?.none)
                        }
                        Toggle(isOn: $lessLag) {
                            Text("Less input lag")
                            Text(lessLagNote)
                        }
                        Toggle(isOn: $sharpPicture) {
                            Text("Sharp picture")
                            Text(sharpPictureNote)
                        }
                        Toggle(isOn: $fasterLights) {
                            Text("Faster lights")
                            Text(fasterLightsNote)
                        }
                    }
                    TextField("Start options", text: $arguments, prompt: Text(game.kind == .steam ? "-silent" : "-windowed"))
                } footer: {
                    Text("Changes apply the next time the game starts. " + frameRateNote)
                        .foregroundStyle(.secondary)
                        .multilineTextAlignment(.leading)
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
                Section("Disk space") {
                    LabeledContent(
                        storageName, value: text(storage?.saves))
                    LabeledContent("Shader cache") {
                        Text(text(storage?.shaderCache))
                        Button("Clear") {
                            model.clearShaderCache(game)
                            Task { storage = await model.storage(of: game) }
                        }
                        .disabled(model.running.contains(game.id) || storage?.shaderCache ?? 0 == 0)
                    }
                }
            }
            .formStyle(.grouped)
            HStack {
                Button("Make Mac App") { model.makeShortcut(game) }
                    .help("Add \(game.name) to Spotlight and the Applications folder in your home folder")
                Button("Remove…", role: .destructive, action: remove)
                Spacer()
                Button("Cancel", role: .cancel) { dismiss() }.keyboardShortcut(.cancelAction)
                Button("Save") {
                    save()
                    dismiss()
                }
                .keyboardShortcut(.defaultAction)
            }
            .padding([.horizontal, .bottom], 20)
        }
        .frame(width: 480, height: game.kind == .oldMac ? 410 : 600)
        .task { storage = await model.storage(of: game) }
    }

    private var storageName: String {
        switch game.kind {
        case .windows: "Windows drive and saves"
        case .oldMac: "Settings and saves"
        case .steam: "Steam, its games and saves"
        }
    }

    private var frameRateNote: String {
        switch game.kind {
        case .windows:
            "The frame rate limit works for DirectX 10, 11 and 12. Older games follow their own settings, so turn on VSync in them to save battery."
                + (game.usesUnrealEngine ? " Ironveil leaves out this game's loading picture, because it can freeze there." : "")
        case .steam:
            "The frame rate limit holds for all games in Steam that use DirectX 10, 11 or 12. The start option -silent opens Steam without its large window."
        case .oldMac:
            "Ironveil cannot limit the frame rate of old Mac games. Turn on VSync in the game to save battery, and do not leave it running behind other windows, where macOS lets it draw faster."
        }
    }

    private var lessLagNote: String {
        "Mouse, keyboard and controllers react faster in DirectX 10, 11 and 12. "
            + (game.kind == .steam ? "Holds for all games in Steam. " : "")
            + "Turn it off if a game stutters."
    }

    private var sharpPictureNote: String {
        "Uses every pixel of a Retina display. "
            + (game.kind == .steam ? "Holds for Steam and all of its games. " : "")
            + "If a game gets slow, choose a lower resolution in the game."
    }

    private var fasterLightsNote: String {
        "Helps some DirectX 12 games in places with many lights. "
            + (game.kind == .steam ? "Holds for all games in Steam. " : "")
            + "Turn it off if light or shadows look wrong."
    }

    private func text(_ bytes: Int64?) -> String {
        bytes.map { $0.formatted(.byteCount(style: .file)) } ?? "Measuring"
    }

    private func save() {
        var changed = game
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
        if !trimmed.isEmpty { changed.name = trimmed }
        changed.settings.frameCap = frameCap
        changed.settings.fasterLights = fasterLights
        changed.settings.sharpPicture = sharpPicture
        changed.settings.lessLag = lessLag
        // Quotes keep a value with spaces together, as they do in a Windows shortcut.
        changed.settings.arguments = arguments.matches(of: /"([^"]*)"|(\S+)/).map { String($0.1 ?? $0.2 ?? "") }
        model.update(changed)
    }
}
