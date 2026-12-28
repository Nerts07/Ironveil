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
    case powerPCApp(name: String)
    case scriptApp(name: String)
    case steamDidNotStart

    public var errorDescription: String? {
        switch self {
        case .manifestMissing:
            "Ironveil is missing its runtime list. Reinstall the app."
        case .runtimeMissing:
            "Ironveil needs to download its game files before it can run anything."
        case .downloadFailed(let file, let reason):
            "Could not download \(file): \(reason)"
        case .hashMismatch(let file):
            "\(file) is not the file Ironveil expected, so it was deleted and not installed. Try the download again."
        case .damagedArchive(let file):
            "\(file) could not be unpacked. Try the download again."
        case .toolFailed(let name, let status):
            "\(name) stopped with error \(status)."
        case .fileMissing(let path):
            "\(path) is not there any more. If you moved the game, open its .exe again."
        case .notWindowsProgram(let name):
            "\(name) is not a Windows program that Ironveil can open. It may be a very old 16-bit or DOS program."
        case .damagedProgram(let name):
            "\(name) is damaged or incomplete. Try copying or downloading it again."
        case .armProgram(let name):
            "\(name) was made for Windows on ARM. Look for the normal 64-bit (x64) version."
        case .dx12Needs64Bit(let name):
            "\(name) is a 32-bit DirectX 12 program, which is not supported. Look for a 64-bit version."
        case .prefixFailed:
            "Could not prepare a Windows drive for this game."
        case .notMacGame(let name):
            "\(name) is not a Mac app that Ironveil can open."
        case .modernMacApp(let name):
            "\(name) does not need Ironveil. macOS can run it, so open it in Finder."
        case .powerPCApp(let name):
            "\(name) was made for PowerPC Macs, which Apple sold until 2006. Ironveil cannot run these. Look for a later version."
        case .scriptApp(let name):
            "\(name) starts through a script. Ironveil cannot open such old Mac games yet."
        case .steamDidNotStart:
            "Steam did not finish its setup. Check the internet connection and start it again. It goes on where it stopped."
        }
    }
}
