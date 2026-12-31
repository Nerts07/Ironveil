import IronveilCore
import SwiftUI

extension PictureSize {
    var name: String { self == .sharp ? "Retina" : "Original Resolution" }
    var symbol: String { self == .sharp ? "square.grid.4x3.fill" : "square.grid.2x2.fill" }

    func note(forStore: Bool) -> String {
        switch self {
        case .sharp: "Clear and smooth, easy on your eyes."
        case .original: forStore ? "Pixelated. Pick it if games run slowly or don't fit the screen." : "Pixelated, but faster. Pick it if the game runs slowly or doesn't fit the screen."
        }
    }
}

/// Play, with the two screen modes behind the arrow. A click on one only chooses it. Retina is the usual one, so the button
/// names only the other.
struct WaysToPlay: View {
    @Environment(AppModel.self) private var model
    let item: LibraryItem
    let picture: PictureSize
    let isInFront: Bool
    @State private var showsWays = false

    var body: some View {
        HStack(spacing: 1.5) {
            Button { model.play(item) } label: {
                HStack(spacing: 12) {
                    Image(systemName: "play.fill").font(.system(size: 18, weight: .bold))
                    VStack(alignment: .leading, spacing: 0) {
                        Text(item.store.map { "Open \($0)" } ?? "Play").font(.system(size: 18, weight: .bold))
                        if picture == .original { Text(picture.name).font(.system(size: 11, weight: .semibold)).opacity(0.75) }
                    }
                }
                .padding(.leading, 26).padding(.trailing, 22)
            }
            .buttonStyle(EmberHalf(edge: .leading))
            .keyboardShortcut(isInFront && !showsWays ? .defaultAction : nil)
            Button { showsWays.toggle() } label: {
                Image(systemName: "chevron.down").font(.system(size: 14, weight: .heavy)).frame(width: 46)
            }
            .buttonStyle(EmberHalf(edge: .trailing))
            .help("Screen mode")
            .accessibilityLabel("Screen mode")
            .popover(isPresented: $showsWays, arrowEdge: .top) {
                WaysList(item: item, picture: picture) { chosen in
                    withAnimation(.snappy(duration: 0.25)) { model.setPicture(chosen, of: item) }
                    Task {
                        try? await Task.sleep(for: .milliseconds(350))  // long enough to see the mark move
                        showsWays = false
                    }
                }
            }
        }
        .fixedSize()
    }
}

/// Both ways, each with one sentence that says when to take it.
struct WaysList: View {
    let item: LibraryItem
    let picture: PictureSize
    let choose: (PictureSize) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text("Screen mode").font(.system(size: 12, weight: .semibold)).foregroundStyle(.secondary)
                .padding(.horizontal, 12).padding(.top, 4).padding(.bottom, 2)
            ForEach(PictureSize.allCases, id: \.self) { way in
                WayRow(way: way, isChosen: way == picture, note: way.note(forStore: item.store != nil)) { choose(way) }
            }
            if let store = item.store {
                Text("Also for games that you start inside \(store).").font(.system(size: 11)).foregroundStyle(.secondary)
                    .padding(.horizontal, 12).padding(.vertical, 6)
            }
        }
        .padding(8)
        .frame(width: 330)
        .preferredColorScheme(.dark)
    }
}

private struct WayRow: View {
    let way: PictureSize
    let isChosen: Bool
    let note: String
    let action: () -> Void
    @State private var hovering = false

    var body: some View {
        Button(action: action) {
            HStack(spacing: 12) {
                Image(systemName: way.symbol).font(.system(size: 17, weight: .semibold))
                    .foregroundStyle(isChosen ? Color.ember : .white.opacity(0.8))
                    .frame(width: 38, height: 38).background(.white.opacity(0.08), in: .rect(cornerRadius: 10))
                VStack(alignment: .leading, spacing: 2) {
                    Text(way.name).font(.system(size: 14, weight: .semibold))
                    Text(note).font(.system(size: 12)).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 0)
                Image(systemName: "checkmark").font(.system(size: 12, weight: .bold)).foregroundStyle(Color.ember).opacity(isChosen ? 1 : 0)
            }
            .padding(.horizontal, 10).padding(.vertical, 9)
            .background(.white.opacity(hovering ? 0.12 : 0), in: .rect(cornerRadius: 11))
            .contentShape(.rect)
        }
        .buttonStyle(.plain)
        .onHover { hovering = $0 }
        .accessibilityAddTraits(isChosen ? .isSelected : [])
    }
}
