import IronveilCore
import SwiftUI

/// Every game at once, with a search. For libraries that do not fit on the shelf.
struct AllGames: View {
    @Environment(AppModel.self) private var model
    @Environment(Dragging.self) private var dragging
    let close: () -> Void
    let showOptions: (LibraryItem) -> Void
    let remove: (Game) -> Void
    @State private var width: CGFloat = 1000
    @State private var isHere = false
    @FocusState private var typing: Bool

    private static let gap: CGFloat = 20
    private var words: String { model.search.trimmingCharacters(in: .whitespaces) }

    /// A search looks through all games, whichever tab is open.
    private var found: [LibraryItem] {
        words.isEmpty ? model.items : model.items(in: .all).filter { $0.name.localizedStandardContains(words) }
    }

    var body: some View {
        @Bindable var model = model
        let found = found, shown = dragging.shown(found)
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 12) {
                Text("Your games").font(.title(34)).accessibilityAddTraits(.isHeader)
                    .modifier(Arrival(step: 0, isHere: isHere))
                Spacer()
                HStack(spacing: 8) {
                    Image(systemName: "magnifyingglass").font(.system(size: 13, weight: .bold)).foregroundStyle(.white.opacity(0.6))
                    TextField("Search", text: $model.search).textFieldStyle(.plain).font(.system(size: 14)).focused($typing)
                        .onSubmit { if let first = found.first { open(first) } }
                    if !model.search.isEmpty {
                        Button("Clear", systemImage: "xmark.circle.fill") { model.search = "" }.labelStyle(.iconOnly).buttonStyle(.plain).foregroundStyle(.white.opacity(0.6))
                    }
                }
                .padding(.horizontal, 14).frame(width: isHere ? 260 : 96, height: 38)  // it grows out of the button that opened it
                .background(.white.opacity(0.09), in: .rect(cornerRadius: 11))
                .overlay(RoundedRectangle(cornerRadius: 11).strokeBorder(.white.opacity(typing ? 0.35 : 0.13)))
                Button("Close", systemImage: "xmark", action: close).labelStyle(.iconOnly).buttonStyle(QuietButton())
            }
            .padding(.horizontal, 44).padding(.top, 58)
            TabBar(isOnPage: true).padding(.horizontal, 41).padding(.top, 14).opacity(words.isEmpty ? 1 : 0.5)
                .modifier(Arrival(step: 1, isHere: isHere))
            if shown.isEmpty {
                Group {
                    if words.isEmpty { EmptyTab(tab: model.tab) } else { Text("No game is called “\(words)”.").font(.system(size: 15)).foregroundStyle(.secondary) }
                }
                .padding(44).frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
            } else {
                grid(found, shown)
            }
        }
        .background { Color.night.opacity(0.45) }
        .onExitCommand { if model.search.isEmpty { close() } else { model.search = "" } }
        .onChange(of: model.showsAll, initial: true) { _, shows in
            guard shows else { return }
            typing = true
            withAnimation(.spring(duration: 0.5, bounce: 0.18)) { isHere = true }
        }
    }

    private func grid(_ found: [LibraryItem], _ shown: [LibraryItem]) -> some View {
        ScrollViewReader { reader in
            ScrollView {
                LazyVGrid(columns: [GridItem(.adaptive(minimum: Cover.width, maximum: Cover.width), spacing: Self.gap)], alignment: .leading, spacing: Self.gap) {
                    ForEach(Array(shown.enumerated()), id: \.element.id) { index, item in
                        GameBox(
                            item: item, isSelected: false, items: found, canSort: words.isEmpty, open: { open(item) },
                            showOptions: { item in
                                open(item)
                                showOptions(item)
                            }, remove: remove
                        )
                        .modifier(Wave(index: index, isHere: isHere))
                        .id(item.id)
                    }
                }
                .padding(.horizontal, 44).padding(.top, 20).padding(.bottom, 60)
                .animation(.smooth(duration: 0.3), value: shown.map(\.id))
            }
            .scrollIndicators(.automatic)
            .onGeometryChange(for: CGFloat.self) { $0.size.width } action: { width = $0 }
            .modifier(EdgeScroll(items: shown, axis: .vertical, step: max(1, Int((width - 88 + Self.gap) / (Cover.width + Self.gap)))) { reader.scrollTo($0, anchor: $1) })
        }
        .mask(LinearGradient(stops: [.init(color: .clear, location: 0), .init(color: .black, location: 0.03), .init(color: .black, location: 1)], startPoint: .top, endPoint: .bottom))
    }

    private func open(_ item: LibraryItem) {
        if !model.items.contains(where: { $0.id == item.id }) { model.tab = .all }
        model.selection = item.id
        close()
    }
}
