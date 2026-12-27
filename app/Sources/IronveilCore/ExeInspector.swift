import Foundation

/// What Ironveil needs to know about an .exe before running it. Reading it never runs any of its code.
public struct ExeInfo: Sendable, Equatable {
    public enum Machine: Sendable, Equatable {
        case x86, x64, arm64
        case other(UInt16)
    }

    public var machine: Machine
    /// Lowercase names of the DLLs the program links to. Many games load DirectX later, so an absence proves nothing.
    public var imports: [String]
    /// The largest icon group, as a complete .ico file.
    public var icon: Data?
    /// The product name the developer wrote into the file.
    public var productName: String?
}

/// Reads the PE format, which is the layout of Windows .exe and .dll files.
/// The input is untrusted, so every read is checked against the size of the file.
public enum ExeInspector {
    public static func inspect(_ url: URL) throws -> ExeInfo {
        guard FileManager.default.fileExists(atPath: url.path) else { throw IronveilError.fileMissing(path: url.path) }
        return try inspect(Data(contentsOf: url, options: .alwaysMapped), name: url.lastPathComponent)
    }

    public static func inspect(_ data: Data, name: String) throws -> ExeInfo {
        let bytes = ByteReader(data)
        guard bytes.u16(0) == 0x5a4d, let peOffset = bytes.u32(0x3c).map(Int.init),
              bytes.u32(peOffset) == 0x0000_4550
        else { throw IronveilError.notWindowsProgram(name: name) }

        let header = peOffset + 4
        guard let machineValue = bytes.u16(header), let sectionCount = bytes.u16(header + 2),
              let optionalSize = bytes.u16(header + 16), let magic = bytes.u16(header + 20)
        else { throw IronveilError.damagedProgram(name: name) }

        let machine: ExeInfo.Machine = switch machineValue {
        case 0x014c: .x86
        case 0x8664: .x64
        case 0xaa64: .arm64
        default: .other(machineValue)
        }

        let optional = header + 20
        let directories: Int
        switch magic {
        case 0x10b: directories = optional + 96
        case 0x20b: directories = optional + 112
        default: throw IronveilError.damagedProgram(name: name)
        }

        var sections: [Section] = []
        for index in 0..<Int(sectionCount) {
            let entry = optional + Int(optionalSize) + index * 40
            guard let virtualSize = bytes.u32(entry + 8), let address = bytes.u32(entry + 12),
                  let rawSize = bytes.u32(entry + 16), let rawOffset = bytes.u32(entry + 20)
            else { throw IronveilError.damagedProgram(name: name) }
            sections.append(Section(address: Int(address), size: Int(max(virtualSize, rawSize)),
                                    rawOffset: Int(rawOffset), rawSize: Int(rawSize)))
        }
        // A file cut short by a failed copy or download still has a good header, but its last section is missing.
        guard sections.allSatisfy({ $0.rawSize == 0 || $0.rawOffset + $0.rawSize <= data.count }) else {
            throw IronveilError.damagedProgram(name: name)
        }

        let image = Image(bytes: bytes, sections: sections)
        let imports = bytes.u32(directories + 8).map { image.importNames(at: Int($0)) } ?? []
        let resources = bytes.u32(directories + 16).flatMap { $0 == 0 ? nil : ResourceTree(image: image, root: Int($0)) }
        return ExeInfo(machine: machine, imports: imports, icon: resources?.icon(), productName: resources?.productName())
    }

    /// Throws a message the player can act on when this program cannot work.
    public static func checkSupported(_ info: ExeInfo, name: String) throws {
        switch info.machine {
        case .x64: break
        case .x86: if info.imports.contains("d3d12.dll") { throw IronveilError.dx12Needs64Bit(name: name) }
        case .arm64: throw IronveilError.armProgram(name: name)
        case .other: throw IronveilError.notWindowsProgram(name: name)
        }
    }
}

struct ByteReader {
    private let data: Data
    init(_ data: Data) { self.data = data }

    func bytes(_ offset: Int, _ count: Int) -> Data? {
        guard offset >= 0, count >= 0, offset <= data.count, count <= data.count - offset else { return nil }
        let start = data.startIndex + offset
        return data[start..<start + count]
    }

    func u8(_ offset: Int) -> UInt8? { bytes(offset, 1)?.first }
    func u16(_ offset: Int) -> UInt16? { bytes(offset, 2).map { $0.reversed().reduce(0) { $0 << 8 | UInt16($1) } } }
    func u32(_ offset: Int) -> UInt32? { bytes(offset, 4).map { $0.reversed().reduce(0) { $0 << 8 | UInt32($1) } } }

    func cString(_ offset: Int, limit: Int = 256) -> String? {
        var result: [UInt8] = []
        for index in 0..<limit {
            guard let byte = u8(offset + index) else { return nil }
            if byte == 0 { return String(decoding: result, as: UTF8.self) }
            result.append(byte)
        }
        return nil
    }
}

private struct Section {
    let address: Int
    let size: Int
    let rawOffset: Int
    let rawSize: Int
}

/// Translates addresses in the loaded program to offsets in the file.
private struct Image {
    let bytes: ByteReader
    let sections: [Section]

    func offset(of address: Int) -> Int? {
        for section in sections where address >= section.address && address < section.address + section.size {
            let inside = address - section.address
            return inside < section.rawSize ? section.rawOffset + inside : nil
        }
        return nil
    }

    func importNames(at address: Int) -> [String] {
        guard address != 0, let table = offset(of: address) else { return [] }
        var names: [String] = []
        for index in 0..<1024 {
            guard let nameAddress = bytes.u32(table + index * 20 + 12), nameAddress != 0,
                  let name = offset(of: Int(nameAddress)).flatMap({ bytes.cString($0) })
            else { break }
            names.append(name.lowercased())
        }
        return names
    }
}

/// Resources are a three-level tree: type, then name, then language.
private struct ResourceTree {
    let image: Image
    let base: Int

    private static let iconType = 3, groupIconType = 14, versionType = 16

    init?(image: Image, root: Int) {
        guard let base = image.offset(of: root) else { return nil }
        self.image = image
        self.base = base
    }

    private func entries(at offset: Int) -> [(id: Int, target: Int, isFolder: Bool)] {
        guard let named = image.bytes.u16(base + offset + 12), let numbered = image.bytes.u16(base + offset + 14)
        else { return [] }
        return (0..<min(Int(named) + Int(numbered), 4096)).compactMap { index in
            let entry = base + offset + 16 + index * 8
            guard let id = image.bytes.u32(entry), let target = image.bytes.u32(entry + 4) else { return nil }
            return (Int(id), Int(target & 0x7fff_ffff), target & 0x8000_0000 != 0)
        }
    }

    /// The first language of every resource of one type, by its number.
    private func resources(ofType type: Int) -> [(id: Int, data: Data)] {
        guard let folder = entries(at: 0).first(where: { $0.id == type && $0.isFolder }) else { return [] }
        return entries(at: folder.target).compactMap { item in
            guard item.isFolder, let language = entries(at: item.target).first, !language.isFolder,
                  let address = image.bytes.u32(base + language.target),
                  let size = image.bytes.u32(base + language.target + 4),
                  let offset = image.offset(of: Int(address)),
                  let data = image.bytes.bytes(offset, Int(size))
            else { return nil }
            return (item.id, Data(data))
        }
    }

    /// An .exe stores an icon's sizes as separate resources. Put them back together as an .ico file.
    func icon() -> Data? {
        guard let group = resources(ofType: Self.groupIconType).first?.data else { return nil }
        let reader = ByteReader(group)
        guard let count = reader.u16(4), count > 0, count <= 64 else { return nil }
        let images = Dictionary(resources(ofType: Self.iconType).map { ($0.id, $0.data) }, uniquingKeysWith: { a, _ in a })
        var parts: [(entry: Data, image: Data)] = []
        for index in 0..<Int(count) {
            let offset = 6 + index * 14
            guard let entry = reader.bytes(offset, 8), let id = reader.u16(offset + 12), let data = images[Int(id)]
            else { continue }
            parts.append((Data(entry), data))
        }
        guard !parts.isEmpty else { return nil }
        var file = Data([0, 0, 1, 0]) + little(UInt16(parts.count))
        var next = 6 + parts.count * 16
        for part in parts {
            file += part.entry + little(UInt32(part.image.count)) + little(UInt32(next))
            next += part.image.count
        }
        for part in parts { file += part.image }
        return file
    }

    /// Finds "ProductName" in the version resource. Its value follows as UTF-16, aligned to four bytes.
    func productName() -> String? {
        guard let version = resources(ofType: Self.versionType).first?.data else { return nil }
        let key = Data("ProductName".utf16.flatMap { [UInt8($0 & 0xff), UInt8($0 >> 8)] })
        guard let range = version.range(of: key) else { return nil }
        let reader = ByteReader(version)
        var offset = (range.upperBound - version.startIndex + 2 + 3) & ~3
        var units: [UInt16] = []
        while let unit = reader.u16(offset), unit != 0, units.count < 128 {
            units.append(unit)
            offset += 2
        }
        let name = String(decoding: units, as: UTF16.self).trimmingCharacters(in: .whitespacesAndNewlines)
        return name.isEmpty ? nil : name
    }
}

private func little<T: FixedWidthInteger>(_ value: T) -> Data {
    withUnsafeBytes(of: value.littleEndian) { Data($0) }
}
