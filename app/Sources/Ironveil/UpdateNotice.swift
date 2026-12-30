import IronveilCore
import SwiftUI

/// Says that there is a newer Ironveil. It lies in a corner, so the player can go on without an answer.
struct UpdateNotice: View {
    @Environment(AppModel.self) private var model
    let release: Release

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack(spacing: 12) {
                Helmet(size: 44)
                VStack(alignment: .leading, spacing: 3) {
                    Text("Ironveil \(release.version.description) is here").font(.title(15))
                    Text(line).font(.system(size: 12)).foregroundStyle(.secondary)
                }
            }
            if !release.notes.isEmpty, model.updating == nil {
                Text(notes).font(.system(size: 13)).foregroundStyle(.white.opacity(0.8)).lineSpacing(2).lineLimit(8)
            }
            switch model.updating {
            case nil:
                HStack(spacing: 10) {
                    Button("Later") { model.hidesUpdate = true }.buttonStyle(QuietButton())
                    Button("Update") { model.installUpdate() }.buttonStyle(EmberButton()).disabled(!model.canClean)
                }
                .frame(maxWidth: .infinity, alignment: .trailing)
            case .downloading(let share): ProgressView(value: share)
            case .installing: ProgressView().progressViewStyle(.linear)
            }
        }
        .padding(18)
        .frame(width: 340, alignment: .leading)
        .background(Color.night, in: .rect(cornerRadius: 16))
        .overlay(RoundedRectangle(cornerRadius: 16).strokeBorder(.white.opacity(0.13)))
        .shadow(color: .black.opacity(0.5), radius: 20, y: 8)
        .accessibilityElement(children: .contain)
        .onAppear { AccessibilityNotification.Announcement("Ironveil \(release.version.description) is here").post() }
    }

    private var line: String {
        switch model.updating {
        case .downloading(let share): "Downloading  \(Int(share * 100))%"
        case .installing: "Almost done"
        case nil where !model.running.isEmpty: "Close your games and Steam first."
        case nil where !model.canClean: "Ready when the other work is done."
        case nil: "Ironveil restarts by itself."
        }
    }

    /// GitHub's notes may have bold words and links.
    private var notes: AttributedString {
        (try? AttributedString(markdown: release.notes, options: .init(interpretedSyntax: .inlineOnlyPreservingWhitespace)))
            ?? AttributedString(release.notes)
    }
}
