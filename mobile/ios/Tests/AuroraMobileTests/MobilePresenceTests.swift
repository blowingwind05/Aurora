// SPDX-License-Identifier: GPL-3.0-only
import XCTest
@testable import AuroraMobileKit

final class MobilePresenceTests: XCTestCase {
    func testKnownPeerSurvivesNoReplyButRemovedPeerCannotReturnThroughLAN() async {
        let peer = CompanionPeer(id: "pc", hostname: "Studio", ipv4: "100.64.0.2", online: false, os: "")
        let binding = CompanionBinding(peerID: peer.id, hostUUID: UUID().uuidString,
                                       pin: String(repeating: "ab", count: 32), name: "Studio", platform: "windows")
        var inventory = CompanionInventory()
        inventory.attach("192.168.1.9", to: binding)
        let client = AuroraAgentClient()
        let rows = await CompanionDiscovery.discover([peer], known: inventory.known, client: client, replies: [:])
        XCTAssertEqual(rows.count, 1)
        XCTAssertEqual(rows.first?.device.online, false)
        let removed = await inventory.merge(rows, peers: [], client: client)
        XCTAssertTrue(removed.isEmpty)
    }

    func testTailnetServicesNeverBecomeDiscoveryOrLANRoutes() {
        for address in ["100.100.100.100", "100.115.92.1", "100.101.102.103",
                        "fd7a:115c:a1e0::53", "[fd7a:115c:a1e0:b1a::1]"] {
            XCTAssertTrue(AuroraTLSRoute.isTailnet(address))
            XCTAssertEqual(MobileAddressKind(address), .tailnetReserved)
            let peer = CompanionPeer(id: "pc", hostname: "PC", ipv4: address,
                                     online: true, os: "windows", lan: "192.168.1.9")
            XCTAssertFalse(peer.isNode)
            XCTAssertNil(peer.lanCandidate)
        }
        XCTAssertEqual(MobileAddressKind("fd7a:115c:a1e0::1"), .tailnetNode)
        XCTAssertEqual(MobileAddressKind("[2606:4700::1111]"), .publicIPv6)
        XCTAssertEqual(MobileAddressKind("fd00::1"), .other)
    }

    func testLANHintsAndOfflineInventory() {
        var peer = CompanionPeer(id: "pc", hostname: "PC", ipv4: "100.64.0.9",
                                 online: true, os: "windows", lan: "192.168.1.9")
        XCTAssertTrue(peer.isNode)
        XCTAssertEqual(peer.lanCandidate, "192.168.1.9")
        let binding = CompanionBinding(peerID: "pc", hostUUID: UUID().uuidString,
                                       pin: String(repeating: "ab", count: 32), name: "PC", platform: "windows")
        var inventory = CompanionInventory()
        inventory.attach("192.168.1.9", to: binding)
        for address in ["127.0.0.1", "224.0.0.1", "100.64.0.9", "100.100.100.100",
                        "pc.local", "192.168.1.9\0x", "2606:4700::1111"] {
            peer.lan = address
            XCTAssertNil(peer.lanCandidate)
            inventory.attach(address, to: binding)
        }
        XCTAssertEqual(inventory.direct, ["192.168.1.9": "pc"])
        let host = CompanionDiscovery.offline(binding, address: "100.100.100.100")
        XCTAssertNil(host.device.lanAddress)
        XCTAssertNil(host.device.tailscaleAddress)
        let rows = CompanionInventory.catalog(mesh: [host], local: [])
        XCTAssertEqual(rows.first?.device.name, "PC")
        XCTAssertEqual(rows.first?.device.online, false)
    }

    func testAccountStateUsesExactUTF8Length() {
        XCTAssertEqual(MobileTailnetState("Running"), .connected)
        XCTAssertEqual(MobileTailnetState("NoState"), .starting)
        XCTAssertEqual(MobileTailnetState("Starting"), .starting)
        XCTAssertEqual(MobileTailnetState("Stopped"), .stopped)
        XCTAssertEqual(MobileTailnetState("NeedsLogin"), .needsLogin)
        XCTAssertEqual(MobileTailnetState("NeedsMachineAuth"), .needsApproval)
        for invalid in ["", "Running\0extra", "running", "Running ", "未知"] {
            XCTAssertEqual(MobileTailnetState(invalid), .unknown)
        }
    }

    func testPausedToolsAndWakeSender() {
        for view in [MobileView.fileHub, .terminal, .portForward] {
            XCTAssertFalse(view.isAvailable)
        }
        for view in [MobileView.stream, .devices, .more, .account] {
            XCTAssertTrue(view.isAvailable)
        }
        XCTAssertFalse(AuroraAgentClient.sendWakeOnLan(macAddress: "D8:BB:C1:4A:82:19"))
        XCTAssertFalse(AuroraAgentClient.sendWakeOnLan(macAddress: "D8:BB:C1:4A:82:19", host: "127.0.0.1", port: 7))
    }
}
