import IronveilCore
import SwiftUI

/// What the games take up, and what can go.
struct StorageView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss
    @State private var space: AppModel.DiskSpace?
    @State private var chosen: Set<DiskCleanup.Item.Kind> = []
    @State private var asks = false
    @State private var freed: Int64?

    /// Files that share their data only give it back together, so this can be more than the sum of the lines.
    private func freed(by items: [DiskCleanup.Item]) -> Int64 { items.reduce(DiskUsage.Files()) { $0 + $1.files }.freed }
    private var total: Int64 { freed(by: (space?.items ?? []).filter { chosen.contains($0.id) }) }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(alignment: .top) {
                VStack(alignment: .leading, spacing: 4) {
                    Text(space?.free.map { size($0) + " free" } ?? "Storage").font(.title(28)).contentTransition(.numericText())
                    Text(freed.map { size($0) + " cleaned up." } ?? "Pick what to clean up. Your games and saves are safe.")
                        .font(.system(size: 13)).foregroundStyle(freed == nil ? Color.secondary : .green)
                }
                Spacer()
                Button("Close", systemImage: "xmark") { dismiss() }
                    .labelStyle(.iconOnly).buttonStyle(.plain).font(.system(size: 14, weight: .bold)).foregroundStyle(.secondary)
                    .padding(6).contentShape(.rect).keyboardShortcut(.cancelAction).disabled(model.isCleaning)
            }
            .padding(.horizontal, 28).padding(.top, 28)
            if let space {
                bar(space).padding(.horizontal, 28).padding(.vertical, 20)
                ScrollView {
                    VStack(spacing: 0) {
                        if space.items.isEmpty {
                            Text("All clean.").font(.system(size: 14, weight: .semibold)).foregroundStyle(.secondary).padding(.vertical, 40)
                        }
                        ForEach(space.items) { item in row(item) }
                        if !space.games.isEmpty {
                            HStack {
                                Text("Games").font(.system(size: 14, weight: .bold))
                                Spacer()
                                Text("Uninstall Steam games in Steam").font(.system(size: 12)).foregroundStyle(.secondary)
                            }
                            .padding(.top, 24).padding(.bottom, 6)
                            ForEach(space.games) { game in
                                HStack {
                                    Text(game.name)
                                    Spacer()
                                    Text(size(game.size)).monospacedDigit().foregroundStyle(.secondary)
                                }
                                .font(.system(size: 13)).padding(.vertical, 7)
                            }
                        }
                    }
                    .padding(.horizontal, 28).padding(.bottom, 20)
                }
                .disabled(model.isCleaning)
                HStack(spacing: 12) {
                    if !space.items.isEmpty {
                        Button(chosen.count == space.items.count ? "Select none" : "Select all") {
                            chosen = chosen.count == space.items.count ? [] : Set(space.items.map(\.id))
                        }
                        .buttonStyle(QuietButton())
                    }
                    if !model.canClean, !model.isCleaning { Text("Close your games and Steam first.").font(.system(size: 12)).foregroundStyle(.secondary) }
                    Spacer()
                    if model.isCleaning { ProgressView().controlSize(.small) }
                    Button(chosen.isEmpty ? "Clean up" : "Clean up \(size(total))") { asks = true }
                        .buttonStyle(EmberButton()).disabled(chosen.isEmpty || !model.canClean)
                }
                .padding(20)
                .background(.white.opacity(0.04))
            } else {
                ProgressView().frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
        .frame(width: 560, height: 640)
        .background(Color.night)
        .preferredColorScheme(.dark)
        .tint(.ember)
        .task { space = await model.measureDisk() }
        .confirmationDialog("Clean up \(size(total))?", isPresented: $asks) {
            Button("Clean Up", role: .destructive) { clean() }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("It is deleted right away, not moved to the Trash. Ironveil gets it back when a game needs it.")
        }
    }

    /// Games and what can go, in proportion.
    private func bar(_ space: AppModel.DiskSpace) -> some View {
        let games = space.games.reduce(0) { $0 + $1.size }, waste = freed(by: space.items), all = max(Double(games + waste), 1)
        return VStack(alignment: .leading, spacing: 10) {
            GeometryReader { place in
                HStack(spacing: 3) {
                    RoundedRectangle(cornerRadius: 5).fill(.white.opacity(0.85)).frame(width: max(place.size.width * Double(games) / all - 3, 4))
                    RoundedRectangle(cornerRadius: 5).fill(Color.ember)
                }
            }
            .frame(height: 14)
            HStack(spacing: 18) {
                legend(.white.opacity(0.85), "Games", games)
                legend(.ember, "Can go", waste)
            }
        }
        .accessibilityElement(children: .combine)
    }

    private func legend(_ color: Color, _ name: String, _ bytes: Int64) -> some View {
        HStack(spacing: 7) {
            Circle().fill(color).frame(width: 8, height: 8)
            Text(name).foregroundStyle(.secondary)
            Text(size(bytes)).monospacedDigit().fontWeight(.semibold)
        }
        .font(.system(size: 12))
    }

    private func row(_ item: DiskCleanup.Item) -> some View {
        let isChosen = chosen.contains(item.id)
        return Button {
            if isChosen { chosen.remove(item.id) } else { chosen.insert(item.id) }
        } label: {
            HStack(spacing: 14) {
                Image(systemName: isChosen ? "checkmark.circle.fill" : "circle").font(.system(size: 20))
                    .foregroundStyle(isChosen ? Color.ember : .white.opacity(0.3))
                VStack(alignment: .leading, spacing: 2) {
                    Text(title(item)).font(.system(size: 14, weight: .semibold))
                    Text(note(item)).font(.system(size: 12)).foregroundStyle(.secondary)
                }
                Spacer()
                Text(item.files.freed == 0 ? "Shared" : size(item.files.freed)).font(.system(size: 13, weight: .medium)).monospacedDigit()
                    .help(item.files.freed == 0 ? "Other files use the same data, so this alone frees nothing." : "")
            }
            .padding(.vertical, 11).contentShape(.rect)
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(isChosen ? .isSelected : [])
    }

    private func clean() {
        let kinds = chosen, expected = total
        Task {
            let done = await model.clean(kinds)
            chosen = []
            let now = await model.measureDisk()
            withAnimation { space = now }
            if done { freed = expected } else { dismiss() }  // another window shows what went wrong
        }
    }

    private func size(_ bytes: Int64) -> String { bytes.formatted(.byteCount(style: .file)) }

    private func title(_ item: DiskCleanup.Item) -> String {
        switch item.id {
        case .shaderCache(let id): "Graphics cache, " + (id == model.steam?.id ? "Steam games" : item.game ?? "")
        case .otherCaches: "Graphics cache, other programs"
        case .wine(.rosetta): "Classic engine"
        case .wine(.native): "New engine"
        case .oldMac: "Player for 32-bit Mac games"
        case .oldVersions: "Old versions"
        case .downloads: "Unfinished downloads"
        case .steamReports: "Steam's error reports"
        }
    }

    private func note(_ item: DiskCleanup.Item) -> String {
        switch item.id {
        case .shaderCache: "Comes back as you play. May stutter at first."
        case .otherCaches: "Not from a game in your library."
        case .wine(.rosetta): "Not in use. 257 MB to get it back."
        case .wine(.native): "Not in use. 185 MB to get it back."
        case .oldMac: "Not in use. 17 MB to get it back."
        case .oldVersions: "Left over from updates."
        case .downloads: "They start over when needed."
        case .steamReports: "Nobody needs them."
        }
    }
}
