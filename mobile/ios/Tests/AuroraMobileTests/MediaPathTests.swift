// SPDX-License-Identifier: GPL-3.0-only
import XCTest
@testable import AuroraMobileKit

final class MediaPathTests: XCTestCase {
    func testTailnetStringReplies() {
        func decode(_ raw: String) -> String? {
            AuroraNativeBridge.decodeTailnetReply(raw, id: 86, as: String.self)
        }
        for path in ["direct", "derp", "peer-relay", "unknown"] {
            XCTAssertEqual(decode(#"{"id":86,"ok":true,"result":"\#(path)"}"#), path)
        }
        XCTAssertNil(decode(#"{"id":87,"ok":true,"result":"direct"}"#))
        XCTAssertNil(decode(#"{"id":86,"ok":false,"result":"derp"}"#))
        XCTAssertNil(decode(#"{"id":86,"ok":true,"result":{"path":"direct"}}"#))
    }

    func testDirectPathsNeverQueryTailnet() async {
        for (host, expected) in [("192.168.0.9", "局域网"), ("fd00::9", "局域网"), ("2001:db8::9", "IPv6")] {
            let route = MobileMediaRoute(address: host, basePort: 0, lease: nil)
            XCTAssertEqual(route.initialPathLabel, expected)
            let result = await route.samplePath { _ in
                XCTFail("Unexpected stream-path")
                return "derp"
            }
            XCTAssertNil(result)
        }
    }

    @MainActor
    func testMediaLeaseAndCancellation() async {
        let route = MobileMediaRoute(address: "127.0.0.1", basePort: 49000, lease: "media-1")
        XCTAssertEqual(route.initialPathLabel, "Tailscale")
        let result = await route.samplePath { lease in
            XCTAssertFalse(Thread.isMainThread)
            XCTAssertEqual(lease, "media-1")
            return "unknown"
        }
        XCTAssertEqual(result, "unknown")
        let task = Task { @MainActor in await route.samplePath { _ in "direct" } }
        task.cancel()
        let cancelled = await task.value
        XCTAssertNil(cancelled)
    }

    func testPathRemainsVisibleWithoutReceiveRates() {
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "PC", online: true))
        XCTAssertTrue(session.hudText.hasSuffix("— Mbps"))
        session.mediaPathLabel = "Tailscale · Peer Relay"
        XCTAssertTrue(session.hudText.hasSuffix("— Mbps · Tailscale · Peer Relay"))
    }
}
