// SPDX-License-Identifier: GPL-3.0-only
import CryptoKit
import Foundation
import Security
import XCTest
@testable import AuroraMobileKit

final class CompanionProtocolTests: XCTestCase {
    private let hostID = "f102146d-58ca-421d-9cd5-e8d0bb81a795"
    private let pin = String(repeating: "a6", count: 32)

    func testStrictLeafDigestAndLiteralEndpoint() throws {
        let bytes = Data("host certificate".utf8)
        let digest = SHA256.hash(data: bytes).map { String(format: "%02X", $0) }.joined()
        let expected = try XCTUnwrap(AuroraHostPin(digest))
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
        XCTAssertEqual(data.last, 10)
        XCTAssertEqual(data.filter { $0 == 10 }.count, 1)
        let frame = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        XCTAssertEqual(Set(frame.keys), ["jsonrpc", "id", "method", "params"])
        XCTAssertEqual(frame["jsonrpc"] as? String, "2.0")
        XCTAssertEqual(frame["id"] as? Int, 9)
        let maximum = String(repeating: "é", count: 128 * 1024)
        XCTAssertTrue(AuroraAgentClient.validClipboard(maximum))
        XCTAssertFalse(AuroraAgentClient.validClipboard(maximum + "!"))
        XCTAssertFalse(AuroraAgentClient.validClipboard("one\0two"))
        XCTAssertThrowsError(try AuroraAgentClient.frame(id: 1, method: "test",
            params: ["payload": String(repeating: "x", count: 4 * 1024 * 1024)]))
    }

    func testReadOnlyLockState() throws {
        func state(_ json: String) throws -> Bool? {
            try JSONDecoder().decode(AuroraAgentLockState.self, from: Data(json.utf8)).locked
        }
        XCTAssertEqual(try state(#"{"locked":true,"supported":false,"sessionStateKnown":true,"lockCurtain":true}"#), true)
        XCTAssertNil(try state(#"{"locked":false,"supported":true,"sessionStateKnown":false}"#))
        XCTAssertNil(try state(#"{"locked":false,"supported":false}"#))
        XCTAssertEqual(try state(#"{"locked":false,"supported":true,"lockCurtain":true}"#), true)
        XCTAssertEqual(try state(#"{"locked":false,"supported":true}"#), false)
        XCTAssertThrowsError(try state(#"{"locked":false,"supported":true,"sessionStateKnown":null}"#))
        XCTAssertThrowsError(try state(#"{"supported":true}"#))
    }

    func testFeatureMembershipUsesAdvertisedProtocolOnly() throws {
        let json = #"{"protocol":"AURORA/AGENT/1","hostname":"PC","os":"windows","arch":"amd64","agentVersion":"0.8.0","displays":[],"features":["lockState","clipboard","files","power","terminalX"]}"#
        let binding = CompanionBinding(peerID: "abc", hostUUID: hostID, pin: pin, name: "PC", platform: "windows")
        var host = CompanionDiscovery.offline(binding, address: "100.64.0.9")
        XCTAssertFalse(host.device.supportsFiles)
        host.apply(try JSONDecoder().decode(AuroraAgentCapabilities.self, from: Data(json.utf8)))
        XCTAssertTrue(host.device.supportsPower && host.device.supportsClipboard && host.device.supportsFiles)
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
        let reply = "<root status_code=\"200\"><uniqueid>\(hostID)</uniqueid><PairStatus>1</PairStatus></root>"
        XCTAssertEqual(verify(reply, expected: hostID.uppercased())?.uniqueId, hostID)
        XCTAssertNil(verify(reply, expected: UUID().uuidString))
        XCTAssertNil(verify(reply.replacingOccurrences(of: "200", with: "403"), expected: hostID))
        XCTAssertNil(verify(reply.replacingOccurrences(of: ">1<", with: ">0<"), expected: nil))
        XCTAssertNil(verify(reply.replacingOccurrences(of: hostID, with: "missing"), expected: nil))
        XCTAssertNil(verify(reply.replacingOccurrences(of: "</root>", with: "<PairStatus>0</PairStatus></root>"), expected: nil))
        XCTAssertNil(verify(reply.replacingOccurrences(of: "<PairStatus>1</PairStatus>",
            with: "<!-- <PairStatus>1</PairStatus> -->"), expected: nil))
        XCTAssertNil(verify(String(reply.dropLast()), expected: nil))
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

    func testBadPinFailsBeforeProvisioningOrDial() async {
        let client = AuroraAgentClient()
        let caps = await client.queryCapabilities(host: "127.0.0.1", certSha256Hex: "invalid")
        let server = await AuroraProtocolService.probeServerInfo(host: "127.0.0.1", certSha256Hex: "")
        XCTAssertNil(caps)
        XCTAssertNil(server)
    }
}
