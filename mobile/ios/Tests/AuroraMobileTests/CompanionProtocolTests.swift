// SPDX-License-Identifier: GPL-3.0-only
import CryptoKit
import Foundation
import Network
import Security
import XCTest
import ImageIO
import UniformTypeIdentifiers
@testable import AuroraMobileKit

final class CompanionProtocolTests: XCTestCase {
    private let hostID = "f102146d-58ca-421d-9cd5-e8d0bb81a795"
    private let pin = String(repeating: "a6", count: 32)

    func testDeviceCoverDeadlinesSurviveRediscoveryAndSuspension() async throws {
        let account = AccountProfile(id: "alice", name: "", login: "a", network: "net", address: "")
        let binding = CompanionBinding(peerID: "pc", hostUUID: hostID, pin: pin, name: "PC", platform: "windows")
        let inventory = CompanionInventory(known: ["pc": binding])
        var host = CompanionDiscovery.offline(binding, address: "100.64.0.2")
        let offline = try XCTUnwrap(DeviceCoverTarget(host, account: account, inventory: inventory))
        host.device.online = true
        host.device.certSha256Hex = pin
        let live = try XCTUnwrap(DeviceCoverTarget(host, account: account, inventory: inventory))
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: directory) }
        let cache = DeviceCoverCache(directory: directory)
        let start = ContinuousClock.now
        XCTAssertEqual(DeviceCoverCache.refreshInterval, .seconds(120))
        let idle = await cache.nextCheck(for: [offline], now: start)
        XCTAssertNil(idle)
        _ = await cache.refresh(offline, revision: "", now: start) { _, _, _ in
            XCTFail("Offline cards cannot initiate requests")
            return nil
        }
        let first = await cache.nextCheck(for: [live], now: start)
        XCTAssertEqual(first, start)
        actor Requests {
            var times: [Int] = []
            func record(_ second: Int) { times.append(second) }
        }
        let requests = Requests()
        _ = await cache.refresh(live, revision: "", now: start) { _, _, _ in
            await requests.record(0)
            return nil
        }
        let removed = await cache.nextCheck(for: [], now: start + .seconds(5))
        XCTAssertNil(removed)
        host.device.tailscaleAddress = "100.64.0.3"
        let rediscovered = try XCTUnwrap(DeviceCoverTarget(host, account: account, inventory: inventory))
        XCTAssertEqual(rediscovered.key, live.key)
        let due = await cache.nextCheck(for: [rediscovered], now: start + .seconds(5))
        XCTAssertEqual(due, start + .seconds(120))
        for seconds in [5, 119] {
            _ = await cache.refresh(rediscovered, revision: "", now: start + .seconds(seconds)) { _, _, _ in
                XCTFail("Failure or a new route must not shorten the interval")
                return nil
            }
        }
        // Repeated observations either side of a boundary must not rebase
        // the clock. Missing several intervals produces a single catch-up.
        for seconds in [120, 121, 239, 240, 241, 359, 360, 800, 800, 919] {
            _ = await cache.refresh(rediscovered, revision: "", now: start + .seconds(seconds)) { address, _, _ in
                XCTAssertEqual(address, "100.64.0.3")
                await requests.record(seconds)
                return (200, Data())
            }
        }
        let times = await requests.times
        XCTAssertEqual(times, [0, 120, 240, 360, 800])
        let next = await cache.nextCheck(for: [offline, rediscovered], now: start + .seconds(919))
        XCTAssertEqual(next, start + .seconds(920))
    }

    func testDeviceCoverCacheAndConditionalFallback() async throws {
        let account = AccountProfile(id: "alice", name: "", login: "a", network: "net", address: "")
        let binding = CompanionBinding(peerID: "pc", hostUUID: hostID, pin: pin, name: "PC", platform: "windows")
        var inventory = CompanionInventory(known: ["pc": binding])
        let offline = CompanionDiscovery.offline(binding, address: "100.64.0.2")
        var live = offline
        live.device.online = true
        live.device.certSha256Hex = pin
        live.device.lanAddress = "192.168.1.20"
        XCTAssertEqual(DeviceCoverTarget(live, account: account, inventory: inventory)?.routes, ["100.64.0.2"])
        inventory.attach("192.168.1.20", to: binding)
        let target = try XCTUnwrap(DeviceCoverTarget(live, account: account, inventory: inventory))
        XCTAssertEqual(target.routes, ["192.168.1.20", "100.64.0.2"])
        XCTAssertNil(DeviceCoverTarget(live, account: account, inventory: CompanionInventory()))
        let saved = try XCTUnwrap(DeviceCoverTarget(offline, account: account, inventory: inventory))
        XCTAssertEqual(saved.key, target.key)
        XCTAssertTrue(saved.routes.isEmpty)
        var other = account
        other.login = "different"
        let isolated = try XCTUnwrap(DeviceCoverTarget(live, account: other, inventory: inventory))
        XCTAssertNotEqual(target.key, isolated.key)

        let directory = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: directory) }
        let cache = DeviceCoverCache(directory: directory)
        let empty = await cache.cached(target)
        XCTAssertNil(empty)
        let pixels = try XCTUnwrap(CGContext(data: nil, width: 8, height: 6, bitsPerComponent: 8,
            bytesPerRow: 32, space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue))
        let output = NSMutableData()
        let encoder = try XCTUnwrap(CGImageDestinationCreateWithData(output as CFMutableData,
            UTType.jpeg.identifier as CFString, 1, nil))
        CGImageDestinationAddImage(encoder, try XCTUnwrap(pixels.makeImage()), nil)
        XCTAssertTrue(CGImageDestinationFinalize(encoder))
        let jpeg = output as Data
        let revision = SHA256.hash(data: jpeg).map { String(format: "%02X", $0) }.joined()
        let first = await cache.refresh(target, revision: "") { host, identity, query in
            XCTAssertEqual(query, "revision=")
            XCTAssertTrue(binding.matches(identity))
            return host == "192.168.1.20" ? nil : (200, jpeg)
        }
        XCTAssertEqual(first?.revision, revision)
        _ = await cache.refresh(target, revision: revision) { _, _, _ in
            XCTFail("cooldown must skip the request")
            return nil
        }
        var versioned = target
        versioned.wallpaperRevision = revision.prefix(16).lowercased()
        let cold = DeviceCoverCache(directory: directory)
        let disk = await cold.cached(versioned)
        let cachedRevision = try XCTUnwrap(disk?.revision)
        let now = ContinuousClock.now
        let idle = await cold.nextCheck(for: [versioned], revisions: [target.key: cachedRevision],
                                        now: now + .seconds(600))
        XCTAssertNil(idle)
        _ = await cold.refresh(versioned, revision: cachedRevision, now: now + .seconds(600)) { _, _, _ in
            XCTFail("A matching disk preview never polls HTTPS")
            return nil
        }
        let retryCold = DeviceCoverCache(directory: directory)
        _ = await retryCold.refresh(versioned, revision: "", now: now) { _, _, _ in nil }
        let coldDeadline = await retryCold.nextCheck(for: [versioned], now: now + .seconds(1))
        XCTAssertEqual(coldDeadline, now + .seconds(15))
        let firstCache = DeviceCoverCache(directory: directory.appendingPathComponent("authorized"))
        _ = await firstCache.refresh(versioned, revision: "") { _, _, _ in (403, Data()) }
        let granted = await firstCache.firstAfterAuthorization(versioned) { _, _, query in
            XCTAssertEqual(query, "revision=")
            return (200, jpeg)
        }
        XCTAssertEqual(granted?.revision, revision)
        let retainedFirst = await firstCache.firstAfterAuthorization(versioned) { _, _, _ in
            XCTFail("Session startup must retain a cached first image")
            return nil
        }
        XCTAssertEqual(retainedFirst?.revision, revision)
        let concurrent = versioned
        let missing = await cold.refresh(versioned, revision: "", now: now + .seconds(601)) { _, _, query in
            _ = await cold.refresh(concurrent, revision: "", now: now + .seconds(601)) { _, _, _ in
                XCTFail("Only one request per device may run at once")
                return nil
            }
            XCTAssertEqual(query, "revision=")
            return (200, jpeg)
        }
        XCTAssertEqual(missing?.revision, revision)
        let evicted = await cold.nextCheck(for: [versioned], now: now + .seconds(602))
        XCTAssertEqual(evicted, now + .seconds(602))
        versioned.wallpaperRevision = "0123456789abcdef"
        let changed = await cold.nextCheck(for: [versioned], revisions: [target.key: revision],
                                           now: now + .seconds(602))
        XCTAssertEqual(changed, now + .seconds(602))
        _ = await cold.refresh(versioned, revision: revision, now: now + .seconds(602)) { _, _, query in
            XCTAssertEqual(query, "revision=" + revision)
            return (204, Data())
        }
        _ = await cold.refresh(versioned, revision: revision, now: now + .seconds(603)) { _, _, _ in
            XCTFail("An unchanged stale hint must be rate limited")
            return nil
        }
        let retryAt = await cold.nextCheck(for: [versioned], revisions: [target.key: revision],
                                           now: now + .seconds(603))
        XCTAssertEqual(retryAt, now + .seconds(722))
        versioned.wallpaperRevision = "fedcba9876543210"
        let newer = await cold.nextCheck(for: [versioned], revisions: [target.key: revision],
                                         now: now + .seconds(604))
        XCTAssertEqual(newer, now + .seconds(604))
        let leaked = await cache.cached(isolated)
        XCTAssertNil(leaked)
        let reopened = DeviceCoverCache(directory: directory)
        let old = await reopened.cached(saved)
        XCTAssertEqual(old?.image.width, 8)
        let startup = await reopened.cached(key: saved.key)
        XCTAssertEqual(startup?.revision, revision)
        let invalidKey = await reopened.cached(key: "../" + saved.key)
        XCTAssertNil(invalidKey)
        let unchanged = await reopened.refresh(target, revision: old?.revision ?? "") { host, _, query in
            XCTAssertEqual(host, "192.168.1.20")
            XCTAssertEqual(query, "revision=" + revision)
            return (204, Data())
        }
        XCTAssertNil(unchanged)
        let invalid = await DeviceCoverCache(directory: directory).refresh(target, revision: revision) { _, _, _ in
            (200, Data([0xff, 0xd8, 0xff, 0xd9]))
        }
        XCTAssertNil(invalid)
        let retained = await reopened.cached(saved)
        XCTAssertEqual(retained?.revision, revision)

        let cancelled = Task {
            await cache.refresh(isolated, revision: "") { _, _, _ in
                withUnsafeCurrentTask { $0?.cancel() }
                return (200, jpeg)
            }
        }
        let stale = await cancelled.value
        let staleFile = await cache.cached(isolated)
        XCTAssertNil(stale)
        XCTAssertNil(staleFile)
        _ = await cache.refresh(isolated, revision: "") { _, _, _ in
            XCTFail("A cancelled transfer already consumed this check")
            return nil
        }

        let start = ContinuousClock.now
        let retry = DeviceCoverCache(directory: directory)
        _ = await retry.refresh(target, revision: revision, now: start, renew: {
            XCTFail("Invalid image data must not trigger authorization")
            return nil
        }) { _, _, _ in (200, Data()) }
        let stillCached = await retry.cached(saved)
        XCTAssertEqual(stillCached?.revision, revision)

        actor Attempts {
            var hosts: [String] = []
            func record(_ host: String) -> Int {
                hosts.append(host)
                return hosts.count
            }
        }
        let failed = Attempts()
        _ = await retry.refresh(target, revision: revision, now: start + .seconds(120), renew: {
            _ = await failed.record("renew")
            return nil
        }) { host, _, _ in
            _ = await failed.record(host)
            return nil
        }
        let failures = await failed.hosts
        XCTAssertEqual(failures, ["192.168.1.20", "100.64.0.2", "renew"])
        let attempts = Attempts()
        _ = await retry.refresh(target, revision: revision, now: start + .seconds(240), renew: {
            _ = await attempts.record("renew")
            return "100.64.0.2"
        }) { host, identity, query in
            XCTAssertTrue(binding.matches(identity))
            XCTAssertEqual(query, "revision=" + revision)
            let step = await attempts.record(host)
            return (step == 4 ? 204 : 403, Data())
        }
        let sequence = await attempts.hosts
        XCTAssertEqual(sequence, ["192.168.1.20", "100.64.0.2", "renew", "100.64.0.2"])
        _ = await retry.refresh(target, revision: revision, now: start + .seconds(359)) { _, _, _ in
            XCTFail("Confirmed unchanged cover should enter cooldown")
            return nil
        }
    }

    func testStockDesktopUsesVerifiedHostState() throws {
        let desktop = try XCTUnwrap(AuroraDevice.defaultApps.first)
        XCTAssertTrue(desktop.isDesktop)
        XCTAssertEqual(desktop.id, 881448767)
        typealias Action = AuroraProtocolService.StreamAction
        for (game, expected) in [(0, Action.launch), (desktop.id, .resume), (77, .busy)] {
            let state = game == 0 ? "SUNSHINE_SERVER_FREE" : "SUNSHINE_SERVER_BUSY"
            let xml = """
            <root status_code="200"><uniqueid>\(hostID)</uniqueid><PairStatus>1</PairStatus>
            <hostname>PC</hostname><appversion>7</appversion><state>\(state)</state>
            <currentgame>\(game)</currentgame></root>
            """
            let info = try XCTUnwrap(AuroraProtocolService.parsePairedServerInfo(
                Data(xml.utf8), host: "100.64.0.2", expectedUUID: hostID, rtt: 1))
            XCTAssertEqual(Action.resolve(currentGame: info.currentGame, appID: desktop.id), expected)
        }
    }

    func testControlPrefersDirectWithoutSelectingAnInterface() {
        let pairing = NWParameters.auroraControl(tls: nil)
        let companion = NWParameters.auroraControl(tls: NWProtocolTLS.Options())
        let defaults = NWParameters.tcp
        for parameters in [pairing, companion] {
            XCTAssertTrue(parameters.preferNoProxies)
            XCTAssertNil(parameters.requiredInterface)
            XCTAssertEqual(parameters.requiredInterfaceType, defaults.requiredInterfaceType)
            XCTAssertEqual(parameters.prohibitedInterfaceTypes, defaults.prohibitedInterfaceTypes)
            XCTAssertEqual(parameters.multipathServiceType, defaults.multipathServiceType)
        }
        XCTAssertTrue(pairing.defaultProtocolStack.applicationProtocols.isEmpty)
        XCTAssertEqual(companion.defaultProtocolStack.applicationProtocols.count, 1)
        XCTAssertEqual(AuroraProtocolService.pinnedConfiguration(4).connectionProxyDictionary?.count, 0)
    }

    func testStrictLeafDigestAndLiteralEndpoint() throws {
        let bytes = Data("host certificate".utf8)
        let digest = SHA256.hash(data: bytes).map { String(format: "%02X", $0) }.joined()
        let expected = try XCTUnwrap(AuroraHostPin(digest))
        XCTAssertEqual(expected, AuroraHostPin(digest.lowercased()))
        XCTAssertNil(AuroraHostPin(String(digest.dropLast()) + "\0"))
        XCTAssertNil(AuroraHostPin(String(digest.dropLast()) + "Ｇ"))
        XCTAssertTrue(expected.matches(der: bytes))
        XCTAssertFalse(expected.matches(der: bytes + Data([0])))
        XCTAssertEqual(expected.hex, digest.lowercased())
        for invalid in ["", digest + " ", String(digest.dropFirst()), String(repeating: "G", count: 64)] {
            XCTAssertNil(AuroraHostPin(invalid))
        }
        XCTAssertEqual(AuroraTLSRoute.literal("[2001:db8::1]"), AuroraTLSRoute.literal("2001:db8::1"))
        XCTAssertNotNil(AuroraTLSRoute.literal("2001:db8::1"))
        for bad in ["host/path", "10.0.0.1@host", "10.0.0.1:80", "10.0.0.1\0.other"] {
            XCTAssertNil(AuroraTLSRoute.literal(bad))
        }
        XCTAssertTrue(AuroraTLSRoute.isTailnet("100.64.0.1"))
        XCTAssertTrue(AuroraTLSRoute.isTailnet("100.127.255.254"))
        XCTAssertFalse(AuroraTLSRoute.isTailnet("100.128.0.1"))
        XCTAssertTrue(AuroraTLSRoute.isTailnet("fd7a:115c:a1e0::1"))
    }

    func testSelfSignedPCTrustIsSpecificToItsLeaf() throws {
        let key = try AuroraClientIdentity.ClientCertificate.makeKey()
        let der = try AuroraClientIdentity.ClientCertificate.makeDER(for: key)
        let cert = try XCTUnwrap(SecCertificateCreateWithData(nil, der as CFData))
        var result: SecTrust?
        let policy = SecPolicyCreateSSL(true, "127.0.0.1" as CFString)
        XCTAssertEqual(SecTrustCreateWithCertificates(cert, policy, &result), errSecSuccess)
        let trust = try XCTUnwrap(result)
        let correct = SHA256.hash(data: der).map { String(format: "%02x", $0) }.joined()
        XCTAssertFalse(try XCTUnwrap(AuroraHostPin(pin)).verify(trust))
        XCTAssertTrue(try XCTUnwrap(AuroraHostPin(correct)).verify(trust))
        XCTAssertFalse(try XCTUnwrap(AuroraHostPin(pin)).verify(trust))
    }

    func testRPCFrameAndClipboardBounds() throws {
        let data = try AuroraAgentClient.frame(id: 9, method: "clipboard.set", params: ["text": "one\ntwo"])
        XCTAssertFalse(data.contains(10))
        let frame = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        XCTAssertEqual(Set(frame.keys), ["jsonrpc", "id", "method", "params"])
        XCTAssertEqual(frame["jsonrpc"] as? String, "2.0")
        XCTAssertEqual(frame["id"] as? Int, 9)
        let maximum = String(repeating: "é", count: 128 * 1024)
        XCTAssertTrue(AuroraAgentClient.validClipboard(""))
        XCTAssertTrue(AuroraAgentClient.validClipboard(String(repeating: "🌐", count: 65536)))
        XCTAssertFalse(AuroraAgentClient.validClipboard("end\0"))
        XCTAssertTrue(AuroraAgentClient.validClipboard(maximum))
        XCTAssertFalse(AuroraAgentClient.validClipboard(maximum + "!"))
        XCTAssertFalse(AuroraAgentClient.validClipboard("one\0two"))
        XCTAssertThrowsError(try AuroraAgentClient.frame(id: 1, method: "test",
            params: ["payload": String(repeating: "x", count: 4 * 1024 * 1024)]))
    }

    func testClipboardRequiresStringField() throws {
        func read(_ result: String) throws -> AuroraAgentClient.ClipboardResult {
            let frame = #"{"jsonrpc":"2.0","id":7,"result":\#(result)}"#
            return try AuroraAgentClient.decodeResult(Data(frame.utf8), requestId: 7)
        }
        XCTAssertTrue(try read(#"{"text":""}"#).text.isEmpty)
        for invalid in ["{}", #"{"text":null}"#, #"{"text":1}"#, #"{"text":true}"#, #"{"text":[]}"#] {
            XCTAssertThrowsError(try read(invalid))
        }
    }

    func testAgentResponseRequiresOnlyAnObjectResult() throws {
        func decode(_ frame: String) throws -> [String: Bool] {
            try AuroraAgentClient.decodeResult(Data(frame.utf8), requestId: 7)
        }
        let good = #"{"jsonrpc":"2.0","id":7,"result":{"ok":true}}"#
        XCTAssertEqual(try decode(good), ["ok": true])
        XCTAssertThrowsError(try decode(#"{"jsonrpc":"2.0","id":7,"result":{"ok":"true"}}"#))
        XCTAssertThrowsError(try decode(#"{"jsonrpc":"2.0","id":7,"result":{"ok":1}}"#))
        for invalid in [
            good.replacingOccurrences(of: "2.0", with: "1.0"),
            good.replacingOccurrences(of: "7", with: "8"),
            good.replacingOccurrences(of: "7", with: #""7""#),
            #"{"jsonrpc":"2.0","id":7,"result":{},"error":null}"#,
            #"{"jsonrpc":"2.0","id":7,"result":{},"error":{}}"#,
            #"{"jsonrpc":"2.0","id":7,"error":{}}"#,
            #"{"jsonrpc":"2.0","id":7,"result":null}"#,
            #"{"jsonrpc":"2.0","id":7,"result":[]}"#,
            #"{"jsonrpc":"2.0","id":7}"#
        ] { XCTAssertThrowsError(try decode(invalid)) }
    }

    func testReadOnlyLockState() throws {
        func state(_ json: String) throws -> Bool? {
            try JSONDecoder().decode(AuroraAgentLockState.self, from: Data(json.utf8)).locked
        }
        XCTAssertEqual(try state(#"{"locked":true,"supported":false,"sessionStateKnown":true,"lockCurtain":true}"#), true)
        XCTAssertNil(try state(#"{"locked":false,"supported":true,"sessionStateKnown":false}"#))
        XCTAssertNil(try state(#"{"locked":false,"supported":false}"#))
        XCTAssertNil(try state(#"{"locked":false,"supported":true,"lockCurtain":true}"#))
        XCTAssertEqual(try state(#"{"locked":false,"supported":true,"sessionStateKnown":true}"#), false)
        XCTAssertThrowsError(try state(#"{"locked":false,"supported":true,"sessionStateKnown":null}"#))
        XCTAssertThrowsError(try state(#"{"supported":true}"#))
    }

    func testUnlockLockStateSnapshots() throws {
        func decode(_ json: String) throws -> AuroraAgentLockState {
            try JSONDecoder().decode(AuroraAgentLockState.self, from: Data(json.utf8))
        }
        let legacy = try decode(#"{"locked":true,"supported":true}"#)
        XCTAssertEqual(legacy, .init(rawLocked: true, supported: true))
        XCTAssertNil(legacy.locked)
        let old = try decode(#"{"locked":false}"#)
        XCTAssertEqual(old, .init(rawLocked: false))
        let curtain = try decode(#"{"locked":true,"supported":false,"sessionStateKnown":true}"#)
        XCTAssertEqual(curtain, .init(rawLocked: true, sessionStateKnown: true))
        XCTAssertEqual(curtain.locked, true)
        let unfocused = try decode(#"{"locked":true,"supported":true,"focusSupported":true,"passwordFocused":false,"sessionStateKnown":true}"#)
        XCTAssertEqual(unfocused, .init(rawLocked: true, supported: true, focusSupported: true, sessionStateKnown: true))
        let focused = try decode(#"{"locked":true,"supported":true,"focusSupported":true,"passwordFocused":true,"sessionStateKnown":true}"#)
        XCTAssertEqual(focused, .init(rawLocked: true, supported: true, focusSupported: true, passwordFocused: true,
                                      sessionStateKnown: true))
        let unknown = try decode(#"{"locked":false,"supported":false,"sessionStateKnown":false}"#)
        XCTAssertEqual(unknown, .init(rawLocked: false))
        XCTAssertNil(unknown.locked)
    }

    func testFeatureMembershipUsesAdvertisedProtocolOnly() throws {
        let json = #"{"protocol":"AURORA/AGENT/1","hostname":"PC","os":"windows","arch":"amd64","agentVersion":"0.8.0","displays":[],"features":["lockState","clipboard","files","power","terminalX"]}"#
        let binding = CompanionBinding(peerID: "abc", hostUUID: hostID, pin: pin, name: "PC", platform: "windows")
        var host = CompanionDiscovery.offline(binding, address: "100.64.0.9")
        XCTAssertFalse(host.device.supportsFiles)
        host.apply(try JSONDecoder().decode(AuroraAgentCapabilities.self, from: Data(json.utf8)))
        XCTAssertTrue(host.device.supportsPower && host.device.supportsFiles)
        XCTAssertFalse(host.device.supportsClipboard)
        let upgraded = json.replacingOccurrences(of: #""clipboard""#, with: #""clipboard","clipboardV3""#)
        host.apply(try JSONDecoder().decode(AuroraAgentCapabilities.self, from: Data(upgraded.utf8)))
        XCTAssertTrue(host.device.supportsClipboard)
        XCTAssertFalse(host.device.supportsTerminal)
        let wrong = json.replacingOccurrences(of: "AGENT/1", with: "AGENT/2")
        host.apply(try JSONDecoder().decode(AuroraAgentCapabilities.self, from: Data(wrong.utf8)))
        XCTAssertFalse(host.device.supportsFiles || host.device.supportsClipboard || host.device.supportsPower)
        let missing = json.replacingOccurrences(of: #""protocol":"AURORA/AGENT/1","#, with: "")
        XCTAssertThrowsError(try JSONDecoder().decode(AuroraAgentCapabilities.self, from: Data(missing.utf8)))
    }

    func testServerInfoNeedsSuccessfulPairedUUID() {
        func verify(_ xml: String, expected: String?) -> AuroraProtocolService.ServerInfo? {
            AuroraProtocolService.parsePairedServerInfo(Data(xml.utf8), host: "127.0.0.1", expectedUUID: expected, rtt: 1)
        }
        let reply = "<root status_code=\"200\"><uniqueid>\(hostID)</uniqueid><PairStatus>1</PairStatus><hostname> Studio </hostname><appversion>7</appversion></root>"
        XCTAssertEqual(verify(reply, expected: hostID.uppercased())?.uniqueId, hostID)
        XCTAssertEqual(verify(reply, expected: hostID)?.hostname, "Studio")
        XCTAssertNil(verify(reply.replacingOccurrences(of: "<appversion>7</appversion>", with: ""), expected: nil))
        XCTAssertNil(verify(reply.replacingOccurrences(of: "Studio", with: " "), expected: nil))
        XCTAssertNil(verify(reply, expected: UUID().uuidString))
        XCTAssertNil(verify(reply.replacingOccurrences(of: "200", with: "403"), expected: hostID))
        XCTAssertNil(verify(reply.replacingOccurrences(of: ">1<", with: ">0<"), expected: nil))
        XCTAssertNil(verify(reply.replacingOccurrences(of: hostID, with: "missing"), expected: nil))
        XCTAssertNil(verify(reply.replacingOccurrences(of: "</root>", with: "<PairStatus>0</PairStatus></root>"), expected: nil))
        XCTAssertNil(verify(reply.replacingOccurrences(of: "<PairStatus>1</PairStatus>",
            with: "<!-- <PairStatus>1</PairStatus> -->"), expected: nil))
        XCTAssertNil(verify(String(reply.dropLast()), expected: nil))
    }

    func testCatalogSelectsLiveBindingAndKeepsMeshAddress() {
        let binding = CompanionBinding(peerID: "desk", hostUUID: hostID, pin: pin, name: "PC", platform: "windows")
        let alias = CompanionBinding(peerID: "old", hostUUID: hostID, pin: pin, name: "Old", platform: "windows")
        let stale = CompanionDiscovery.offline(alias, address: "100.64.0.9")
        var mesh = CompanionDiscovery.offline(binding, address: "100.64.0.1")
        mesh.wallpaperRevision = "1234567890abcdef"
        var lan = CompanionDiscovery.offline(binding, address: "192.168.1.10")
        lan.device.online = true
        lan.device.canStream = true
        let hosts = CompanionInventory.catalog(mesh: [stale, mesh], local: [lan])
        XCTAssertEqual(hosts.count, 1)
        XCTAssertEqual(hosts.first?.binding.peerID, "desk")
        XCTAssertEqual(hosts.first?.wallpaperRevision, mesh.wallpaperRevision)
        XCTAssertEqual(hosts.first?.device.tailscaleAddress, "100.64.0.1")
        XCTAssertEqual(hosts.first?.device.lanAddress, "192.168.1.10")
        XCTAssertEqual(hosts.first?.device.canStream, true)
    }

    func testBindingsAreScopedToPeerIdentityAndAccount() throws {
        let one = AccountProfile(id: "one", name: "me", login: "me", network: "first", address: "")
        var two = one
        two.login = "someone-else"
        XCTAssertNotEqual(CompanionInventory.key(one), CompanionInventory.key(two))
        var inventory = CompanionInventory()
        let peer = CompanionBinding(peerID: "abc", hostUUID: hostID, pin: pin, name: "PC", platform: "windows")
        inventory.attach("192.168.1.1", to: peer)
        inventory.attach("192.168.1.2", to: peer)
        XCTAssertNil(inventory.direct["192.168.1.1"])
        XCTAssertEqual(inventory.direct["192.168.1.2"], "abc")
        let other = CompanionBinding(peerID: "def", hostUUID: hostID, pin: pin, name: "PC", platform: "windows")
        XCTAssertFalse(peer.matches(other))
    }

    private var displaySnapshot: Data {
        let json = """
        {"status":"ok","activeDisplayId":42,"canCreate":true,"canSelect":true,"displays":[
          {"id":42,"kind":"physical","name":"Main","ready":true,"removable":false,
           "selectable":true,"width":1920,"height":1080}]}
        """
        return Data(json.utf8)
    }

    func testDisplayCreateFallsBackOnceOnlyOnPinnedNotFound() async {
        let v2 = "aurora-session-displays-v2"
        let legacy = "aurora-session-displays"
        let snapshot = displaySnapshot
        for secondStatus in [200, 404] {
            var calls = [String]()
            let result = await AuroraProtocolService.displayExchange(.create) { path, parameters in
                calls.append(path + "?" + parameters)
                return calls.count == 1 ? (404, Data()) : (secondStatus, snapshot)
            }
            XCTAssertEqual(calls.count, 2)
            XCTAssertTrue(calls.first?.hasPrefix(v2 + "?operation=create&request=") == true)
            XCTAssertEqual(calls.last, legacy + "?operation=create")
            XCTAssertEqual(result?.activeDisplayId, secondStatus == 200 ? UInt32(42) : nil)
        }
    }

    func testDisplayTransportDoesNotRepeatAmbiguousWrites() async {
        let v2 = "aurora-session-displays-v2"
        let snapshot = displaySnapshot
        // A timeout, TLS failure or wrong endpoint produces no authenticated status.
        for status: Int? in [nil, 200, 202, 302, 403, 408, 409, 500, 503] {
            var calls = 0
            let result = await AuroraProtocolService.displayExchange(.create) { path, query in
                calls += 1
                XCTAssertEqual(path, v2)
                XCTAssertTrue(query.hasPrefix("operation=create&request="))
                guard let status else { return nil }
                return (status, snapshot)
            }
            XCTAssertEqual(calls, 1)
            XCTAssertEqual(result != nil, [200, 202, 409, 503].contains(status ?? 0))
        }
        for command in [DisplayInventory.Command.list, .select(1), .remove(1), .cadence(1, 1920, 1080, 120)] {
            var calls = 0
            let result = await AuroraProtocolService.displayExchange(command) { _, _ in
                calls += 1
                return (404, Data())
            }
            XCTAssertNil(result)
            XCTAssertEqual(calls, 1)
        }
    }

    func testCancelledDisplayExchangeDiscardsReplyAndCannotFallback() async {
        let snapshot = displaySnapshot
        for status in [200, 404] {
            let task = Task {
                var calls = 0
                let reply = await AuroraProtocolService.displayExchange(.create) { _, _ in
                    calls += 1
                    withUnsafeCurrentTask { $0?.cancel() }
                    return (status, snapshot)
                }
                return (calls, reply)
            }
            let (calls, result) = await task.value
            XCTAssertEqual(calls, 1)
            XCTAssertNil(result)
        }
    }

    func testDisplaySnapshotRejectsInvalidOrExcessData() async {
        for data in [Data(), Data("404".utf8), displaySnapshot + Data([0]),
                     displaySnapshot + Data(repeating: 32, count: 32 * 1024)] {
            let result = await AuroraProtocolService.displayExchange(.list) { _, _ in (200, data) }
            XCTAssertNil(result)
        }
    }

    func testBadPinFailsBeforeProvisioningOrDial() async {
        let display = await AuroraProtocolService.sendDisplayQuery(host: "127.0.0.1", certificate: "", command: .create)
        XCTAssertNil(display)
        let client = AuroraAgentClient()
        let caps = await client.queryCapabilities(host: "127.0.0.1", certSha256Hex: "invalid")
        let server = await AuroraProtocolService.probeServerInfo(host: "127.0.0.1", certSha256Hex: "")
        XCTAssertNil(caps)
        XCTAssertNil(server)
    }
}
