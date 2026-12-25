// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import XCTest
@testable import AuroraMobileKit

final class OfflineDeviceRemovalTests: XCTestCase {
    private let account = AccountProfile(id: "one", name: "Me", login: "me", network: "net", address: "")
    private let epoch = UUID()
    private let pc = CompanionBinding(peerID: "pc", hostUUID: "de625284-dcc2-4190-8c30-22e176960a10",
        pin: String(repeating: "ab", count: 32), name: "Studio", platform: "windows", presenceUUID: UUID())
    private let peer = CompanionPeer(id: "pc", hostname: "Studio", ipv4: "100.64.0.9", online: true, os: "windows")
    private var device: AuroraDevice { CompanionDiscovery.offline(pc, address: peer.ipv4).device }

    private func storage() throws -> UserDefaults {
        let suite = UUID().uuidString
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        addTeardownBlock { defaults.removePersistentDomain(forName: suite) }
        var inventory = CompanionInventory()
        inventory.attach("192.168.1.7", to: pc)
        XCTAssertTrue(inventory.save(account, defaults: defaults))
        return defaults
    }

    private func request() throws -> OfflineDeviceRemoval {
        try XCTUnwrap(OfflineDeviceRemoval(device: device, binding: pc, profile: account, epoch: epoch))
    }

    func testRemovesCollapsedAliasesAndTheirRoutesOnlyInSelectedAccount() throws {
        let defaults = try storage()
        let alias = CompanionBinding(peerID: "old", hostUUID: pc.hostUUID.uppercased(),
            pin: String(repeating: "cd", count: 32), name: "Old name", platform: "windows", presenceUUID: UUID())
        let announced = CompanionBinding(peerID: "legacy", hostUUID: "", pin: pc.pin, name: "Old",
            platform: "windows", presenceUUID: pc.presenceUUID)
        let other = CompanionBinding(peerID: "other", hostUUID: UUID().uuidString, pin: pc.pin,
            name: pc.name, platform: pc.platform, presenceUUID: pc.presenceUUID)
        var inventory = CompanionInventory.load(account, defaults: defaults)
        inventory.attach("192.168.1.8", to: alias)
        inventory.attach("192.168.1.9", to: announced)
        inventory.attach("192.168.1.10", to: other)
        inventory.direct["192.168.1.11"] = pc.peerID
        var second = account
        second.network = "other"
        inventory.save(account, defaults: defaults)
        inventory.save(second, defaults: defaults)

        let old = CompanionDiscovery.offline(alias, address: "").device
        var unrelated = CompanionDiscovery.offline(other, address: "").device
        unrelated.online = true
        let removed = try request().confirm(profile: account, epoch: epoch, selectedID: device.id,
                                            devices: [unrelated, device, old], defaults: defaults)
        XCTAssertEqual(removed, Set([device.id, old.id]))
        let restored = CompanionInventory.load(account, defaults: defaults)
        XCTAssertEqual(restored.direct, ["192.168.1.10": other.peerID])
        for original in [pc, alias, announced] {
            let retained = try XCTUnwrap(restored.known[original.peerID])
            XCTAssertTrue(retained.matches(original))
            XCTAssertNil(retained.name)
            XCTAssertNil(retained.presenceUUID)
        }
        XCTAssertEqual(restored.known[other.peerID], other)
        let untouched = CompanionInventory.load(second, defaults: defaults)
        XCTAssertEqual(untouched.known, inventory.known)
        XCTAssertEqual(untouched.direct, inventory.direct)
    }

    func testRechecksAccountSelectionBindingAndLiveAliasesAtConfirmation() throws {
        let defaults = try storage()
        let pending = try request()
        var changed = account
        changed.login = "someone-else"
        CompanionInventory.load(account, defaults: defaults).save(changed, defaults: defaults)
        XCTAssertNil(pending.confirm(profile: changed, epoch: epoch, selectedID: device.id, devices: [device], defaults: defaults))
        XCTAssertNil(pending.confirm(profile: account, epoch: UUID(), selectedID: device.id, devices: [device], defaults: defaults))
        XCTAssertNil(pending.confirm(profile: account, epoch: epoch, selectedID: "other", devices: [device], defaults: defaults))
        XCTAssertNil(pending.confirm(profile: account, epoch: epoch, selectedID: device.id, devices: [], defaults: defaults))
        for streaming in [true, false] {
            var live = device
            live.online = !streaming
            live.canStream = streaming
            XCTAssertNil(OfflineDeviceRemoval(device: live, binding: pc, profile: account, epoch: epoch))
            XCTAssertNil(pending.confirm(profile: account, epoch: epoch, selectedID: device.id, devices: [live], defaults: defaults))
            let alias = AuroraDevice(id: "alias", name: "New", online: !streaming, canStream: streaming,
                                     hostUuid: pc.hostUUID.uppercased())
            XCTAssertNil(pending.confirm(profile: account, epoch: epoch, selectedID: device.id,
                                         devices: [device, alias], defaults: defaults))
        }
        XCTAssertEqual(CompanionInventory.load(account, defaults: defaults).known[pc.peerID], pc)
        XCTAssertEqual(CompanionInventory.load(changed, defaults: defaults).known[pc.peerID], pc)
        let replacement = CompanionBinding(peerID: pc.peerID, hostUUID: pc.hostUUID,
            pin: String(repeating: "ef", count: 32), name: pc.name, platform: pc.platform)
        CompanionInventory(known: [pc.peerID: replacement]).save(account, defaults: defaults)
        XCTAssertNil(pending.confirm(profile: account, epoch: epoch, selectedID: device.id, devices: [device], defaults: defaults))
        XCTAssertEqual(CompanionInventory.load(account, defaults: defaults).known[pc.peerID], replacement)
    }

    func testColdStartAfterRemovalRequiresNewAuroraReplyAndKeepsPin() async throws {
        let defaults = try storage()
        let pending = try request()
        XCTAssertNotNil(pending.confirm(profile: account, epoch: epoch, selectedID: device.id,
                                        devices: [device], defaults: defaults))
        var inventory = CompanionInventory.load(account, defaults: defaults)
        let client = AuroraAgentClient()
        var roster = peer
        roster.lan = "192.168.1.7"
        let silent = await CompanionDiscovery.discover([roster], known: inventory.known, client: client, replies: [:])
        XCTAssertTrue(silent.isEmpty)
        let failed = await inventory.scanLAN([roster], probe: { _ in nil })
        XCTAssertTrue(failed.verified.isEmpty)
        let rows = await inventory.merge(silent, peers: [roster], client: client, previous: failed)
        XCTAssertTrue(rows.isEmpty)
        XCTAssertTrue(inventory.direct.isEmpty)

        // Presence can return the card without granting access or changing the pin.
        let reply = DecodedPresencePacket(uuid: UUID().uuidString, platform: "windows", hosting: false, name: "Office")
        let mesh = await CompanionDiscovery.discover([peer], known: inventory.known,
                                                      client: client, replies: [peer.id: reply])
        inventory.recordMesh(mesh, members: [peer.id])
        let returned = await inventory.merge(mesh, peers: [peer], client: client)
        let found = try XCTUnwrap(returned.first)
        XCTAssertTrue(found.binding.matches(pc))
        XCTAssertEqual(found.device.name, "Office")
        XCTAssertTrue(found.device.online)
        XCTAssertFalse(found.device.canStream)
        XCTAssertNil(found.device.certSha256Hex)
        XCTAssertNil(found.device.lanAddress)
        inventory.save(account, defaults: defaults)
        let next = CompanionInventory.load(account, defaults: defaults)
        XCTAssertEqual(next.known[peer.id]?.presenceUUID, UUID(uuidString: reply.uuid))
        let offline = await CompanionDiscovery.discover([peer], known: next.known, client: client, replies: [:])
        XCTAssertEqual(offline.first?.device.online, false)
        XCTAssertEqual(offline.first?.device.name, "Office")
    }

    func testLegacyInventoryRejectsPreRemovalLANProofAndCachedMeshRow() async throws {
        let defaults = try storage()
        let legacy = Data("""
        {"known":{"pc":{"peerID":"pc","hostUUID":"\(pc.hostUUID)","pin":"\(pc.pin)",
        "name":"Studio","platform":"windows"}},"direct":{"192.168.1.7":"pc"}}
        """.utf8)
        defaults.set(legacy, forKey: CompanionInventory.key(account))
        let inventory = CompanionInventory.load(account, defaults: defaults)
        let saved = try XCTUnwrap(inventory.known[peer.id])
        XCTAssertNil(saved.presenceUUID)
        let oldMesh = CompanionDiscovery.offline(saved, address: peer.ipv4)
        var roster = peer
        roster.lan = "192.168.1.7"
        var oldLAN = CompanionDiscovery.offline(saved, address: "192.168.1.7")
        oldLAN.device.online = true
        oldLAN.device.canStream = true
        oldLAN.device.certSha256Hex = saved.pin
        let old = CompanionInventory.LocalScan(attempted: inventory.localRoutes([roster]), verified: [oldLAN])

        let pending = try XCTUnwrap(OfflineDeviceRemoval(device: oldMesh.device, binding: saved,
                                                         profile: account, epoch: epoch))
        XCTAssertNotNil(pending.confirm(profile: account, epoch: epoch, selectedID: oldMesh.device.id,
                                        devices: [oldMesh.device], defaults: defaults))
        var current = CompanionInventory.load(account, defaults: defaults)
        XCTAssertTrue(current.known[peer.id]?.matches(saved) == true)
        let scan = await current.scanLAN([roster], previous: old, probe: { _ in nil })
        guard scan.verified.isEmpty else { return XCTFail("Reused a pre-removal LAN response") }
        let rows = await current.merge([oldMesh], peers: [roster], client: AuroraAgentClient(), previous: scan)
        XCTAssertTrue(rows.isEmpty)
        XCTAssertTrue(current.direct.isEmpty)
    }

    func testVerifiedLANCanRediscoverWithoutRestoringOldAddress() async throws {
        let defaults = try storage()
        let pending = try request()
        XCTAssertNotNil(pending.confirm(profile: account, epoch: epoch, selectedID: device.id,
                                        devices: [device], defaults: defaults))
        let inventory = CompanionInventory.load(account, defaults: defaults)
        XCTAssertTrue(inventory.localRoutes([peer]).isEmpty)
        var roster = peer
        roster.lan = "192.168.1.15"
        let expected = pc
        let scan = await inventory.scanLAN([roster], probe: { route in
            XCTAssertEqual(route.address, "192.168.1.15")
            XCTAssertTrue(route.binding.matches(expected))
            let data = Data("""
            <root status_code="200"><uniqueid>\(expected.hostUUID)</uniqueid><PairStatus>1</PairStatus>
            <hostname>New name</hostname><appversion>7</appversion></root>
            """.utf8)
            return AuroraProtocolService.parsePairedServerInfo(data, host: route.address,
                                                                expectedUUID: expected.hostUUID, rtt: 3)
        })
        let found = try XCTUnwrap(scan.verified.first)
        XCTAssertTrue(found.binding.matches(pc))
        XCTAssertTrue(found.binding.hasHistory)
        XCTAssertEqual(found.binding.name, "New name")
        XCTAssertTrue(found.device.canStream)
        XCTAssertEqual(found.device.lanAddress, roster.lan)
    }

    func testColdSnapshotDropsOnlyMatchingCardsEvenWhenLastDeviceRemoved() throws {
        let defaults = try storage()
        var home = HomeStartup(defaults: defaults)
        home.observe(.connected, profile: account, discover: true)
        let other = AuroraDevice(id: "other", name: device.name, online: false, canStream: false)
        home.finish([device, other], for: account, warming: false, coverKeys: [device.id: "first", other.id: "second"])
        var changed = account
        changed.network = "other"
        home.removeCards(["first"], for: changed)
        XCTAssertEqual(home.cards.count, 2)
        home.removeCards(["first"], for: account)
        XCTAssertEqual(HomeStartup(defaults: defaults).cards.compactMap(\.coverKey), ["second"])
        home.removeCards(["second"], for: account)
        let cold = HomeStartup(defaults: defaults)
        XCTAssertTrue(cold.cards.isEmpty)
        XCTAssertEqual(cold.preview?.login, account.login)
    }
}
