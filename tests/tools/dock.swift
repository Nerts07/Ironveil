// Running programs as the Dock sees them.
// usage: dock.swift list <name>    the process numbers of the programs with this name that have an icon in the Dock
//        dock.swift quit <name>    does what "Quit" in the Dock does, to the first of them
import AppKit

let words = CommandLine.arguments
guard words.count == 3 else { exit(2) }
let programs = NSWorkspace.shared.runningApplications.filter { $0.localizedName == words[2] && $0.activationPolicy == .regular }
if words[1] == "quit" { exit(programs.first?.terminate() == true ? 0 : 1) }
print(programs.map { String($0.processIdentifier) }.joined(separator: " "))
