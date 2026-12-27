import Foundation
@testable import IronveilCore

/// A folder that is removed when the test ends.
final class Scratch: Sendable {
    let url: URL
    init() throws {
        url = FileManager.default.temporaryDirectory
            .appending(path: "ironveil-tests-\(UUID().uuidString)", directoryHint: .isDirectory)
        try FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
    }
    deinit { try? FileManager.default.removeItem(at: url) }

    @discardableResult
    func write(_ path: String, _ contents: String = "x") throws -> URL {
        try write(path, Data(contents.utf8))
    }

    @discardableResult
    func write(_ path: String, _ contents: Data) throws -> URL {
        let file = url.appending(path: path)
        try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        try contents.write(to: file)
        return file
    }
}

/// Builds a small but valid .exe, so the tests need no real Windows program.
struct FakeExe {
    var machine: UInt16 = 0x8664
    var imports: [String] = []
    var productName: String?
    var iconImages: [Data] = []

    func data() -> Data {
        let wide = machine != 0x014c
        let optionalSize = wide ? 240 : 224
        let address = 0x1000, rawOffset = 0x400
        var body = Data()

        var importDirectory = 0
        if !imports.isEmpty {
            importDirectory = address
            let table = (imports.count + 1) * 20
            var names = Data()
            for name in imports {
                body += Data(count: 12) + le32(address + table + names.count) + le32(0)
                names += Data(name.utf8) + [0]
            }
            body += Data(count: 20) + names
            while body.count % 8 != 0 { body.append(0) }
        }
        var resourceDirectory = 0
        let resources = resourceItems()
        if !resources.isEmpty {
            resourceDirectory = address + body.count
            body += resourceSection(resources, address: resourceDirectory)
        }
        if body.isEmpty { body = Data(count: 16) }

        var file = Data("MZ".utf8) + Data(count: 0x3a) + le32(0x80)
        file += Data(count: 0x80 - file.count) + Data("PE\0\0".utf8)
        file += le16(Int(machine)) + le16(1) + Data(count: 12) + le16(optionalSize) + le16(0x22)
        var optional = le16(wide ? 0x20b : 0x10b)
        optional += Data(count: (wide ? 112 : 96) - optional.count)
        optional += Data(count: 8) + le32(importDirectory) + le32(0) + le32(resourceDirectory) + le32(0)
        optional += Data(count: optionalSize - optional.count)
        file += optional
        file += Data(".data\0\0\0".utf8) + le32(body.count) + le32(address) + le32(body.count) + le32(rawOffset)
        file += Data(count: 16)
        file += Data(count: rawOffset - file.count) + body
        return file
    }

    private func resourceItems() -> [(type: Int, id: Int, data: Data)] {
        var items: [(Int, Int, Data)] = []
        if !iconImages.isEmpty {
            for (index, image) in iconImages.enumerated() { items.append((3, index + 1, image)) }
            var group = le16(0) + le16(1) + le16(iconImages.count)
            for (index, image) in iconImages.enumerated() {
                group += Data([32, 32, 0, 0]) + le16(1) + le16(32) + le32(image.count) + le16(index + 1)
            }
            items.append((14, 1, group))
        }
        if let productName {
            var version = Data(count: 40) + utf16("ProductName") + le16(0)
            while version.count % 4 != 0 { version.append(0) }
            items.append((16, 1, version + utf16(productName) + le16(0)))
        }
        return items
    }

    private func resourceSection(_ items: [(type: Int, id: Int, data: Data)], address: Int) -> Data {
        let types = Dictionary(grouping: items, by: \.type).sorted { $0.key < $1.key }
        let rootSize = 16 + types.count * 8
        let nameSize = types.reduce(0) { $0 + 16 + $1.value.count * 8 }
        let languageStart = rootSize + nameSize
        let entryStart = languageStart + items.count * 24
        let dataStart = entryStart + items.count * 16
        var root = folderHeader(types.count), names = Data(), languages = Data(), entries = Data(), blobs = Data()
        for (type, members) in types {
            root += le32(type) + le32(0x8000_0000 | (rootSize + names.count))
            names += folderHeader(members.count)
            for item in members {
                names += le32(item.id) + le32(0x8000_0000 | (languageStart + languages.count))
                languages += folderHeader(1) + le32(1033) + le32(entryStart + entries.count)
                entries += le32(address + dataStart + blobs.count) + le32(item.data.count) + Data(count: 8)
                blobs += item.data
                while blobs.count % 4 != 0 { blobs.append(0) }
            }
        }
        return root + names + languages + entries + blobs
    }

    private func folderHeader(_ count: Int) -> Data { Data(count: 14) + le16(count) }
    private func utf16(_ text: String) -> Data { Data(text.utf16.flatMap { [UInt8($0 & 0xff), UInt8($0 >> 8)] }) }
    private func le16(_ value: Int) -> Data { Data([UInt8(value & 0xff), UInt8(value >> 8 & 0xff)]) }
    private func le32(_ value: Int) -> Data { le16(value & 0xffff) + le16(value >> 16 & 0xffff) }
}
