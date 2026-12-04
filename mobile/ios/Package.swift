// swift-tools-version: 5.10
// SPDX-License-Identifier: GPL-3.0-only

import PackageDescription

let package = Package(
    name: "AuroraMobile",
    platforms: [
        .iOS(.v16),
        .macOS(.v14),
    ],
    products: [
        .library(name: "AuroraMobileKit", targets: ["AuroraMobileKit"]),
    ],
    targets: [
        .target(
            name: "AuroraCoreC",
            path: "Sources/AuroraCoreC",
            publicHeadersPath: "include",
            cSettings: [
                .headerSearchPath("../../../core/include"),
                .headerSearchPath("../../../../desktop/upstream/moonlight-aurora/moonlight-common-c/moonlight-common-c/src"),
                .headerSearchPath("../../../../desktop/upstream/moonlight-aurora/moonlight-common-c/moonlight-common-c/reedsolomon"),
                .headerSearchPath("../../../../desktop/upstream/moonlight-aurora/moonlight-common-c/moonlight-common-c/enet/include"),
                .define("HAS_FCNTL", to: "1"),
                .define("HAS_IOCTL", to: "1"),
                .define("HAS_POLL", to: "1"),
                .define("HAS_GETADDRINFO", to: "1"),
                .define("HAS_GETNAMEINFO", to: "1"),
                .define("HAS_INET_PTON", to: "1"),
                .define("HAS_INET_NTOP", to: "1"),
                .define("HAS_MSGHDR_FLAGS", to: "1"),
                .define("HAS_SOCKLEN_T", to: "1"),
                .define("NDEBUG", to: "1"),
            ]
        ),
        .target(
            name: "AuroraMobileKit",
            dependencies: ["AuroraCoreC"],
            path: "Sources/AuroraMobileKit",
            resources: [
                .process("Resources"),
            ]
        ),
        .testTarget(
            name: "AuroraMobileTests",
            dependencies: ["AuroraMobileKit", "AuroraCoreC"],
            path: "Tests/AuroraMobileTests"
        ),
    ]
)
