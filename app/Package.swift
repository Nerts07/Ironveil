// swift-tools-version: 6.0
import PackageDescription

let package = Package(
    name: "Ironveil",
    platforms: [.macOS(.v15)],
    targets: [
        .target(name: "IronveilCore"),
        .executableTarget(name: "Ironveil", dependencies: ["IronveilCore"]),
        .executableTarget(name: "ironveil-cli", dependencies: ["IronveilCore"]),
        .testTarget(name: "IronveilCoreTests", dependencies: ["IronveilCore"]),
    ]
)
