import Foundation

/// Every message here is shown to the player, so each one says what happened and what to do.
public enum IronveilError: LocalizedError, Equatable {
    case manifestMissing
    case runtimeMissing
    case downloadFailed(file: String, reason: String)
    case hashMismatch(file: String)
    case damagedArchive(file: String)
    case toolFailed(name: String, status: Int32)
    case fileMissing(path: String)
    case notWindowsProgram(name: String)
    case damagedProgram(name: String)
    case armProgram(name: String)
    case dx12Needs64Bit(name: String)
    case prefixFailed
    case notMacGame(name: String)
    case modernMacApp(name: String)
    case macAppRefused(name: String)
    case powerPCApp(name: String)
    case scriptApp(name: String)
    case unknownScript(name: String)
    case steamDidNotStart
    case epicNotInstalled
    case backupIncomplete
    case rosettaMissing
    case updateBlocked
    case updateNeedsMacOS(version: String)

    public var errorDescription: String? {
        switch self {
        case .manifestMissing: "Ironveil is damaged. Please install it again."
        case .runtimeMissing: "Finish the one-time download first."
        case .downloadFailed(_, let reason): "The download failed. \(reason)"
        case .hashMismatch: "The download arrived damaged, so it was deleted. Please try again."
        case .damagedArchive: "The download could not be opened. Please try again."
        case .toolFailed(let name, let status): "Something inside went wrong (\(name), \(status)). Please try again."
        case .fileMissing(let path): "This file is gone:\n\(path)\nIf you moved the game, add it again."
        case .notWindowsProgram(let name): "\(name) is not a Windows game that Ironveil can play."
        case .damagedProgram(let name): "\(name) is damaged. Copy or download it again."
        case .armProgram(let name): "\(name) is made for ARM PCs. Get the normal 64-bit version."
        case .dx12Needs64Bit(let name): "\(name) is a 32-bit DirectX 12 game. Get the 64-bit version."
        case .prefixFailed: "The game's Windows drive could not be made. Please try again."
        case .notMacGame(let name): "\(name) is not a Mac game that Ironveil can play."
        case .modernMacApp(let name): "\(name) starts a game for today's Macs. Add the game's own app instead."
        case .macAppRefused(let name): "macOS did not open \(name). Open it once in Finder to see why, and then try again here."
        case .powerPCApp(let name): "\(name) is made for Macs from before 2006. Look for a newer version."
        case .scriptApp(let name): "Ironveil cannot play \(name) yet. It starts in an unusual way."
        case .unknownScript(let name): "Ironveil does not know \(name). It can open Valve's, such as hl.sh."
        case .steamDidNotStart: "Steam did not finish. Check your internet and open it again. It continues where it stopped."
        case .epicNotInstalled: "Epic Games was not installed. Check your internet, and that 2 GB are free. Then open it again."
        case .backupIncomplete: "This backup is incomplete, so nothing was changed. Try another one."
        case .rosettaMissing: "Your Mac needs Rosetta first, a free part of macOS from Apple. Open the Terminal app, enter this line, and then try again:\nsoftwareupdate --install-rosetta"
        case .updateBlocked: "macOS does not let Ironveil change itself here. Move it to your Applications folder and open it there, or download the new version yourself."
        case .updateNeedsMacOS(let version): "The new version needs macOS \(version). Update your Mac first."
        }
    }
}
