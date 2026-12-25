// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import CryptoKit
import Foundation
import Network

/// AUTH/1 for a PC whose account has already been approved by the host.
/// The caller supplies the stable Tailscale ID, never a display name or a LAN UUID.
public enum AuroraTailnetGrant {
    public enum Failure: Error, Equatable {
        case unverifiedPeer, unavailable, invalidFrame, invalidProof, trustMismatch
        case rejected, unsupported, disconnected, notPaired
    }

    public static func authorize(peerID: String, address: String) async throws -> String {
        try await authorize(peerID: peerID, address: address, expectedHostCertHex: nil)
    }

    /// Use the saved pin on renewal. Never replace a known certificate on a failed exchange.
    public static func authorize(peerID: String, address: String, expectedHostCertHex: String?,
                                 expectedHostUUID: String? = nil) async throws -> String {
        let result = try await authorizeWithServerInfo(peerID: peerID, address: address,
            expectedHostCertHex: expectedHostCertHex, expectedHostUUID: expectedHostUUID)
        return result.pin
    }

    /// Discovery can reuse this authenticated response instead of opening another TLS relay.
    static func authorizeWithServerInfo(peerID: String, address: String, expectedHostCertHex: String?,
                                        expectedHostUUID: String?, existingClient: Data? = nil,
                                        startup: AuroraProtocolService.StartupConnection? = nil) async throws
        -> (pin: String, info: AuroraProtocolService.ServerInfo, publicIPv6: String?) {
        try Task.checkCancellation()
        let current = { try currentScope(peerID: peerID, address: address) }
        let scope = try current()
        let identity: AuroraClientIdentity
        if let existingClient {
            guard let saved = try AuroraClientIdentity.existing(),
                  saved.certificateDER == existingClient else { throw Failure.trustMismatch }
            identity = saved
        } else {
            identity = try AuroraClientIdentity.loadOrCreate()
        }
        let start = MobileMediaRoute.uptimeMs
        var stage: StaticString = "exchange"
        var complete = false
        defer {
            if !complete && !Task.isCancelled {
                AuroraMobileLog.shared.record("grant.request", .failed("unconfirmed"),
                    .init("stage", stage), .init("elapsed_ms", MobileMediaRoute.uptimeMs - start))
            }
        }
        let grant = try await requestGrant(peerID: peerID, address: address, scope: scope,
                                         expectedPin: expectedHostCertHex, identity: identity)
        let verify = MobileMediaRoute.uptimeMs
        stage = "verify"
        let info = try await confirm(scope: scope, current: current) {
            try await AuroraProtocolService.verifyGrant(host: address, pin: grant.pin,
                                                        uuid: expectedHostUUID, client: identity, startup: startup)
        }
        complete = true
        let end = MobileMediaRoute.uptimeMs
        AuroraMobileLog.shared.record("grant.request", .ok, .init("exchangeMs", verify - start),
            .init("verifyMs", end - verify), .init("elapsed_ms", end - start))
        return (grant.pin, info, grant.publicIPv6)
    }

    struct Renewal: Equatable, Sendable {
        let peerID: String
        let address: String
        let pin: String
        let uuid: String

        init?(device: AuroraDevice, inventory: CompanionInventory) {
            guard let address = device.tailscaleAddress, MobileAddressKind(address) == .tailnetNode,
                  let pin = device.certSha256Hex.flatMap({ AuroraHostPin($0)?.hex }),
                  !device.hostUuid.isEmpty else { return nil }
            let matches = inventory.known.filter { key, binding in
                binding.peerID == key && binding.hostUUID == device.hostUuid && binding.pin == pin
            }
            guard matches.count == 1, let peer = matches.first?.key else { return nil }
            peerID = peer
            self.address = address
            self.pin = pin
            uuid = device.hostUuid
        }

        func renew(client: Data, startup: AuroraProtocolService.StartupConnection? = nil) async throws -> (info: AuroraProtocolService.ServerInfo, publicIPv6: String?) {
            let grant = try await AuroraTailnetGrant.authorizeWithServerInfo(
                peerID: peerID, address: address, expectedHostCertHex: pin, expectedHostUUID: uuid,
                existingClient: client, startup: startup)
            guard grant.pin == pin else { throw Failure.trustMismatch }
            return (grant.info, grant.publicIPv6)
        }

        static func retryDelay(_ error: Error) -> Int? {
            if error is CancellationError { return nil }
            if let failure = error as? Failure {
                switch failure {
                case .unverifiedPeer, .unavailable, .disconnected: break
                default: return nil
                }
            }
            return Int(aurora_grant_delay_ms(false, 0))
        }
    }

    // A grant reply alone does not establish possession of the pinned TLS key.
    static func confirm(scope: Data, current: () throws -> Data,
                        probe: () async throws -> AuroraProtocolService.ServerInfo?) async throws -> AuroraProtocolService.ServerInfo {
        try Task.checkCancellation()
        guard try current() == scope else { throw Failure.trustMismatch }
        let info = try await probe()
        try Task.checkCancellation()
        guard let info else { throw Failure.notPaired }
        guard try current() == scope else { throw Failure.trustMismatch }
        try Task.checkCancellation()
        return info
    }

    private static func currentScope(peerID: String, address: String) throws -> Data {
        guard let status = AuroraNativeBridge.shared.tailnetResult("status", id: 81, as: Status.self) else {
            throw Failure.unverifiedPeer
        }
        return try status.scope(peerID: peerID, address: address)
    }

    private struct Lease: Decodable {
        let leaseId: String
        let localPort: UInt16?
    }

    private static func requestGrant(peerID: String, address: String, scope: Data, expectedPin: String?,
                                     identity: AuroraClientIdentity) async throws -> (pin: String, publicIPv6: String?) {
        try Task.checkCancellation()
        let key = SymmetricKey(size: .bits256).withUnsafeBytes { Data($0) }
        let bridge = AuroraNativeBridge.shared
        // pair-open checks the ID/address with WhoIs, and repeats it after the dial proof.
        let params = ["peerId": peerID, "address": address, "key": key.base64EncodedString()]
        guard let lease = bridge.tailnetResult("pair-open", id: 82, params: params, as: Lease.self),
              !lease.leaseId.isEmpty else { throw Failure.unavailable }
        defer {
            _ = bridge.tailnetResult("close", id: 83, params: ["leaseId": lease.leaseId], as: [String: Bool].self)
        }
        guard let port = lease.localPort, port > 0, let endpoint = NWEndpoint.Port(rawValue: port) else {
            throw Failure.unavailable
        }
        let connection = NWConnection(host: .ipv4(.loopback), port: endpoint, using: .auroraControl(tls: nil))
        let timeout = DispatchWorkItem { connection.cancel() }
        let queue = DispatchQueue(label: "io.github.blowingwind05.aurora.tailnet-grant")
        connection.start(queue: queue)
        queue.asyncAfter(deadline: .now() + 12, execute: timeout)
        defer {
            timeout.cancel()
            connection.cancel()
        }

        return try await withTaskCancellationHandler {
            try await exchange(key: key, scope: scope, expectedPin: expectedPin, certificateDER: identity.certificateDER,
                sign: { message in
                    guard try currentScope(peerID: peerID, address: address) == scope else {
                        throw Failure.trustMismatch
                    }
                    try Task.checkCancellation()
                    return try identity.sign(message)
                },
                read: { limit in
                    try await withCheckedThrowingContinuation { continuation in
                        connection.receive(minimumIncompleteLength: 1, maximumLength: limit) { data, _, _, error in
                            if let error { continuation.resume(throwing: error) }
                            else { continuation.resume(returning: data ?? Data()) }
                        }
                    }
                },
                write: { bytes in
                    try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, Error>) in
                        connection.send(content: bytes, completion: .contentProcessed { error in
                            if let error { continuation.resume(throwing: error) }
                            else { continuation.resume() }
                        })
                    }
                })
        } onCancel: {
            connection.cancel()
        }
    }

    static func exchange(key: Data, scope: Data, expectedPin: String?, certificateDER: Data,
                         sign: (Data) throws -> Data, read: (Int) async throws -> Data,
                         write: (Data) async throws -> Void) async throws -> (pin: String, publicIPv6: String?) {
        // Each frame is a separate turn. Reject extra bytes, including a premature acceptance.
        func receive(_ count: Int, offer: Bool = false) async throws -> Data {
            var frame = Data()
            while frame.count < count {
                try Task.checkCancellation()
                let chunk = try await read(count - frame.count + 1)
                guard !chunk.isEmpty else { throw Failure.disconnected }
                frame.append(chunk)
                guard frame.count <= count else { throw Failure.invalidFrame }
                if offer && frame.first != 4 { try checkReply(frame, proofSent: false) }
            }
            try Task.checkCancellation()
            return frame
        }

        let nonce = try await receive(Int(AURORA_BRIDGE_KEY_SIZE))
        try await write(hello(key: key, nonce: nonce))
        let frame = try await receive(Int(AURORA_GRANT_CHALLENGE_SIZE), offer: true)
        let response = try proof(frame: frame, scope: scope, expectedPin: expectedPin,
                                 certificateDER: certificateDER, sign: sign)
        try Task.checkCancellation()
        try await write(response.bytes)
        let reply = try await receive(1)
        try checkReply(reply, proofSent: true)
        return (response.pin, response.publicIPv6)
    }
}
