import Foundation

/// The script that starts one of Valve's old Mac games, such as hl.sh for Half-Life. It sets variables, looks for the
/// game's program beside itself, and starts it again when the game asks for that, for example after a new resolution.
///
/// macOS refuses that program. So the shell gets the text of the script with 32Silicon in front of the program, and the
/// file stays as Valve made it. Any other script is refused, because Ironveil runs games and not just any commands.
struct StartScript {
    /// The variable that names 32Silicon while the script runs. The path has spaces, so it cannot stand in the text.
    static let playerVariable = "IRONVEIL_PLAYER"
    /// The variable with the libraries that macOS shall load into it. macOS hides its own variable for that from the shell.
    static let librariesVariable = "IRONVEIL_LIBRARIES"
    private static let largest = 65_536  // bytes. Valve's have up to 3 KB

    /// What the shell runs.
    let text: String

    init(_ url: URL) throws {
        let name = url.lastPathComponent
        guard let file = try? FileHandle(forReadingFrom: url) else { throw IronveilError.fileMissing(path: url.path) }
        defer { try? file.close() }
        guard let data = try? file.read(upToCount: Self.largest + 1), data.count <= Self.largest,
              data.starts(with: Data("#!".utf8)), let script = String(data: data, encoding: .utf8)
        else { throw IronveilError.unknownScript(name: name) }

        // Older scripts have no quotes around the last word. Lines that start a debugger look different and stay.
        let start = #/(\s*)\$\{(?:GAME_)?DEBUGGER\}\s+("\$\{GAMEROOT\}"/\$\{GAMEEXE\}\s+(?:"\$@"|\$@))\s*/#
        var lines = script.components(separatedBy: "\n")
        let starts = lines.indices.filter { lines[$0].wholeMatch(of: start) != nil }
        let programs = lines.compactMap { $0.wholeMatch(of: /\s*GAMEEXE=(\w+)\s*/).map { String($0.1) } }
        guard starts.count == 1, let match = lines[starts[0]].wholeMatch(of: start), let first = programs.first
        else { throw IronveilError.unknownScript(name: name) }
        lines[starts[0]] = "\(match.1)DYLD_INSERT_LIBRARIES=\"$\(Self.librariesVariable)\" \"$\(Self.playerVariable)\" \(match.2)"
        text = lines.joined(separator: "\n")

        // One script serves Mac and Linux, so it names a program for each. Only the Mac's can be read here.
        let folder = url.deletingLastPathComponent()
        let headers = programs.compactMap { program -> MacAppInfo? in
            guard let file = try? FileHandle(forReadingFrom: folder.appending(path: program)) else { return nil }
            defer { try? file.close() }
            return (try? file.read(upToCount: 4096)).flatMap { try? MachOInspector.header($0, name: program) }
        }
        guard let header = headers.first(where: { !$0.isScript }) else { throw IronveilError.damagedProgram(name: first) }
        guard try MachOInspector.kind(of: header, name: name) == .oldMac else { throw IronveilError.modernMacApp(name: name) }
    }
}
