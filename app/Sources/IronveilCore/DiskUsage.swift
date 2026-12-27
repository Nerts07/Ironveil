import Darwin
import Foundation

/// Measures the space that deleting a folder would really give back. Finder counts shared (cloned) data in full, so it
/// shows several hundred MB for a prefix that takes almost nothing.
public enum DiskUsage {
    public static func privateBytes(below folder: URL) -> Int64 {
        guard let files = FileManager.default.enumerator(at: folder, includingPropertiesForKeys: nil) else { return 0 }
        var total: Int64 = 0
        for case let file as URL in files { total += privateBytes(ofFile: file.path) }
        return total
    }

    private static func privateBytes(ofFile path: String) -> Int64 {
        var request = attrlist()
        request.bitmapcount = u_short(ATTR_BIT_MAP_COUNT)
        request.forkattr = attrgroup_t(ATTR_CMNEXT_PRIVATESIZE)
        // The reply is a 4-byte length followed directly by the 8-byte size.
        var reply = [UInt8](repeating: 0, count: 12)
        let options = UInt32(FSOPT_NOFOLLOW) | UInt32(FSOPT_ATTR_CMN_EXTENDED)
        guard getattrlist(path, &request, &reply, reply.count, options) == 0 else { return 0 }
        return reply.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 4, as: Int64.self) }
    }
}
