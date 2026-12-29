// Running programs as the Dock sees them.
// usage: dock.swift list <name>    the process numbers of the programs with this name that have an icon in the Dock
//        dock.swift quit <name>    does what "Quit" in the Dock does, to the first of them
//        dock.swift click <name>   does what a click on the icon does, to the first of them
//        dock.swift windows <name> how many of their windows are on the screen
//        dock.swift cover <seconds> covers the top left of the screen, where the windows of the test are
import AppKit

let words = CommandLine.arguments
guard words.count == 3 else { exit(2) }
let programs = NSWorkspace.shared.runningApplications.filter { $0.localizedName == words[2] && $0.activationPolicy == .regular }
if words[1] == "cover" {
    NSApplication.shared.setActivationPolicy(.accessory)
    let screen = NSScreen.main!.frame
    let window = NSWindow(
        contentRect: NSRect(x: 0, y: screen.maxY - 500, width: 800, height: 500), styleMask: .borderless, backing: .buffered, defer: false)
    window.level = .floating
    window.backgroundColor = .darkGray
    window.ignoresMouseEvents = true
    window.orderFrontRegardless()
    DispatchQueue.main.asyncAfter(deadline: .now() + (Double(words[2]) ?? 10)) { exit(0) }
    NSApplication.shared.run()
}
if words[1] == "quit" { exit(programs.first?.terminate() == true ? 0 : 1) }
if words[1] == "windows" {
    let numbers = Set(programs.map(\.processIdentifier))
    let windows = CGWindowListCopyWindowInfo([.optionOnScreenOnly], kCGNullWindowID) as? [[String: Any]] ?? []
    print(windows.filter { numbers.contains($0[kCGWindowOwnerPID as String] as? pid_t ?? 0) && $0[kCGWindowLayer as String] as? Int == 0 }.count)
    exit(0)
}
if words[1] == "click" {
    guard let program = programs.first else { exit(1) }
    let event = NSAppleEventDescriptor(
        eventClass: AEEventClass(kCoreEventClass), eventID: AEEventID(kAEReopenApplication),
        targetDescriptor: NSAppleEventDescriptor(processIdentifier: program.processIdentifier),
        returnID: AEReturnID(kAutoGenerateReturnID), transactionID: AETransactionID(kAnyTransactionID))
    // Without a question to the user, if macOS wants one.
    let quietly = NSAppleEventDescriptor.SendOptions(rawValue: 0x0002_0000)
    do { try event.sendEvent(options: [.noReply, quietly], timeout: 5) } catch { print("not sent: \(error)"); exit(1) }
    exit(0)
}
print(programs.map { String($0.processIdentifier) }.joined(separator: " "))
