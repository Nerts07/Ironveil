import Darwin
import Foundation

/// APFS can copy a file by sharing its data. The copy takes no space until one side changes.
enum FileCloning {
    /// Replaces each file below `folder` with a clone of the identical file of the same name in `source`.
    /// Files that differ in any byte are left alone. Returns how many bytes now share storage.
    @discardableResult
    static func shareIdenticalFiles(below folder: URL, with source: URL) throws -> Int64 {
        let manager = FileManager.default
        let keys: [URLResourceKey] = [.isRegularFileKey, .fileSizeKey]
        guard let files = manager.enumerator(at: folder, includingPropertiesForKeys: keys) else { return 0 }
        var shared: Int64 = 0
        for case let file as URL in files {
            let original = source.appending(path: file.lastPathComponent)
            guard let values = try? file.resourceValues(forKeys: Set(keys)), values.isRegularFile == true,
                  let size = values.fileSize, size > 0,
                  let other = try? original.resourceValues(forKeys: Set(keys)), other.isRegularFile == true,
                  other.fileSize == size,
                  manager.contentsEqual(atPath: file.path, andPath: original.path)
            else { continue }
            let clone = file.deletingLastPathComponent().appending(path: ".ironveil-clone")
            _ = unlink(clone.path)
            guard clonefile(original.path, clone.path, 0) == 0 else { continue }
            guard rename(clone.path, file.path) == 0 else {
                _ = unlink(clone.path)
                continue
            }
            shared += Int64(size)
        }
        return shared
    }
}
