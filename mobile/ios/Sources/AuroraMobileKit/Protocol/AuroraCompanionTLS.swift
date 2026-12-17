// SPDX-License-Identifier: GPL-3.0-only
import CryptoKit
import Foundation
import Network
import Security

/// The digest is of the paired PC's leaf certificate, not its public key or a CA.
struct AuroraHostPin: Equatable, Sendable {
    let hex: String

    init?(_ value: String) {
        guard value.utf8.count == 64, value.utf8.allSatisfy({
            (48...57).contains($0) || (65...70).contains($0) || (97...102).contains($0)
        }) else { return nil }
        hex = value.lowercased()
    }

    func matches(der: Data) -> Bool {
        SHA256.hash(data: der).map { String(format: "%02x", $0) }.joined() == hex
    }

    func verify(_ trust: SecTrust) -> Bool {
        guard let leaf = (SecTrustCopyCertificateChain(trust) as? [SecCertificate])?.first,
              matches(der: SecCertificateCopyData(leaf) as Data) else { return false }
        // Sunshine uses a self-signed leaf and may be reached through a loopback relay.
        // Only this leaf can anchor this check. Never add it to the system trust store.
        guard SecTrustSetNetworkFetchAllowed(trust, false) == errSecSuccess,
              SecTrustSetPolicies(trust, SecPolicyCreateBasicX509()) == errSecSuccess,
              SecTrustSetAnchorCertificates(trust, [leaf] as CFArray) == errSecSuccess,
              SecTrustSetAnchorCertificatesOnly(trust, true) == errSecSuccess else { return false }
        return SecTrustEvaluateWithError(trust, nil)
    }
}

/// Per connection. Both callbacks and NWConnection.ready run on the same serial queue.
final class CompanionHandshake: @unchecked Sendable {
    private var verified = false
    private var presented = false
    var authenticated: Bool { verified && presented }

    func parameters(pin: AuroraHostPin, identity: SecIdentity, queue: DispatchQueue) -> NWParameters? {
        guard let credential = sec_identity_create(identity) else { return nil }
        let tls = NWProtocolTLS.Options()
        let options = tls.securityProtocolOptions
        sec_protocol_options_set_min_tls_protocol_version(options, .TLSv12)
        sec_protocol_options_set_peer_authentication_required(options, true)
        sec_protocol_options_set_tls_resumption_enabled(options, false)
        sec_protocol_options_set_tls_tickets_enabled(options, false)
        sec_protocol_options_set_tls_false_start_enabled(options, false)
        sec_protocol_options_set_tls_renegotiation_enabled(options, false)
        sec_protocol_options_set_verify_block(options, { [self] _, trust, complete in
            verified = pin.verify(sec_trust_copy_ref(trust).takeRetainedValue())
            complete(verified)
        }, queue)
        sec_protocol_options_set_challenge_block(options, { [self] _, complete in
            presented = true
            complete(credential)
        }, queue)
        return NWParameters(tls: tls, tcp: NWProtocolTCP.Options())
    }
}

/// tsnet is a userspace network. Its ephemeral forward only carries encrypted bytes;
/// even the local end must complete the same pinned handshake as a direct host.
struct AuroraTLSRoute: Sendable {
    let host: String
    let port: UInt16
    private let lease: String?

    static func literal(_ address: String) -> String? {
        let bare = address.hasPrefix("[") && address.hasSuffix("]")
            ? String(address.dropFirst().dropLast()) : address
        guard !bare.contains("%"), !bare.utf8.contains(0) else { return nil }
        if let ip = IPv4Address(bare) { return "\(ip)" }
        if let ip = IPv6Address(bare) { return "\(ip)" }
        return nil
    }

    static func isTailnet(_ address: String) -> Bool {
        if let ip = IPv4Address(address) {
            return ip.rawValue[0] == 100 && ip.rawValue[1] & 0xc0 == 0x40
        }
        return IPv6Address(address)?.rawValue.starts(with: [0xfd, 0x7a, 0x11, 0x5c, 0xa1, 0xe0]) == true
    }

    private struct Forward: Decodable {
        let id: String
        let localPort: UInt16
        let remotePort: UInt16
        let viaTailnet: Bool
        let targetHost: String
    }

    static func open(host: String, port: UInt16) -> Self? {
        guard let address = literal(host), port > 0 else { return nil }
        guard isTailnet(address) else { return Self(host: address, port: port, lease: nil) }
        let id = "ios-tls-" + UUID().uuidString
        let params: [String: Any] = ["id": id, "targetHost": address, "remotePort": Int(port), "localPort": 0]
        guard let forward = AuroraNativeBridge.shared.tailnetResult("port-forward-start", id: 71,
            params: params, as: Forward.self), forward.id == id, forward.viaTailnet,
            forward.localPort > 0, forward.remotePort == port, literal(forward.targetHost) == address else {
            stop(id)
            return nil
        }
        return Self(host: "127.0.0.1", port: forward.localPort, lease: id)
    }

    func close() {
        if let lease { Self.stop(lease) }
    }

    private static func stop(_ id: String) {
        _ = AuroraNativeBridge.shared.tailnetResult("port-forward-stop", id: 72, params: ["id": id],
                                                     as: [String: Bool].self)
    }
}
