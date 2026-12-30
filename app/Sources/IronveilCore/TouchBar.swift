import CoreGraphics
import Foundation

/// Lets the Touch Bar show macOS's own F1 to F12 in Windows games, from the start and without fn.
///
/// macOS has a setting for this, for each app: System Settings, Keyboard, Keyboard Shortcuts, Function Keys. These are the calls that
/// the page itself makes, from a private library of macOS, and they work at once. When one is missing, everything stays as it was.
public struct TouchBar {
    /// macOS's number for a Touch Bar with F1 to F12.
    static let functionKeys = 2
    private static let note = "touchBarForFn"

    private typealias Name = @convention(c) (Int) -> Unmanaged<NSString>?
    private typealias Size = @convention(c) () -> CGSize
    private typealias Apps = @convention(c) () -> Unmanaged<NSDictionary>?
    private typealias SetApps = @convention(c) (NSDictionary) -> Void
    private typealias ForFn = @convention(c) (Int) -> Int
    private typealias SetForFn = @convention(c) (Int, Int) -> Void

    private let apps: Apps, setApps: SetApps, forFn: ForFn, setForFn: SetForFn

    /// Nil on a Mac without a Touch Bar.
    public init?() {
        guard let library = dlopen("/System/Library/PrivateFrameworks/DFRFoundation.framework/DFRFoundation", RTLD_LAZY) else { return nil }
        func find<Function>(_ name: String, as _: Function.Type) -> Function? {
            dlsym(library, name).map { unsafeBitCast($0, to: Function.self) }
        }
        guard let size = find("DFRGetScreenSize", as: Size.self), size().width > 0,
              // The number could mean something else in another macOS.
              let name = find("_DFRPresentationModeKey", as: Name.self), name(Self.functionKeys)?.takeUnretainedValue() == "functionKeys",
              let apps = find("DFRPresentationModeGetAppOverrides", as: Apps.self),
              let setApps = find("DFRPresentationModeSetAppOverrides", as: SetApps.self),
              let forFn = find("DFRPresentationModeGetFNBehavior", as: ForFn.self),
              let setForFn = find("DFRPresentationModeSetFNBehavior", as: SetForFn.self)
        else { return nil }
        (self.apps, self.setApps, self.forFn, self.setForFn) = (apps, setApps, forFn, setForFn)
    }

    /// Adds an app to the list in System Settings, where the player can also change it.
    func showFunctionKeys(in app: String) {
        let before = apps()?.takeUnretainedValue() as? [String: Int] ?? [:]
        guard before[app] == nil else { return }
        setApps(before.merging([app: Self.functionKeys]) { own, _ in own } as NSDictionary)
    }

    /// While fn is held, macOS shows brightness and volume in the place of F1 to F12. Not in a game, where fn is Ctrl. This is for
    /// all apps with F1 to F12, so it is taken back like fn itself, see `FnKey`.
    public func set(ignoresFn: Bool, defaults: UserDefaults = .standard) {
        let before = defaults.object(forKey: Self.note) as? Int
        if ignoresFn {
            let now = forFn(Self.functionKeys)
            guard before == nil, now != Self.functionKeys else { return }
            defaults.set(now, forKey: Self.note)
            setForFn(Self.functionKeys, Self.functionKeys)
        } else if let before {
            setForFn(Self.functionKeys, before)
            defaults.removeObject(forKey: Self.note)
        }
    }
}

extension Runtime {
    /// Wine for ARM64 is an app, and all of its games have its identifier. The older Wine is none, so macOS has no setting for it.
    var appIdentifier: String? {
        var folder = wine.resolvingSymlinksInPath()
        while folder.pathComponents.count > 1, folder.pathExtension != "app" { folder.deleteLastPathComponent() }
        return Bundle(url: folder).flatMap { folder.pathExtension == "app" ? $0.bundleIdentifier : nil }
    }

    func showFunctionKeysOnTouchBar() {
        if let appIdentifier { TouchBar()?.showFunctionKeys(in: appIdentifier) }
    }
}
