// swift-tools-version: 6.0
// The Mac app. It links the C engine that the Makefile builds, so use `make app` and `make test-app`.
import PackageDescription

let engine =
    ["build/libthreadshare.a"]
    + ["mbedtls", "mbedx509", "mbedcrypto"].map { "third_party/mbedtls/library/lib\($0).a" }

let package = Package(
    name: "ThreadShare",
    platforms: [.macOS(.v14)],
    targets: [
        .target(name: "CThreadShare", path: "mac/CThreadShare", linkerSettings: [.unsafeFlags(engine)]),
        .target(name: "ThreadShareKit", dependencies: ["CThreadShare"], path: "mac/ThreadShareKit"),
        .executableTarget(name: "ThreadShareApp", dependencies: ["ThreadShareKit"], path: "mac/ThreadShareApp"),
        .testTarget(
            name: "ThreadShareKitTests", dependencies: ["ThreadShareApp", "ThreadShareKit"], path: "mac/Tests"),
    ]
)
