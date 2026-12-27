import Foundation

/// Runs a helper program and waits for it without using CPU time.
enum Tool {
    static func run(
        _ executable: URL,
        _ arguments: [String],
        environment: [String: String]? = nil,
        currentDirectory: URL? = nil,
        output: FileHandle = .nullDevice
    ) async throws -> Int32 {
        let process = Process()
        process.executableURL = executable
        process.arguments = arguments
        if let environment { process.environment = environment }
        if let currentDirectory { process.currentDirectoryURL = currentDirectory }
        process.standardInput = FileHandle.nullDevice
        process.standardOutput = output
        process.standardError = output
        return try await withCheckedThrowingContinuation { continuation in
            process.terminationHandler = { continuation.resume(returning: $0.terminationStatus) }
            do {
                try process.run()
            } catch {
                process.terminationHandler = nil
                continuation.resume(throwing: error)
            }
        }
    }

    static func check(_ executable: URL, _ arguments: [String], environment: [String: String]? = nil) async throws {
        let status = try await run(executable, arguments, environment: environment)
        guard status == 0 else {
            throw IronveilError.toolFailed(name: executable.lastPathComponent, status: status)
        }
    }
}
