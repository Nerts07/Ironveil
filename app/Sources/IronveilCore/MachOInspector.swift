import Foundation

/// What Ironveil needs to know about a Mac app before running it. Reading it never runs any of its code.
public struct MacAppInfo: Sendable, Equatable {
    public enum Processor: Sendable, Hashable {
        case intel32, intel64, arm64, powerPC
        case other(UInt32)
    }

    /// The processors the program has code for. Empty when it is a script.
    public var processors: Set<Processor>
    public var isScript = false
    /// The app's picture, as a complete .icns file.
    public var icon: Data?
}

/// Reads the Mach-O format, which is the layout of Mac programs. One file can hold code for several processors.
/// The input is untrusted, so every read is checked against the size of the file.
public enum MachOInspector {
    /// `app` is the folder that Finder shows as one app.
    public static func inspect(_ app: URL) throws -> MacAppInfo {
        let name = app.lastPathComponent
        guard FileManager.default.fileExists(atPath: app.path) else { throw IronveilError.fileMissing(path: app.path) }
        let contents = app.appending(path: "Contents", directoryHint: .isDirectory)
        guard let data = try? Data(contentsOf: contents.appending(path: "Info.plist")),
              let info = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any]
        else { throw IronveilError.notMacGame(name: name) }

        let program = info["CFBundleExecutable"] as? String ?? app.deletingPathExtension().lastPathComponent
        // The name comes from the app, so it must not lead to a file somewhere else.
        guard !program.contains("/"), let file = try? FileHandle(forReadingFrom: contents.appending(path: "MacOS/\(program)"))
        else { throw IronveilError.notMacGame(name: name) }
        defer { try? file.close() }
        var result = try header(try file.read(upToCount: 4096) ?? Data(), name: name)
        result.icon = icon(named: info["CFBundleIconFile"] as? String, in: contents)
        return result
    }

    /// Reads the beginning of a program.
    static func header(_ data: Data, name: String) throws -> MacAppInfo {
        let bytes = ByteReader(data)
        if bytes.bytes(0, 2) == Data("#!".utf8) { return MacAppInfo(processors: [], isScript: true) }
        // The first four bytes tell the kind of file and the order of its bytes.
        switch bytes.u32(0) {
        case 0xfeed_face, 0xfeed_facf:  // one processor, Intel or ARM
            guard let type = bytes.u32(4) else { throw IronveilError.damagedProgram(name: name) }
            return MacAppInfo(processors: [processor(type)])
        case 0xcefa_edfe, 0xcffa_edfe:  // one processor, PowerPC
            guard let type = bytes.u32(4)?.byteSwapped else { throw IronveilError.damagedProgram(name: name) }
            return MacAppInfo(processors: [processor(type)])
        case 0xbeba_feca:  // several processors
            // Java's files begin the same way. Their next number is a version, which is far higher.
            guard let count = bytes.u32(4)?.byteSwapped, count > 0, count < 32 else {
                throw IronveilError.notMacGame(name: name)
            }
            let types = (0..<Int(count)).compactMap { bytes.u32(8 + $0 * 20)?.byteSwapped }
            guard types.count == count else { throw IronveilError.damagedProgram(name: name) }
            return MacAppInfo(processors: Set(types.map(processor)))
        default:
            throw IronveilError.notMacGame(name: name)
        }
    }

    /// Throws a message the player can act on when Ironveil cannot or need not run this app.
    public static func checkSupported(_ info: MacAppInfo, name: String) throws {
        if info.isScript { throw IronveilError.scriptApp(name: name) }
        if info.processors.contains(.intel64) || info.processors.contains(.arm64) {
            throw IronveilError.modernMacApp(name: name)
        }
        if info.processors.contains(.intel32) { return }
        throw info.processors.contains(.powerPC)
            ? IronveilError.powerPCApp(name: name) : IronveilError.notMacGame(name: name)
    }

    private static func processor(_ type: UInt32) -> MacAppInfo.Processor {
        switch type {
        case 7: .intel32
        case 0x0100_0007: .intel64
        case 0x0100_000c: .arm64
        case 18, 0x0100_0012: .powerPC
        default: .other(type)
        }
    }

    private static func icon(named name: String?, in contents: URL) -> Data? {
        guard let name, !name.contains("/") else { return nil }
        let file = name.lowercased().hasSuffix(".icns") ? name : name + ".icns"
        return try? Data(contentsOf: contents.appending(path: "Resources/\(file)"))
    }
}
