// swift-tools-version: 6.0
import PackageDescription

let package = Package(
    name: "Ironveil",
    platforms: [.macOS(.v15)],
    targets: [
        .target(name: "IronveilCore"),
        .target(name: "MouseCore"),  // the same two files as in Ironveil Mouse, which has a repository of its own
        .executableTarget(name: "Ironveil", dependencies: ["IronveilCore", "MouseCore"]),
        .executableTarget(name: "ironveil-cli", dependencies: ["IronveilCore"]),
        .testTarget(name: "IronveilCoreTests", dependencies: ["IronveilCore"]),
        .testTarget(name: "MouseCoreTests", dependencies: ["MouseCore"]),
    ]
)
