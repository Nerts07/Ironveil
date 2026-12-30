import Foundation

/// Why a game ended by itself, as far as macOS or the game says.
public enum EndReason: Equatable, Sendable {
    /// macOS ends a program that opens the microphone or the camera when the app behind it gives no reason for that. The app
    /// behind a game is Ironveil. The word is Apple's, such as "Microphone".
    case privacy(String)
    /// macOS ends large programs when it runs out of memory.
    case memory
    /// Windows' number for an error, for example C0000005.
    case crash(UInt32)
    case unknown(Int32)

    /// How long after its start an end without a known reason is worth a message. Many games end with a strange number.
    public static let early = 60.0

    /// Looks in the log of macOS, which takes a few seconds. `names` are those that the game's process may have, because the
    /// older Wine runs under the name of the game. Returns nil when there is nothing to tell the player.
    public static func find(status: Int32, started: Date, ended: Date, names: [String], early: Double = Self.early) async -> EndReason? {
        guard status != 0 else { return nil }
        try? await Task.sleep(for: .seconds(1))  // the log is written a moment later
        if let reason = reason(inLog: await log(from: ended.addingTimeInterval(-10), to: ended.addingTimeInterval(1)), names: names) { return reason }
        // Windows' errors begin with C, which is a negative number here.
        if status < 0 { return .crash(UInt32(bitPattern: status)) }
        return ended.timeIntervalSince(started) < early ? .unknown(status) : nil
    }

    private static func log(from begin: Date, to end: Date) async -> String {
        let file = FileManager.default.temporaryDirectory.appending(path: "ironveil-log-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: file) }
        guard FileManager.default.createFile(atPath: file.path, contents: nil), let output = try? FileHandle(forWritingTo: file) else { return "" }
        let wanted = """
            (subsystem == "com.apple.TCC" AND eventMessage CONTAINS "without a usage description") OR \
            (process == "kernel" AND eventMessage CONTAINS "memorystatus: killing" AND NOT eventMessage CONTAINS "idle")
            """
        _ = try? await Tool.run(
            URL(filePath: "/usr/bin/log"),
            ["show", "--style", "ndjson", "--start", "@\(Int(begin.timeIntervalSince1970))", "--end", "@\(Int(end.timeIntervalSince1970.rounded(.up)))",
             "--predicate", wanted], output: output)
        try? output.close()
        return (try? String(contentsOf: file, encoding: .utf8)) ?? ""
    }

    static func reason(inLog text: String, names: [String]) -> EndReason? {
        struct Line: Decodable {
            let eventMessage: String?
            let processImagePath: String?
        }
        // The kernel cuts long names.
        func isGame(_ name: String) -> Bool { name.hasPrefix("wine") || name.count > 3 && names.contains { $0.count > 3 && ($0.hasPrefix(name) || name.hasPrefix($0)) } }
        for line in text.split(separator: "\n") {
            guard let entry = try? JSONDecoder().decode(Line.self, from: Data(line.utf8)), let message = entry.eventMessage else { continue }
            if let key = message.firstMatch(of: /NS(\w+)UsageDescription/),
               isGame(URL(filePath: entry.processImagePath ?? "").lastPathComponent) { return .privacy(String(key.1)) }
            if let process = message.firstMatch(of: /memorystatus: killing\S* pid \d+ \[(.+?)\]/), isGame(String(process.1)) { return .memory }
        }
        return nil
    }

    /// What happened and what to do. Whether another Wine can help is also said by `mayBeWine`.
    public var message: String {
        switch self {
        case .privacy(let what):
            "macOS closed it because it wanted your \(Self.words(what)). That is Ironveil's mistake, not yours. Turn that off in the game for now, for example voice chat."
        case .memory:
            "Your Mac ran out of memory. Close other apps, the browser first, and choose lower textures in the game."
        case .crash(0xC000_0135), .crash(0xC000_0139):
            "One of its files is missing. In Steam, open the game's Properties, then Installed Files, and let Steam verify them."
        case .crash(let code):
            "It crashed (error \(String(code, radix: 16, uppercase: true))). Try again. If it keeps happening, switch the engine."
        case .unknown(let status):
            "It stopped with code \(status) and gave no reason. If you closed it yourself, all is well."
        }
    }

    public var mayBeWine: Bool {
        switch self {
        case .privacy, .memory, .crash(0xC000_0135), .crash(0xC000_0139): false
        case .crash, .unknown: true
        }
    }

    /// "SpeechRecognition" becomes "speech recognition".
    private static func words(_ name: String) -> String {
        name.replacing(/([a-z])([A-Z])/) { "\($0.1) \($0.2)" }.lowercased()
    }
}

/// The end of a game in Steam, from Steam's own log about its games.
public struct SteamGameEnd: Equatable, Sendable {
    public let id: String
    public let started: Date
    public let ended: Date
    /// 0 when all of its programs ended well.
    public let status: Int32

    /// Reads `gameprocess_log.txt`. Steam notes every program of a game there, with the number that it ended with.
    /// `running` are the numbers of the games that have not ended yet.
    /// `programs` are Windows' numbers of what still runs of each game.
    static func read(_ text: String) -> (ends: [SteamGameEnd], running: Set<String>, programs: [String: Set<String>]) {
        let format = DateFormatter()
        format.locale = Locale(identifier: "en_US_POSIX")
        format.dateFormat = "yyyy-MM-dd HH:mm:ss"
        var started: [String: Date] = [:], helpers: Set<String> = [], codes: [String: [Int32]] = [:], ends: [SteamGameEnd] = []
        var programs: [String: Set<String>] = [:]
        for line in text.split(whereSeparator: \.isNewline) {
            guard let time = line.firstMatch(of: /^\[([\d\- :]{19})\]/).flatMap({ format.date(from: String($0.1)) }) else { continue }
            if let new = line.firstMatch(of: /AppID (\d+) adding PID (\d+) as a tracked process (.*)/) {
                started[String(new.1)] = started[String(new.1)] ?? time
                programs[String(new.1), default: []].insert(String(new.2))
                // Steam starts this beside a game to send a report, also when the game goes on.
                if new.3.contains("steamerrorreporter") { helpers.insert(String(new.2)) } else { helpers.remove(String(new.2)) }
            } else if let old = line.firstMatch(of: /AppID (\d+) no longer tracking PID (\d+), exit code (-?\d+)/) {
                programs[String(old.1)]?.remove(String(old.2))
                if !helpers.contains(String(old.2)) { codes[String(old.1), default: []].append(Int32(truncatingIfNeeded: Int(old.3) ?? 0)) }
            } else if let gone = line.firstMatch(of: /Remove (\d+) from running list/) {
                let id = String(gone.1), all = codes.removeValue(forKey: id) ?? []
                programs[id] = nil
                guard let start = started.removeValue(forKey: id) else { continue }
                // An error of Windows says more than the number of a launcher that waited for the game.
                ends.append(SteamGameEnd(id: id, started: start, ended: time, status: all.first { $0 < 0 } ?? all.first { $0 != 0 } ?? 0))
            }
        }
        return (ends, Set(started.keys), programs)
    }
}
