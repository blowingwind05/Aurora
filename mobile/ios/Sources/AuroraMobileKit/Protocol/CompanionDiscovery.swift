// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import Security

struct CompanionPeer: Decodable, Sendable, Equatable {
    let id: String
    let hostname: String
    let ipv4: String
    let online: Bool
    let os: String
}

/// Only a successful grant followed by authenticated Sunshine serverinfo establishes this
/// binding. A presence UUID belongs to the desktop app, not necessarily to Sunshine.
struct CompanionBinding: Codable, Sendable, Equatable {
    let peerID: String
    let hostUUID: String
    let pin: String
    let name: String
    let platform: String

    func matches(_ other: Self) -> Bool {
        peerID == other.peerID && hostUUID == other.hostUUID && pin == other.pin
    }
}

struct CompanionHost: Sendable {
    let binding: CompanionBinding
    var device: AuroraDevice
    var lockState: AuroraAgentLockState?

    mutating func apply(_ capabilities: AuroraAgentCapabilities?) {
        let verified = capabilities?.`protocol` == AuroraAgentCapabilities.wireProtocol
        let features = verified ? Set(capabilities?.features ?? []) : []
        device.supportsPower = features.contains("power")
        device.supportsFiles = features.contains("files")
        device.supportsClipboard = features.contains("clipboard")
        device.supportsTerminal = features.contains("terminal")
        if !features.contains("lockState") { lockState = nil }
    }
}

enum CompanionDiscovery {
    static func presence(_ peer: CompanionPeer) -> DecodedPresencePacket? {
        let bridge = AuroraNativeBridge.shared
        var nonce = [UInt8](repeating: 0, count: 16)
        guard SecRandomCopyBytes(kSecRandomDefault, 16, &nonce) == errSecSuccess,
              let packet = bridge.encodePresenceRequest(nonce16: Data(nonce)),
              let reply = bridge.tailnetResult("presence", id: 74,
                params: ["peerId": peer.id, "address": peer.ipv4, "packet": packet.base64EncodedString()],
                as: Data.self) else { return nil }
        return bridge.decodePresenceReply(replyPacket: reply, requestPacket: packet,
                                          localUuid: "", fallbackAddress: peer.ipv4)
    }

    static func discover(_ peers: [CompanionPeer], known: [String: CompanionBinding],
                         client: AuroraAgentClient) async -> [CompanionHost] {
        let candidates = peers.filter { peer in
            !peer.id.isEmpty && ["windows", "macos", "darwin"].contains(peer.os.lowercased())
                && AuroraTLSRoute.isTailnet(peer.ipv4)
        }
        // Keep a slow or sleeping PC from serializing discovery for the whole account.
        return await withTaskGroup(of: (Int, CompanionHost?).self) { group in
            var result = [Int: CompanionHost]()
            var next = candidates.enumerated().makeIterator()
            @Sendable func resolve(_ index: Int, _ peer: CompanionPeer) async -> (Int, CompanionHost?) {
                guard !Task.isCancelled else { return (index, nil) }
                let cached = known[peer.id]
                if peer.online, let announcement = presence(peer), announcement.hosting,
                   !Task.isCancelled,
                   let grant = try? await AuroraTailnetGrant.authorizeWithServerInfo(
                       peerID: peer.id, address: peer.ipv4, expectedHostCertHex: cached?.pin,
                       expectedHostUUID: cached?.hostUUID),
                   let pin = AuroraHostPin(grant.pin), !Task.isCancelled {
                    var found = await capabilities(address: peer.ipv4, pin: pin.hex, peerID: peer.id,
                        platform: announcement.platform, info: grant.info, client: client)
                    found.device.publicIPv6 = grant.publicIPv6
                    return (index, found)
                }
                guard let cached else { return (index, nil) }
                return (index, offline(cached, address: peer.ipv4))
            }
            for _ in 0..<min(4, candidates.count) {
                if let (index, peer) = next.next() {
                    group.addTask { await resolve(index, peer) }
                }
            }
            while let (index, host) = await group.next() {
                result[index] = host
                if !Task.isCancelled, let (i, peer) = next.next() {
                    group.addTask { await resolve(i, peer) }
                }
            }
            return result.keys.sorted().compactMap { result[$0] }
        }
    }

    static func offline(_ binding: CompanionBinding, address: String) -> CompanionHost {
        let mesh = AuroraTLSRoute.isTailnet(address)
        let device = AuroraDevice(id: "host-" + binding.hostUUID, name: binding.name, platform: binding.platform,
            online: false, canStream: false, lanAddress: mesh ? nil : address,
            tailscaleAddress: mesh ? address : nil, hostUuid: binding.hostUUID)
        return CompanionHost(binding: binding, device: device)
    }

    private static func capabilities(address: String, pin: String, peerID: String, platform: String,
                                     info: AuroraProtocolService.ServerInfo, client: AuroraAgentClient) async -> CompanionHost {
        let mesh = AuroraTLSRoute.isTailnet(address)
        let binding = CompanionBinding(peerID: peerID, hostUUID: info.uniqueId, pin: pin,
                                       name: info.hostname, platform: platform)
        let device = AuroraDevice(id: "host-" + info.uniqueId, name: info.hostname, platform: platform,
            online: true, canStream: true, lanAddress: mesh ? nil : address, tailscaleAddress: mesh ? address : nil,
            macAddress: info.mac.flatMap { $0.isEmpty || $0 == "00:00:00:00:00:00" ? nil : $0 },
            hostUuid: info.uniqueId, certSha256Hex: pin, serverCodecModeSupport: info.codecSupport)
        var host = CompanionHost(binding: binding, device: device)
        let capabilities = await client.queryCapabilities(host: address, certSha256Hex: pin)
        host.apply(capabilities)
        if capabilities?.features.contains("lockState") == true {
            host.lockState = await client.queryLockState(host: address, certSha256Hex: pin)
        }
        return host
    }

    static func direct(_ address: String, binding: CompanionBinding, client: AuroraAgentClient) async -> CompanionHost? {
        guard !Task.isCancelled, !AuroraTLSRoute.isTailnet(address),
              let info = await AuroraProtocolService.probeServerInfo(host: address, certSha256Hex: binding.pin,
                                                                      expectedUUID: binding.hostUUID),
              !Task.isCancelled else { return nil }
        return await capabilities(address: address, pin: binding.pin, peerID: binding.peerID,
                                  platform: binding.platform, info: info, client: client)
    }
}

// A saved IP is only a route hint. It never establishes or rotates a binding.
struct CompanionInventory: Codable, Sendable {
    var known: [String: CompanionBinding] = [:]
    var direct: [String: String] = [:] // LAN literal -> stable peer ID

    static func key(_ profile: AccountProfile) -> String {
        "aurora.companion.v1." + [profile.id, profile.login, profile.network]
            .map { Data($0.utf8).base64EncodedString() }.joined(separator: ".")
    }

    static func load(_ profile: AccountProfile) -> Self {
        guard let data = UserDefaults.standard.data(forKey: key(profile)),
              let inventory = try? JSONDecoder().decode(Self.self, from: data) else { return Self() }
        return inventory
    }

    func save(_ profile: AccountProfile) {
        if let data = try? JSONEncoder().encode(self) {
            UserDefaults.standard.set(data, forKey: Self.key(profile))
        }
    }

    mutating func attach(_ address: String, to binding: CompanionBinding) {
        direct = direct.filter { $0.value != binding.peerID }
        direct[address] = binding.peerID
        known[binding.peerID] = binding
    }

    func merge(_ mesh: [CompanionHost], client: AuroraAgentClient) async -> [CompanionHost] {
        var hosts = mesh
        for address in direct.keys.sorted() {
            guard !Task.isCancelled, let peer = direct[address], let binding = known[peer] else { continue }
            let index = hosts.firstIndex { $0.binding.peerID == peer }
            if let index, !hosts[index].binding.matches(binding) { continue }
            if var found = await CompanionDiscovery.direct(address, binding: binding, client: client) {
                if let index {
                    found.device.tailscaleAddress = hosts[index].device.tailscaleAddress
                    found.device.publicIPv6 = hosts[index].device.publicIPv6
                    hosts[index] = found
                } else {
                    hosts.append(found)
                }
            } else if let index {
                // A failed LAN route must not override a working mesh endpoint.
                if !hosts[index].device.online { hosts[index].device.lanAddress = address }
            } else {
                hosts.append(CompanionDiscovery.offline(binding, address: address))
            }
        }
        var seen = Set<String>()
        return hosts.filter { seen.insert($0.binding.hostUUID).inserted }
    }
}
