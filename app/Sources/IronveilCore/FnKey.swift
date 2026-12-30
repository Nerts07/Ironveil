import Foundation
import IOKit.hid
import IOKit.hidsystem

/// Turns the fn key into Ctrl, which has this place on the keyboard of a Windows laptop.
///
/// macOS does it itself, in the way of its tool `hidutil` (Apple's Technical Note TN2450), and right behind the keyboard. So
/// nothing of macOS sees fn any more: fn+A does not open the Dock, and fn with an arrow key does not become Home or End. It needs no
/// permission. But it is for the whole Mac and stays until the next restart, so Ironveil has to take it back.
public struct FnKey {
    typealias Mapping = [[String: UInt64]]

    static let own = [kIOHIDKeyboardModifierMappingSrcKey: 0xFF_0000_0003 as UInt64, kIOHIDKeyboardModifierMappingDstKey: 0x7_0000_00E0]
    private static let note = "keyboardsWithFnAsControl"

    private let client = IOHIDEventSystemClientCreateSimpleClient(kCFAllocatorDefault)
    private let defaults: UserDefaults

    public init(defaults: UserDefaults = .standard) { self.defaults = defaults }

    /// Changes all keyboards of this Mac. The note about them outlives a crash of Ironveil, so that the next start can still take it back.
    public func set(isControl: Bool) {
        var changed = Set(defaults.array(forKey: Self.note) as? [UInt64] ?? [])
        guard isControl || !changed.isEmpty else { return }
        let property = kIOHIDUserKeyUsageMapKey as CFString
        for keyboard in keyboards() {
            guard let id = IOHIDServiceClientGetRegistryID(keyboard) as? UInt64, isControl || changed.contains(id) else { continue }
            let before = IOHIDServiceClientCopyProperty(keyboard, property) as? Mapping ?? []
            let after = Self.mapping(before, isControl: isControl)
            guard after != before else { continue }
            if isControl {
                changed.insert(id)
                defaults.set(Array(changed), forKey: Self.note)
            }
            _ = IOHIDServiceClientSetProperty(keyboard, property, after as CFArray)
        }
        if !isControl { defaults.removeObject(forKey: Self.note) }
    }

    /// The player may have changed other keys, or fn itself. That stays as it is.
    static func mapping(_ before: Mapping, isControl: Bool) -> Mapping {
        guard isControl else { return before.filter { $0 != own } }
        let source = kIOHIDKeyboardModifierMappingSrcKey
        return before.contains { $0[source] == own[source] } ? before : before + [own]
    }

    private func keyboards() -> [IOHIDServiceClient] {
        let all = IOHIDEventSystemClientCopyServices(client) as? [IOHIDServiceClient] ?? []
        return all.filter { IOHIDServiceClientConformsTo($0, UInt32(kHIDPage_GenericDesktop), UInt32(kHIDUsage_GD_Keyboard)) != 0 }
    }

    /// Whether a Mac program is a Windows game. Each of them runs from a copy of Wine's starter with its name, see tools/app_name.c
    /// and tools/driver/names.cpp. Steam has such a copy, too, but its own windows are no game.
    public static func isWindowsGame(_ program: URL, besides steam: [Game], in paths: AppPaths) -> Bool {
        let folder = paths.appNames.resolvingSymlinksInPath().pathComponents, program = program.resolvingSymlinksInPath().pathComponents
        guard program.count > folder.count, program.starts(with: folder) else { return false }
        let inside = program.dropFirst(folder.count)
        let name = inside.first { $0.hasSuffix(".app") }.map { String($0.dropLast(4)) } ?? inside.last
        return !steam.contains { ShortcutBuilder.fileName(for: $0.name) == name }
    }
}
