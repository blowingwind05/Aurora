// SPDX-License-Identifier: GPL-3.0-only
import XCTest
@testable import AuroraMobileKit

private let tail = "100.64.0.9"
private let localIP = "192.168.1.9"
private let publicIP = "[2606:4700::1111]"
private let uuid = "12345678-1234-1234-1234-123456789abc"
private let fingerprint = String(repeating: "ab", count: 32)

private final class RouteFixture: @unchecked Sendable {
    // All request and clock access is serialized by the survey. Tests mutate only between polls.
    var ms: Int64 = 0
    var ipv6 = true
    var hosts = [String]()
    var checks = 0
    var game = 7
    var paired = 1
    var id = uuid
    var delay: Int64 = 5

    func make(first: Bool = true, lan: String? = localIP, active: String = tail) -> PlaybackRoutes {
        PlaybackRoutes(active: active, lan: lan, tailnet: tail, publicIPv6: [publicIP, "127.0.0.1"],
            hostUUID: uuid, certSha256Hex: fingerprint, appID: 7, first: first,
            now: { self.ms }, hasIPv6Route: { _ in self.ipv6 }, fetch: { host, pin in
                XCTAssertEqual(pin, fingerprint)
                self.hosts.append(host)
                self.ms += host == tail ? 90 : self.delay
                let xml = """
                <root status_code="200"><uniqueid>\(self.id)</uniqueid><PairStatus>\(self.paired)</PairStatus>
                <hostname>PC</hostname><appversion>7</appversion><state>SUNSHINE_SERVER_BUSY</state>
                <currentgame>\(self.game)</currentgame></root>
                """
                return Data(xml.utf8)
            })
    }
}

final class PlaybackRoutesTests: XCTestCase {
    func testRouteChangesRetainLogicalIdentityAndSkipBusyControls() throws {
        let original = try XCTUnwrap(SessionSafetyBinding(account: "account", device: uuid, app: 7,
                                                          host: tail, fingerprint: fingerprint))
        let moved = try XCTUnwrap(original.moving(to: localIP))
        XCTAssertEqual(original.id, moved.id)
        XCTAssertEqual(original.scope, moved.scope)
        XCTAssertEqual(moved.host, localIP)
        var session = ActiveStreamSession(device: AuroraDevice(id: "pc", name: "pc", online: true))
        session.device.lanAddress = localIP
        session.device.tailscaleAddress = tail
        session.controlHost = publicIP
        XCTAssertEqual(session.controlDevice.lanAddress, publicIP)
        XCTAssertEqual(session.device.lanAddress, localIP)
        XCTAssertEqual(session.device.tailscaleAddress, tail)
        XCTAssertTrue(session.allowsRouteSwitch)
        session.pendingFps = 60
        XCTAssertFalse(session.allowsRouteSwitch)
        session.pendingFps = nil
        session.privacyBusy = true
        XCTAssertFalse(session.allowsRouteSwitch)
        session.privacyBusy = false
        session.switchingDisplay = true
        XCTAssertFalse(session.allowsRouteSwitch)
    }

    func testFirstHealthyRoundAndDynamicLANStopBeforePublic() async {
        let f = RouteFixture()
        let routes = f.make(lan: nil)
        f.ms = 29_999
        let early = await routes.survey(isCurrent: { true })
        XCTAssertNil(early)
        XCTAssertTrue(f.hosts.isEmpty)
        f.ms += 1
        let winner = await routes.survey(lanHint: { localIP }, isCurrent: { true })
        XCTAssertEqual(winner, .init(address: localIP, kind: 1))
        XCTAssertEqual(f.hosts, [tail, tail, tail, localIP, localIP, localIP])
    }

    func testNetworkChangeAndPeriodicRecheckFromCompletion() async {
        let f = RouteFixture()
        let routes = f.make(lan: nil)
        f.ms = 8000
        let early = await routes.survey(isCurrent: { true })
        XCTAssertNil(early)
        let winner = await routes.survey(networkChanged: true, lanHint: { "192.168.1.1:443" }, isCurrent: { true })
        XCTAssertEqual(winner, .init(address: publicIP, kind: 3))
        XCTAssertEqual(f.hosts, [tail, tail, tail, publicIP, publicIP, publicIP])
        f.ms += 29_999
        let cooling = await routes.survey(isCurrent: { true })
        XCTAssertNil(cooling)
        XCTAssertEqual(f.hosts.count, 6)
        f.ms += 1
        let next = await routes.survey(isCurrent: { true })
        XCTAssertEqual(next, winner)
    }

    func testIPv6ExitReturnsWithoutRecreatingSession() async {
        let f = RouteFixture()
        f.ipv6 = false
        let routes = f.make(lan: nil)
        f.ms = 30_000
        let absent = await routes.survey(isCurrent: { true })
        XCTAssertNil(absent)
        XCTAssertFalse(f.hosts.contains(publicIP))
        f.ipv6 = true
        f.ms += 30_000
        let available = await routes.survey(isCurrent: { true })
        XCTAssertEqual(available, .init(address: publicIP, kind: 3))
    }

    func testHandoffNetworkChangeWakesOnce() async {
        let f = RouteFixture()
        let routes = f.make(first: false, lan: nil)
        f.ms = 500
        let early = await routes.survey(isCurrent: { true })
        XCTAssertNil(early)
        XCTAssertTrue(f.hosts.isEmpty)
        let winner = await routes.survey(networkChanged: true, lanHint: { localIP }, isCurrent: { true })
        XCTAssertEqual(winner, .init(address: localIP, kind: 1))
        XCTAssertEqual(f.hosts, [tail, tail, tail, localIP, localIP, localIP])
        f.ms += 500
        let repeated = await routes.survey(isCurrent: { true })
        XCTAssertNil(repeated)
        XCTAssertEqual(f.hosts.count, 6)
    }

    func testHandoffCooldownAndRecoveryPlaceholder() async {
        let f = RouteFixture()
        let routes = f.make(first: false, lan: nil, active: publicIP)
        f.ms = 9000
        let cooling = await routes.survey(isCurrent: { true })
        XCTAssertNil(cooling)
        let winner = await routes.survey(recovery: true, isCurrent: { true })
        XCTAssertEqual(winner, .init(address: tail, kind: 2))
        XCTAssertEqual(f.hosts, [tail, tail, tail])
    }

    func testRejectWrongAppUUIDPairingLateAndExpiredEpoch() async {
        for mode in 0...4 {
            let f = RouteFixture()
            switch mode {
            case 0: f.game = 8
            case 1: f.id = UUID().uuidString
            case 2: f.paired = 0
            case 3: f.delay = 1501
            default: break
            }
            let winner = await f.make().survey(recovery: true, isCurrent: { mode != 4 || f.hosts.count < 3 })
            XCTAssertNil(winner)
        }
    }

    func testWatchStopsAtVerifiedLANAndSkipsPublic() async {
        let f = RouteFixture()
        let routes = f.make()
        f.ms = 30_000
        let winner = await routes.watch(isCurrent: {
            f.checks += 1
            return f.checks < 24
        })
        XCTAssertEqual(winner, .init(address: localIP, kind: 1))
        XCTAssertEqual(f.hosts, [tail, tail, tail, localIP, localIP, localIP])
    }

    func testHealthyActiveLANStopsPeriodicRound() async {
        let f = RouteFixture()
        let routes = f.make(active: localIP)
        f.ms = 30000
        let winner = await routes.survey(isCurrent: { true })
        XCTAssertNil(winner)
        XCTAssertEqual(f.hosts, [localIP, localIP, localIP])
    }

    func testCancelledCallerDoesNotProbe() async {
        let f = RouteFixture()
        let task = Task {
            withUnsafeCurrentTask { $0?.cancel() }
            return await f.make().survey(recovery: true, isCurrent: { true })
        }
        let result = await task.value
        XCTAssertNil(result)
        XCTAssertTrue(f.hosts.isEmpty)
    }
}
