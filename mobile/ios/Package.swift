// swift-tools-version: 5.10
// SPDX-License-Identifier: GPL-3.0-only

import PackageDescription
import Foundation

// SwiftPM's headerSearchPath is confined to this package. The C translation
// units include pinned sources shared with Android from outside that root.
let repository = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
    .deletingLastPathComponent().deletingLastPathComponent()
let moonlight = "desktop/upstream/moonlight-aurora/moonlight-common-c/moonlight-common-c"
let sharedHeaders = ["mobile/core/include", "\(moonlight)/src", "\(moonlight)/reedsolomon", "\(moonlight)/enet/include"]
    .map { "-I" + repository.appendingPathComponent($0).path }

let package = Package(
    name: "AuroraMobile",
    platforms: [
        .iOS(.v16),
        .macOS(.v14),
    ],
    products: [
        .library(name: "AuroraMobileKit", targets: ["AuroraMobileKit"]),
    ],
    dependencies: [
        .package(url: "https://github.com/alta/swift-opus.git", revision: "6f3cb6bd3ffed1fe5f06d00a962d5c191a50daf8")
    ],
    targets: [
        .target(
            name: "AuroraCoreC",
            path: "Sources/AuroraCoreC",
            publicHeadersPath: "include",
            cSettings: [
                .unsafeFlags(sharedHeaders),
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
            dependencies: ["AuroraCoreC", .product(name: "Copus", package: "swift-opus")],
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
    ],
    cxxLanguageStandard: .cxx17
)
