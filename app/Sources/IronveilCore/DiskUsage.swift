import Darwin
import Foundation

/// Measures the space that deleting a folder would really give back. Finder counts shared (cloned) data in full, so it
/// shows several hundred MB for a prefix that takes almost nothing.
public enum DiskUsage {
    /// What files take up. Two of these can be added, because files that share their data only give it back together.
    public struct Files: Sendable, Equatable {
        /// The size as Finder shows it.
        public private(set) var full: Int64 = 0
        private var alone: Int64 = 0
        /// Files with the same data, by the number that macOS gives them.
        private var shared: [UInt64: Shared] = [:]

        private struct Shared: Equatable {
            var here: Int
            /// How many there are on the whole disk.
            var all: Int
            var size: Int64
        }

        public init() {}

        /// What deleting all of these files gives back.
        public var freed: Int64 {
            alone + shared.values.reduce(0) { $0 + ($1.here >= $1.all ? $1.size : 0) }
        }

        mutating func add(_ file: File) {
            full += file.size
            alone += file.own
            guard file.copies > 1 else { return }
            // Data that only this one of them has is in `own` already.
            shared[file.family, default: Shared(here: 0, all: file.copies, size: file.size - file.own)].here += 1
        }

        public static func + (one: Files, other: Files) -> Files {
            var sum = one
            sum.full += other.full
            sum.alone += other.alone
            sum.shared.merge(other.shared) { Shared(here: $0.here + $1.here, all: max($0.all, $1.all), size: $0.size) }
            return sum
        }
    }

    struct File {
        let size: Int64, own: Int64, family: UInt64, copies: Int
    }

    /// Looks at everything in a folder, or at one file. Links are not followed.
    public static func files(below place: URL) -> Files {
        var files = Files()
        if let file = file(at: place.path) { files.add(file) }
        guard let inside = FileManager.default.enumerator(at: place, includingPropertiesForKeys: nil) else { return files }
        for case let url as URL in inside {
            if let file = file(at: url.path) { files.add(file) }
        }
        return files
    }

    public static func privateBytes(below folder: URL) -> Int64 {
        guard let files = FileManager.default.enumerator(at: folder, includingPropertiesForKeys: nil) else { return 0 }
        var total: Int64 = 0
        for case let url as URL in files { total += file(at: url.path)?.own ?? 0 }
        return total
    }

    /// Nil for folders and links.
    private static func file(at path: String) -> File? {
        var about = stat()
        guard lstat(path, &about) == 0, about.st_mode & S_IFMT == S_IFREG else { return nil }
        var request = attrlist()
        request.bitmapcount = u_short(ATTR_BIT_MAP_COUNT)
        request.fileattr = attrgroup_t(ATTR_FILE_ALLOCSIZE)
        request.forkattr = attrgroup_t(ATTR_CMNEXT_PRIVATESIZE) | attrgroup_t(ATTR_CMNEXT_CLONEID) | attrgroup_t(ATTR_CMNEXT_CLONE_REFCNT)
        // The reply is a 4-byte length, followed directly by three numbers with 8 bytes and one with 4.
        var reply = [UInt8](repeating: 0, count: 32)
        let options = UInt32(FSOPT_NOFOLLOW) | UInt32(FSOPT_ATTR_CMN_EXTENDED)
        guard getattrlist(path, &request, &reply, reply.count, options) == 0 else { return nil }
        return reply.withUnsafeBytes { bytes in
            // Other file systems know no clones and answer with less.
            guard bytes.load(as: UInt32.self) == 32 else {
                let size = Int64(about.st_blocks) * 512
                return File(size: size, own: size, family: 0, copies: 1)
            }
            return File(
                size: bytes.loadUnaligned(fromByteOffset: 4, as: Int64.self), own: bytes.loadUnaligned(fromByteOffset: 12, as: Int64.self),
                family: bytes.loadUnaligned(fromByteOffset: 20, as: UInt64.self), copies: Int(bytes.loadUnaligned(fromByteOffset: 28, as: UInt32.self)))
        }
    }
}
