// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import CryptoKit
import Foundation
import Network

extension AuroraTailnetGrant {
    // PairingWire::grantChallenge binds the nonce to the *stable* node IDs,
    // in host, client order. Neither the profile ID nor the PC UUID is a node ID.
    struct Status: Decodable {
        struct Node: Decodable {
            let ID: String
            let UserID: Int64
            let AltSharerUserID: Int64?
            let ShareeNode: Bool?
            let Tags: [String]?
            let TailscaleIPs: [String]?
            let OS: String?
            let Online: Bool?

            var personal: Bool {
                UserID > 0 && (AltSharerUserID ?? 0) == 0 && ShareeNode != true && (Tags ?? []).isEmpty
            }
        }

        struct Tailnet: Decodable { let StableID: String }
        let BackendState: String
        let CurrentTailnet: Tailnet
        let local: Node
        let Peer: [String: Node]
        let TailscaleIPs: [String]

        private enum CodingKeys: String, CodingKey {
            case BackendState, CurrentTailnet, local = "Self", Peer, TailscaleIPs
        }

        func scope(peerID: String, address: String) throws -> Data {
            let candidates = Peer.values.filter { $0.ID == peerID || $0.TailscaleIPs?.contains(address) == true }
            guard BackendState == "Running", local.personal, local.ID != peerID,
                  !TailscaleIPs.contains(address), TailscaleIPs.contains(where: Status.nodeAddress),
                  Status.nodeAddress(address), candidates.count == 1, let pc = candidates.first,
                  pc.personal, pc.UserID == local.UserID, pc.ID.utf8.elementsEqual(peerID.utf8),
                  pc.TailscaleIPs?.contains(address) == true, pc.Online == true,
                  ["windows", "macos", "darwin"].contains(pc.OS?.lowercased() ?? "") else {
                throw Failure.unverifiedPeer
            }

            let capacity = Int(AURORA_GRANT_SCOPE_MAX)
            var bytes = [UInt8](repeating: 0, count: capacity)
            let count = aurora_grant_scope(local.UserID, CurrentTailnet.StableID, CurrentTailnet.StableID.utf8.count,
                                           pc.ID, pc.ID.utf8.count, local.ID, local.ID.utf8.count, &bytes, capacity)
            guard count > 0 else { throw Failure.unverifiedPeer }
            return Data(SHA256.hash(data: Data(bytes.prefix(count))))
        }

        private static func nodeAddress(_ address: String) -> Bool {
            // pair-open only accepts canonical Tailscale IPv4 addresses.
            let parts = address.split(separator: ".", omittingEmptySubsequences: false)
            let octets = parts.compactMap { UInt8($0) }
            return parts.count == 4 && octets.count == 4 && MobileAddressKind(address) == .tailnetNode &&
                octets.map { String($0) }.joined(separator: ".") == address
        }
    }

    static func hello(key: Data, nonce: Data) throws -> Data {
        guard key.count == Int(AURORA_BRIDGE_KEY_SIZE), nonce.count == key.count else {
            throw Failure.invalidFrame
        }
        var message = [UInt8](repeating: 0, count: 64)
        let size = aurora_pairing_dial_proof_message(Array(nonce), &message, 64)
        var request = [UInt8](repeating: 0, count: 14)
        guard size > 0, aurora_pairing_request_frame(AURORA_PAIR_REQ_CLIENT_GRANT, &request, 14) == 14 else {
            throw Failure.invalidFrame
        }
        let mac = HMAC<SHA256>.authenticationCode(for: Data(message.prefix(size)), using: SymmetricKey(data: key))
        return Data(mac) + Data(request)
    }

    static func proof(frame: Data, scope: Data, expectedPin: String?, certificateDER: Data,
                      sign: (Data) throws -> Data) throws -> (pin: String, bytes: Data, publicIPv6: String?) {
        var offer = aurora_grant_challenge_t()
        guard aurora_pairing_parse_grant_challenge(Array(frame), frame.count, &offer) else {
            throw Failure.invalidFrame
        }
        let challenge = withUnsafeBytes(of: offer.challenge) { Data($0) }
        let digest = withUnsafeBytes(of: offer.routes.cert_sha256) { Data($0) }
        let pin = digest.map { String(format: "%02x", $0) }.joined()
        guard challenge.prefix(32).contains(where: { $0 != 0 }),
              digest.contains(where: { $0 != 0 }), challenge.suffix(32) == scope,
              expectedPin == nil || expectedPin?.lowercased() == pin else {
            throw Failure.trustMismatch
        }

        // The wire carries binary DER even though the C encoder names its input cert_pem.
        guard (1...Int(AURORA_MAX_CERT_BYTES)).contains(certificateDER.count),
              let transcript = AuroraNativeBridge.shared.buildClientProofTranscript(
                challenge96: challenge, clientCertSha256: Data(SHA256.hash(data: certificateDER))
              ) else { throw Failure.invalidProof }
        let signature = try sign(transcript)
        guard (1...Int(AURORA_MAX_SIG_BYTES)).contains(signature.count) else { throw Failure.invalidProof }
        let size = 4 + certificateDER.count + signature.count
        var result = [UInt8](repeating: 0, count: size)
        guard aurora_pairing_encode_grant_proof(Array(certificateDER), certificateDER.count,
            Array(signature), signature.count, &result, size) == size else { throw Failure.invalidProof }
        let address: String? = withUnsafeBytes(of: offer.routes.public_ipv6) { bytes in
            guard offer.routes.ipv6_count > 0, bytes.count >= 16,
                  let ip = IPv6Address(Data(bytes.prefix(16))) else { return nil }
            return String(describing: ip)
        }
        return (pin, Data(result), address)
    }

    static func checkReply(_ frame: Data, proofSent: Bool) throws {
        switch aurora_pairing_parse_grant_reply(Array(frame), frame.count) {
        case AURORA_GRANT_REPLY_ACCEPTED where proofSent: return
        case AURORA_GRANT_REPLY_REJECTED: throw Failure.rejected
        case AURORA_GRANT_REPLY_UNSUPPORTED: throw Failure.unsupported
        case AURORA_GRANT_REPLY_UNAVAILABLE where proofSent: throw Failure.unavailable
        default: throw Failure.invalidFrame
        }
    }
}
