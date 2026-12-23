// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import XCTest
@testable import AuroraMobileKit

final class LANStartupTests: XCTestCase {
    private let peer = CompanionPeer(id: "peer", hostname: "PC", ipv4: "100.64.0.9",
                                     online: true, os: "windows", lan: "192.168.1.8")
    private let saved = CompanionBinding(peerID: "peer", hostUUID: "de625284-dcc2-4190-8c30-22e176960a10",
                                         pin: String(repeating: "ab", count: 32), name: "PC", platform: "windows")
    private var inventory: CompanionInventory {
        var value = CompanionInventory()
        value.attach("192.168.1.7", to: saved)
        return value
    }

    private static func paired(_ id: String) -> AuroraProtocolService.ServerInfo? {
        let data = Data("""
        <root status_code="200"><uniqueid>\(id)</uniqueid><PairStatus>1</PairStatus>
        <hostname>PC</hostname><appversion>7</appversion></root>
        """.utf8)
        return AuroraProtocolService.parsePairedServerInfo(data, host: "192.168.1.7", expectedUUID: id, rtt: 3)
    }

    func testOnlyAdmitRosterMembersAndDeduplicateHints() {
        XCTAssertTrue(inventory.localRoutes([]).isEmpty)
        XCTAssertEqual(inventory.localRoutes([peer]).map(\.address), ["192.168.1.8", "192.168.1.7"])
        var same = peer
        same.lan = "192.168.1.7"
        XCTAssertEqual(inventory.localRoutes([same, same]).count, 1)
        let offline = CompanionPeer(id: peer.id, hostname: "PC", ipv4: peer.ipv4, online: false, os: "")
        XCTAssertEqual(inventory.localRoutes([offline]).map(\.address), ["192.168.1.7"])
        var invalid = inventory
        invalid.known[peer.id] = CompanionBinding(peerID: "another", hostUUID: saved.hostUUID,
                                                   pin: saved.pin, name: saved.name, platform: saved.platform)
        XCTAssertTrue(invalid.localRoutes([peer]).isEmpty)
        invalid.known[peer.id] = CompanionBinding(peerID: peer.id, hostUUID: saved.hostUUID,
                                                   pin: "", name: saved.name, platform: saved.platform)
        XCTAssertTrue(invalid.localRoutes([peer]).isEmpty)
    }

    @MainActor private final class Events {
        var published: [CompanionHost] = []
        var slowFinished = false
    }

    @MainActor func testFastAddressPublishesWhileOtherProbeIsOutstanding() async throws {
        let events = Events()
        let scan = await inventory.scanLAN([peer], probe: { candidate in
            if candidate.address == "192.168.1.8" {
                for _ in 0..<100 {
                    if await MainActor.run(body: { !events.published.isEmpty }) { break }
                    try? await Task.sleep(for: .milliseconds(5))
                }
                await MainActor.run { events.slowFinished = true }
                return nil
            }
            return Self.paired(candidate.binding.hostUUID)
        }, ready: { host in
            XCTAssertFalse(events.slowFinished)
            events.published.append(host)
        })
        let device = try XCTUnwrap(events.published.first?.device)
        XCTAssertTrue(device.online && device.canStream)
        XCTAssertEqual(device.certSha256Hex, saved.pin)
        XCTAssertEqual(device.lanAddress, "192.168.1.7")
        XCTAssertFalse(device.supportsPower || device.supportsClipboard)
        XCTAssertEqual(scan.verified.count, 1)
        let same = await inventory.scanLAN([peer], previous: scan, probe: { _ in
            XCTFail("A second pass must not reopen the same TLS endpoint")
            return nil
        })
        XCTAssertEqual(same.verified.count, 1)
        let removed = await inventory.scanLAN([], previous: scan)
        XCTAssertTrue(removed.verified.isEmpty)
    }

    func testStaleEvidenceCannotMoveToAnotherCertificate() async {
        let first = await inventory.scanLAN([peer], probe: { Self.paired($0.binding.hostUUID) })
        XCTAssertFalse(first.verified.isEmpty)
        var changed = inventory
        changed.known[peer.id] = CompanionBinding(peerID: peer.id, hostUUID: saved.hostUUID,
                                                 pin: String(repeating: "cd", count: 32), name: "PC", platform: "windows")
        let second = await changed.scanLAN([peer], previous: first, probe: { _ in nil },
                                           ready: { _ in XCTFail("Stale proof reused") })
        XCTAssertTrue(second.verified.isEmpty)
    }

    func testWrongUUIDAndMissingProofCannotPublish() async {
        let scan = await inventory.scanLAN([peer], probe: { route in
            route.address == "192.168.1.7" ? Self.paired(UUID().uuidString) : nil
        }, ready: { _ in XCTFail("No verified binding") })
        XCTAssertTrue(scan.verified.isEmpty)
    }

    func testPartialCardsStayScopedAndDoNotOverwritePreview() throws {
        let suite = UUID().uuidString
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        let owner = AccountProfile(id: "a", name: "Alice", login: "alice", network: "net", address: "100.64.0.1")
        var other = owner
        other.network = "other"
        let first = AuroraDevice(id: "one", name: "Desktop", online: true)
        let second = AuroraDevice(id: "two", name: "Laptop", online: true)
        var home = HomeStartup(defaults: defaults)
        home.observe(.connected, profile: owner, discover: true)
        home.finish([first, second], for: owner, warming: false, coverKeys: ["one": "key1", "two": "key2"])
        var cold = HomeStartup(defaults: defaults)
        XCTAssertFalse(cold.stageLAN(id: first.id, coverKey: "key1", for: owner))
        cold.observe(.connected, profile: owner, discover: true)
        XCTAssertFalse(cold.stageLAN(id: first.id, coverKey: "key1", for: other))
        XCTAssertTrue(cold.stageLAN(id: first.id, coverKey: "key1", for: owner))
        XCTAssertEqual(cold.remainingCards.map(\.name), ["Laptop"])
        XCTAssertEqual(HomeStartup(defaults: defaults).cards, home.cards)
        XCTAssertTrue(HomeStartup(defaults: defaults).liveLANKeys.isEmpty)
        cold.removeLAN([first.id])
        XCTAssertEqual(cold.remainingCards, home.cards)
        XCTAssertTrue(cold.stageLAN(id: first.id, coverKey: "key1", for: owner))
        cold.observe(.needsLogin, profile: owner, discover: false)
        XCTAssertTrue(cold.liveLANKeys.isEmpty)
        XCTAssertTrue(cold.cards.isEmpty)
    }
}
