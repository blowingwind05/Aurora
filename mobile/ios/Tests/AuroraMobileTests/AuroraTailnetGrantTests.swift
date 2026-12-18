// SPDX-License-Identifier: GPL-3.0-only
import CryptoKit
import Foundation
import Security
import XCTest
@testable import AuroraMobileKit

final class AuroraTailnetGrantTests: XCTestCase {
    typealias Grant = AuroraTailnetGrant
    private let key = Data(repeating: 42, count: 32)
    private let nonce = Data(repeating: 17, count: 32)
    private let host = Data(repeating: 0xab, count: 32)
    private let address = "100.76.1.20"
    private let peer = "host-node"

    func testRenewOnlyTheRecordedPeerAndPin() throws {
        let pin = hex(host)
        var inventory = CompanionInventory()
        var device = AuroraDevice(id: "host", name: "PC", online: true,
                                  tailscaleAddress: address, hostUuid: "server", certSha256Hex: pin)
        XCTAssertNil(Grant.Renewal(device: device, inventory: inventory))
        inventory.known[peer] = CompanionBinding(peerID: peer, hostUUID: "server",
                                                  pin: pin, name: "PC", platform: "windows")
        XCTAssertEqual(Grant.Renewal(device: device, inventory: inventory)?.peerID, peer)
        device.certSha256Hex = String(repeating: "12", count: 32)
        XCTAssertNil(Grant.Renewal(device: device, inventory: inventory))
        device.certSha256Hex = pin
        inventory.known["other"] = CompanionBinding(peerID: "other", hostUUID: "server",
                                                      pin: pin, name: "PC", platform: "windows")
        XCTAssertNil(Grant.Renewal(device: device, inventory: inventory))
    }

    func testRenewalDoesNotLoopOnRejectionOrCancellation() {
        XCTAssertEqual(Grant.Renewal.retryDelay(Grant.Failure.disconnected), 5000)
        XCTAssertNil(Grant.Renewal.retryDelay(Grant.Failure.rejected))
        XCTAssertNil(Grant.Renewal.retryDelay(Grant.Failure.trustMismatch))
        XCTAssertNil(Grant.Renewal.retryDelay(CancellationError()))
    }
    private let statusJSON = """
    {"BackendState":"Running","CurrentTailnet":{"StableID":"network"},
     "Self":{"ID":"client-node","UserID":9007199254740993},"TailscaleIPs":["100.76.1.10"],
     "Peer":{"nodekey:rotating":{"ID":"host-node","UserID":9007199254740993,"Online":true,
      "OS":"windows","TailscaleIPs":["100.76.1.20","fd7a:115c:a1e0::20"]}}}
    """

    private func status(_ json: String? = nil) throws -> Grant.Status {
        try JSONDecoder().decode(Grant.Status.self, from: Data((json ?? statusJSON).utf8))
    }

    private func offer(_ scope: Data) -> Data {
        var frame = Data([4]) + Data(repeating: 0x55, count: 32) + host + scope
        frame.append(3)
        frame.append(host)
        frame.append(0)
        frame.append(Data(repeating: 0, count: 64))
        return frame
    }

    private func hex(_ data: Data) -> String {
        data.map { String(format: "%02x", $0) }.joined()
    }

    func testDesktopScopeUsesExactOwnerAndStableIDs() throws {
        let scope = try status().scope(peerID: peer, address: address)
        XCTAssertEqual(hex(scope), "1de9b05ddd65cf3820f2fd028e322d0f1dc45d1c035f6c9236b698f842f45645")
        let mac = try status(statusJSON.replacingOccurrences(of: "windows", with: "macOS"))
        XCTAssertEqual(try mac.scope(peerID: peer, address: address), scope)
        XCTAssertThrowsError(try mac.scope(peerID: "nodekey:rotating", address: address))
        XCTAssertThrowsError(try mac.scope(peerID: peer, address: "100.76.1.21"))
        for (original, replacement) in [
            ("Running", "NeedsMachineAuth"), ("windows", "iOS"), ("true", "false"),
            ("client-node", "host-node"), ("network", ""),
            ("9007199254740993}", "9007199254740992}"),
            ("\"Online\"", "\"Tags\":[\"tag:pc\"],\"Online\""),
            ("\"Online\"", "\"ShareeNode\":true,\"Online\""),
            ("\"Self\":{", "\"Self\":{\"AltSharerUserID\":12,"),
            ("\"Peer\":{", "\"Peer\":{\"other\":{\"ID\":\"host-node\",\"UserID\":1},")
        ] {
            let other = try status(statusJSON.replacingOccurrences(of: original, with: replacement))
            XCTAssertThrowsError(try other.scope(peerID: peer, address: address), replacement)
        }
        for ip in ["127.0.0.1", "192.168.0.5", "100.100.100.100", "100.76.1.10", "100.076.1.20", "pc.local"] {
            let other = try status(statusJSON.replacingOccurrences(of: address, with: ip))
            XCTAssertThrowsError(try other.scope(peerID: peer, address: ip), ip)
        }
    }

    func testFragmentedGrantWithEphemeralRSAKey() async throws {
        let scope = try status().scope(peerID: peer, address: address)
        let frame = offer(scope)
        let rsa = try AuroraClientIdentity.ClientCertificate.makeKey()
        let der = try AuroraClientIdentity.ClientCertificate.makeDER(for: rsa)
        var reads = [nonce, frame, Data([5])]
        var writes = [Data]()
        let pin = try await Grant.exchange(key: key, scope: scope, expectedPin: hex(host).uppercased(),
            certificateDER: der, sign: { try AuroraClientIdentity.sign($0, with: rsa) },
            read: { limit in
                guard !reads.isEmpty else { return Data() }
                let chunk = Data(reads[0].prefix(min(7, limit)))
                reads[0].removeFirst(chunk.count)
                if reads[0].isEmpty { reads.removeFirst() }
                return chunk
            }, write: { writes.append($0) })
        XCTAssertEqual(pin.pin, hex(host))
        XCTAssertTrue(reads.isEmpty)
        guard writes.count == 2 else { return XCTFail("Expected dial and proof only") }
        XCTAssertEqual(hex(writes[0].prefix(32)), "54f3f30a36ebeab608db0946d7be0702abbe90b0b5a5bcc572f37ee966d4f1cb")
        XCTAssertEqual(writes[0].dropFirst(32), Data("AURORA/AUTH/1\n".utf8))
        let proof = writes[1]
        XCTAssertEqual(proof.prefix(4), Data([UInt8(der.count >> 8), UInt8(truncatingIfNeeded: der.count), 1, 0]))
        XCTAssertEqual(proof.dropFirst(4).dropLast(256), der)
        let certificate = try XCTUnwrap(SecCertificateCreateWithData(nil, der as CFData))
        let publicKey = try XCTUnwrap(SecCertificateCopyKey(certificate))
        let transcript = Data("aurora-client-proof/1\0".utf8) + frame[1..<97] + Data(SHA256.hash(data: der))
        XCTAssertEqual(transcript.count, 150)
        XCTAssertTrue(SecKeyVerifySignature(publicKey, .rsaSignatureMessagePKCS1v15SHA256,
            transcript as CFData, Data(proof.suffix(256)) as CFData, nil))
    }

    func testInvalidChallengeNeverReachesSigner() throws {
        let scope = try status().scope(peerID: peer, address: address)
        let frame = offer(scope)
        func reject(_ data: Data, pin: String? = nil) {
            XCTAssertThrowsError(try Grant.proof(frame: data, scope: scope, expectedPin: pin,
                certificateDER: Data([1]), sign: { _ in
                    XCTFail("Signed unverified challenge")
                    return Data([1])
                }))
        }
        reject(frame, pin: String(repeating: "a", count: 64))
        reject(frame.dropLast())
        reject(frame + Data([5]))
        for offset in [0, 33, 65, 97, 98, 130] {
            var bad = frame
            bad[offset] ^= 1
            reject(bad)
        }
        var bad = frame
        bad.replaceSubrange(1..<33, with: Data(repeating: 0, count: 32))
        reject(bad)
        bad = frame
        bad[130] = 2
        bad[131] = 0x20
        bad[147] = 0x20
        reject(bad) // duplicate IPv6 candidate
        XCTAssertThrowsError(try Grant.hello(key: key.dropLast(), nonce: nonce))
        XCTAssertThrowsError(try Grant.proof(frame: frame, scope: scope, expectedPin: nil,
            certificateDER: Data(repeating: 1, count: 4097), sign: { _ in XCTFail(); return Data() }))
        XCTAssertThrowsError(try Grant.proof(frame: frame, scope: scope, expectedPin: nil,
            certificateDER: Data([1]), sign: { _ in Data(repeating: 1, count: 1025) }))
    }

    func testGrantRequiresPairedTLSAndStableAccountThroughConfirmation() async throws {
        let scope = try status().scope(peerID: peer, address: address)
        let uuid = "00112233-4455-6677-8899-aabbccddeeff"
        func serverInfo(_ paired: Int) -> AuroraProtocolService.ServerInfo? {
            let xml = #"<root status_code="200"><PairStatus>\#(paired)</PairStatus><uniqueid>\#(uuid)</uniqueid><hostname>Studio</hostname><appversion>7</appversion></root>"#
            return AuroraProtocolService.parsePairedServerInfo(Data(xml.utf8), host: address, expectedUUID: uuid, rtt: 1)
        }
        let info = try await Grant.confirm(scope: scope, current: { scope }, probe: { serverInfo(1) })
        XCTAssertEqual(info.uniqueId, uuid)
        do {
            _ = try await Grant.confirm(scope: scope, current: { scope }, probe: { serverInfo(0) })
            XCTFail("Grant accepted without a paired TLS response")
        } catch {
            XCTAssertEqual(error as? Grant.Failure, .notPaired)
        }
        var live = scope
        do {
            _ = try await Grant.confirm(scope: scope, current: { live }) {
                live[0] ^= 1
                return serverInfo(1)
            }
            XCTFail("Grant survived an account change")
        } catch {
            XCTAssertEqual(error as? Grant.Failure, .trustMismatch)
        }
    }

    func testRefusalTruncationAndEarlySuccessCannotAuthorize() async throws {
        let scope = try status().scope(peerID: peer, address: address)
        let challenge = offer(scope)
        let cases: [([Data], Grant.Failure, Int)] = [
            ([Data([0])], .rejected, 1), ([Data([6])], .unsupported, 1),
            ([Data([5])], .invalidFrame, 1), ([challenge.dropLast()], .disconnected, 1),
            ([challenge + Data([5])], .invalidFrame, 1),
            ([challenge, Data([0])], .rejected, 2), ([challenge, Data([7])], .unavailable, 2),
            ([challenge, Data([5, 5])], .invalidFrame, 2), ([challenge], .disconnected, 2)
        ]
        for (input, expected, count) in cases {
            var reads = [nonce] + input
            var writes = 0
            do {
                _ = try await Grant.exchange(key: key, scope: scope, expectedPin: nil,
                    certificateDER: Data([1]), sign: { _ in Data([1]) },
                    read: { _ in reads.isEmpty ? Data() : reads.removeFirst() },
                    write: { _ in writes += 1 })
                XCTFail("Accepted \(expected)")
            } catch {
                XCTAssertEqual(error as? Grant.Failure, expected)
            }
            XCTAssertEqual(writes, count)
        }
    }
}
