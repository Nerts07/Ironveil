import Foundation

/// The buttons of a controller, with the names that SDL has for them. SDL is the free library with which Wine reads controllers.
public enum PadButton: String, Codable, CaseIterable, Sendable, CodingKeyRepresentable {
    case a, b, x, y
    case leftshoulder, rightshoulder, lefttrigger, righttrigger, leftstick, rightstick, back, start
    case dpup, dpdown, dpleft, dpright
}

/// What the player has changed. It holds for every controller and every Windows game.
public struct ControllerLayout: Codable, Equatable, Sendable {
    /// Buttons that work as another one. Always complete swaps, so no button gets lost.
    private var works: [PadButton: PadButton] = [:]
    public var swapsSticks = false
    /// Pushing the right stick up then looks down, as in a plane.
    public var flipsCamera = false

    public init() {}

    public var isUsual: Bool { self == ControllerLayout() }

    /// What this button does in a game.
    public func function(of button: PadButton) -> PadButton { works[button] ?? button }

    /// Lets a button work as another one. The one that did so before takes over the old function.
    public mutating func set(_ button: PadButton, to function: PadButton) {
        guard let other = PadButton.allCases.first(where: { self.function(of: $0) == function }) else { return }
        let old = self.function(of: button)
        works[other] = other == old ? nil : old
        works[button] = button == function ? nil : function
    }

    /// Changes one of SDL's descriptions of a controller, for example `030000005e040000…,Xbox Controller,a:b0,b:b1,leftx:a0,…`.
    /// Each part names a function, and then the place on the controller that it comes from.
    public func applied(to mapping: String) -> String {
        let parts = mapping.split(separator: ",", omittingEmptySubsequences: true).map(String.init)
        guard parts.count > 2 else { return mapping }
        let fields = parts.dropFirst(2).map { part -> String in
            guard let colon = part.firstIndex(of: ":") else { return part }
            var name = String(part[..<colon]), place = String(part[part.index(after: colon)...])
            if let button = PadButton(rawValue: name) { name = function(of: button).rawValue }
            // An axis can be described by halves: "+leftx".
            let half = name.first.flatMap { "+-".contains($0) ? String($0) : nil } ?? ""
            var axis = String(name.dropFirst(half.count))
            if swapsSticks, let other = ["leftx": "rightx", "rightx": "leftx", "lefty": "righty", "righty": "lefty"][axis] { axis = other }
            if flipsCamera, axis == "righty" {
                if half.isEmpty {
                    place = place.hasSuffix("~") ? String(place.dropLast()) : place + "~"
                } else {
                    return (half == "+" ? "-" : "+") + axis + ":" + place
                }
            }
            return half + axis + ":" + place
        }
        return (parts.prefix(2) + fields).joined(separator: ",") + ","
    }
}

/// Keeps the layout, and hands it to the games.
public struct ControllerStore: Sendable {
    private struct File: Codable {
        var layout = ControllerLayout()
        /// SDL's description of each controller that was ever connected, by SDL's number for it.
        var known: [String: String] = [:]
    }

    private let paths: AppPaths
    private var url: URL { paths.root.appending(path: "controller.json") }

    public init(paths: AppPaths) { self.paths = paths }

    public var layout: ControllerLayout { read().layout }

    public func save(_ layout: ControllerLayout) throws {
        var file = read()
        file.layout = layout
        try write(file)
    }

    private func read() -> File { (try? JSONDecoder().decode(File.self, from: Data(contentsOf: url))) ?? File() }

    private func write(_ file: File) throws {
        try FileManager.default.createDirectory(at: paths.root, withIntermediateDirectories: true)
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        try encoder.encode(file).write(to: url, options: .atomic)
    }

    /// What Wine's programs need for a changed layout, or nothing. Asks for the controllers that are connected now, and also knows
    /// earlier ones, so that a controller can be connected later.
    func environment(for runtime: Runtime, helper: URL? = Self.bundledHelper()) async -> [String: String] {
        guard !read().layout.isUsual else { return [:] }
        await learn(from: runtime, helper: helper)
        let file = read()
        return file.known.isEmpty ? [:] : ["SDL_GAMECONTROLLERCONFIG": Self.text(for: file.known.values.sorted(), layout: file.layout)]
    }

    /// SDL reads one controller from each line. Wine then takes the whole text for a single one, which is the first. So that is one
    /// that does not exist.
    static func text(for mappings: [String], layout: ControllerLayout) -> String {
        (["ffffffffffffffffffffffffffffffff,Ironveil,a:b0,"] + mappings.map(layout.applied)).joined(separator: "\n")
    }

    /// Notes how SDL describes the controllers that are connected now. SDL is a part of each Wine, and other versions can have other
    /// numbers for the same controller.
    public func learn(from runtime: Runtime, helper: URL? = Self.bundledHelper()) async {
        guard let helper, let library = runtime.controllerLibrary else { return }
        let output = FileManager.default.temporaryDirectory.appending(path: "ironveil-controllers-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: output) }
        guard FileManager.default.createFile(atPath: output.path, contents: nil), let handle = try? FileHandle(forWritingTo: output) else { return }
        // The older Wine is made for Intel Macs, and so is its library.
        let kind = runtime.isARM ? "-arm64" : "-x86_64"
        let status = try? await Tool.run(
            URL(filePath: "/usr/bin/arch"), [kind, helper.path, library.path], environment: CleanEnvironment.base(), output: handle)
        try? handle.close()
        guard status == 0, let text = try? String(contentsOf: output, encoding: .utf8) else { return }
        var file = read()
        let before = file.known
        for line in text.split(separator: "\n") {
            guard let comma = line.firstIndex(of: ","), line[..<comma].count == 32, line[..<comma].allSatisfy(\.isHexDigit) else { continue }
            file.known[String(line[..<comma])] = String(line)
        }
        if file.known != before { try? write(file) }
    }

    /// Built from tools/controllers.c.
    public static func bundledHelper(environment: [String: String] = ProcessInfo.processInfo.environment) -> URL? {
        environment["IRONVEIL_CONTROLLERS"].map { URL(filePath: $0) } ?? Bundle.main.url(forResource: "controllers", withExtension: nil)
    }
}

extension Runtime {
    /// The SDL that this Wine uses.
    var controllerLibrary: URL? {
        ["lib/external", "lib"].map { wineRoot.appending(path: "\($0)/libSDL2-2.0.0.dylib") }.first { FileManager.default.fileExists(atPath: $0.path) }
    }
}
