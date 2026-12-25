// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import AuroraCoreC
import Security
import CryptoKit
import ImageIO
import UniformTypeIdentifiers

struct DeviceCoverTarget: Sendable, Equatable {
    let id: String
    let key: String
    let binding: CompanionBinding
    let routes: [String]
    var wallpaperRevision: String

    func matchesCache(_ revision: String) -> Bool {
        !wallpaperRevision.isEmpty && revision.count == 64 &&
            revision.prefix(16).lowercased() == wallpaperRevision
    }

    init?(_ host: CompanionHost, account: AccountProfile, inventory: CompanionInventory) {
        let device = host.device
        let saved = host.binding
        guard !account.id.isEmpty, !saved.peerID.isEmpty,
              inventory.known[saved.peerID]?.matches(saved) == true,
              let uuid = UUID(uuidString: saved.hostUUID), UUID(uuidString: device.hostUuid) == uuid,
              let pin = AuroraHostPin(saved.pin) else { return nil }
        id = device.id
        wallpaperRevision = host.wallpaperRevision
        binding = saved
        let parts = [CompanionInventory.key(account), saved.peerID, uuid.uuidString, pin.hex]
        let scope = parts.map { Data($0.utf8).base64EncodedString() }.joined(separator: ".")
        key = Self.digest(Data(scope.utf8))
        // Offline catalog rows retain the saved binding but have no live certificate.
        let lan = device.lanAddress.flatMap { MobileAddressKind($0) == .lan && inventory.direct[$0] == saved.peerID ? $0 : nil }
        let mesh = device.tailscaleAddress.flatMap { MobileAddressKind($0) == .tailnetNode ? $0 : nil }
        routes = device.online && device.certSha256Hex == saved.pin
            ? MobileMediaRoute.candidates(lan: lan, tailnet: mesh)
            : []
    }

    static func digest(_ bytes: Data) -> String {
        SHA256.hash(data: bytes).map { String(format: "%02X", $0) }.joined()
    }
}

/// Serialized disk access and decode, independent of discovery and media startup.
actor DeviceCoverCache {
    struct Preview: Sendable {
        let image: CGImage
        let revision: String

        init?(_ data: Data) {
            guard data.count <= Int(AURORA_WALLPAPER_MAX_BYTES),
                  let source = CGImageSourceCreateWithData(data as CFData, nil),
                  CGImageSourceGetType(source) as String? == UTType.jpeg.identifier,
                  let props = CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any],
                  let width = props[kCGImagePropertyPixelWidth] as? Int,
                  let height = props[kCGImagePropertyPixelHeight] as? Int,
                  max(width, height) <= Int(AURORA_WALLPAPER_MAX_EDGE),
                  data.withUnsafeBytes({ raw in
                      aurora_wallpaper_valid(raw.bindMemory(to: UInt8.self).baseAddress, raw.count,
                                             Int32(clamping: width), Int32(clamping: height))
                  }),
                  let decoded = CGImageSourceCreateImageAtIndex(source, 0,
                      [kCGImageSourceShouldCacheImmediately: true] as CFDictionary),
                  decoded.width == width, decoded.height == height,
                  CGImageSourceGetStatusAtIndex(source, 0) == .statusComplete else { return nil }
            image = decoded
            revision = DeviceCoverTarget.digest(data)
        }
    }

    private let directory: URL?
    static let refreshInterval = Duration.milliseconds(Int(AURORA_WALLPAPER_REFRESH_MS))
    private var inFlight: Set<String> = []
    private struct Check {
        var revision: String
        let deadline: ContinuousClock.Instant
    }
    private var checks: [String: Check] = [:]
    init(directory: URL? = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)
        .first?.appendingPathComponent("AuroraDeviceCovers", isDirectory: true)) {
        self.directory = directory
    }

    func cached(_ target: DeviceCoverTarget) -> Preview? {
        cached(key: target.key)
    }

    // A display snapshot can only look up an existing local JPEG.
    func cached(key: String) -> Preview? {
        guard !Task.isCancelled, key.utf8.count == 64,
              key.utf8.allSatisfy({ (48...57).contains($0) || (65...70).contains($0) }),
              let file = directory?.appendingPathComponent(key + ".jpg"),
              let attr = try? file.resourceValues(forKeys: [.isRegularFileKey, .isSymbolicLinkKey, .fileSizeKey]),
              attr.isRegularFile == true, attr.isSymbolicLink != true,
              let size = attr.fileSize, size <= Int(AURORA_WALLPAPER_MAX_BYTES),
              let data = try? Data(contentsOf: file) else { return nil }
        return Preview(data)
    }

    // Keep inventory and Keychain I/O off the main actor. The cover worker
    // uses its own pinned HTTPS forwards and never borrows a playback lease.
    func renewalCredentials(for target: DeviceCoverTarget, device: AuroraDevice,
                            account: AccountProfile) -> (AuroraTailnetGrant.Renewal, Data)? {
        guard !Task.isCancelled, device.online, device.id == target.id,
              let renewal = AuroraTailnetGrant.Renewal(device: device, inventory: CompanionInventory.load(account)),
              renewal.peerID == target.binding.peerID, renewal.uuid == target.binding.hostUUID,
              renewal.pin == target.binding.pin, target.routes.contains(renewal.address),
              let client = try? AuroraClientIdentity.existing()?.certificateDER else { return nil }
        return (renewal, client)
    }

    // A newly authorized session can satisfy a previously denied first request.
    // Never renew a grant here: playback owns authorization during startup.
    func firstAfterAuthorization(_ target: DeviceCoverTarget,
        request: @Sendable (String, CompanionBinding, String) async -> (status: Int, data: Data)?
            = { await AuroraProtocolService.wallpaper(host: $0, binding: $1, query: $2) }) async -> Preview? {
        guard !Task.isCancelled, !target.routes.isEmpty else { return nil }
        if let preview = cached(target) { return preview }
        guard !inFlight.contains(target.key) else { return nil }
        checks.removeValue(forKey: target.key)
        return await refresh(target, revision: "", request: request)
    }

    // Unknown peers keep the last check's deadline even after a missed probe.
    private func due(_ target: DeviceCoverTarget, revision: String,
                     now: ContinuousClock.Instant) -> ContinuousClock.Instant? {
        guard !target.routes.isEmpty, !target.matchesCache(revision) else { return nil }
        if let check = checks[target.key], check.deadline > now,
           target.wallpaperRevision.isEmpty || target.wallpaperRevision == check.revision {
            return check.deadline
        }
        // A cancelled worker may still be unwinding its HTTPS request.
        return inFlight.contains(target.key) ? now + .milliseconds(250) : now
    }

    // Only live routes need a timer. Keep deadlines across temporary removal.
    func nextCheck(for targets: [DeviceCoverTarget], revisions: [String: String] = [:],
                   now: ContinuousClock.Instant = ContinuousClock.now) -> ContinuousClock.Instant? {
        guard directory != nil else { return nil }
        checks = checks.filter { $0.value.deadline > now }
        return targets.compactMap { due($0, revision: revisions[$0.key] ?? "", now: now) }.min()
    }

    // A nil result preserves the displayed image and the previous file, including on 204.
    func refresh(_ target: DeviceCoverTarget, revision: String,
                 now: ContinuousClock.Instant = ContinuousClock.now,
                 renew: @Sendable () async -> String? = { nil },
                 request: @Sendable (String, CompanionBinding, String) async -> (status: Int, data: Data)?
                     = { await AuroraProtocolService.wallpaper(host: $0, binding: $1, query: $2) }) async -> Preview? {
        guard !Task.isCancelled, !target.routes.isEmpty, let directory,
              let deadline = due(target, revision: revision, now: now), deadline <= now,
              inFlight.insert(target.key).inserted else { return nil }
        defer { inFlight.remove(target.key) }
        // Reserve before the first await. Failure, cancellation and 204 all
        // consume this check, including any route fallback within it.
        let interval = revision.isEmpty && !target.wallpaperRevision.isEmpty ? Duration.seconds(15) : Self.refreshInterval
        checks[target.key] = Check(revision: target.wallpaperRevision, deadline: now + interval)
        var buffer = [CChar](repeating: 0, count: Int(AURORA_WALLPAPER_QUERY_SIZE))
        let capacity = buffer.count
        guard aurora_wallpaper_query(revision, &buffer, capacity) else { return nil }
        let query = String(cString: buffer)
        // Try existing routes first. Only a failed pairing probe or an auth
        // rejection warrants one verified renewal, never a malformed JPEG.
        var routes = target.routes[...]
        var mayRenew = true
        while !Task.isCancelled {
            let host: String
            if let next = routes.popFirst() {
                host = next
            } else {
                guard mayRenew, let renewed = await renew(), !Task.isCancelled,
                      target.routes.contains(renewed) else { return nil }
                mayRenew = false
                host = renewed
            }
            guard let reply = await request(host, target.binding, query) else { continue }
            guard !Task.isCancelled else { return nil }
            if reply.status == 401 || reply.status == 403 { continue }
            mayRenew = false
            if reply.status == 204 { return nil }
            guard reply.status == 200, let preview = Preview(reply.data) else { continue }
            guard preview.revision != revision else { return nil }
            do {
                try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true,
                                                        attributes: [.posixPermissions: 0o700])
                var options: Data.WritingOptions = .atomic
                #if os(iOS)
                options.insert(.completeFileProtection)
                #endif
                guard !Task.isCancelled else { return nil }
                try reply.data.write(to: directory.appendingPathComponent(target.key + ".jpg"), options: options)
                // Once satisfied, only legacy polling needs the deadline. If the
                // cache is later evicted, the same hint must fetch again immediately.
                checks[target.key] = Check(revision: target.matchesCache(preview.revision) ? "" : target.wallpaperRevision,
                                            deadline: now + Self.refreshInterval)
                return preview
            } catch { return nil }
        }
        return nil
    }
}

struct CompanionPeer: Decodable, Sendable, Equatable {
    let id: String
    let hostname: String
    let ipv4: String
    let online: Bool
    let os: String
    var lan: String? = nil

    var isNode: Bool { MobileAddressKind(ipv4) == .tailnetNode }

    var lanCandidate: String? {
        guard isNode, let lan, MobileAddressKind(lan) == .lan else { return nil }
        return lan
    }
}

/// Only a successful grant followed by authenticated Sunshine serverinfo establishes this
/// binding. A presence UUID belongs to the desktop app, not necessarily to Sunshine.
struct CompanionBinding: Codable, Sendable, Equatable {
    let peerID: String
    let hostUUID: String
    let pin: String
    // Older inventories always have a name. Without discovery metadata the
    // binding is still mandatory for pin/UUID checks, but cannot create a card.
    var name: String?
    let platform: String
    var presenceUUID: UUID? = nil
    var hasHistory: Bool { name != nil }

    func matches(_ other: Self) -> Bool {
        peerID == other.peerID && hostUUID == other.hostUUID && pin == other.pin
    }
}

struct CompanionHost: Sendable {
    var binding: CompanionBinding
    var device: AuroraDevice
    var lockState: AuroraAgentLockState?
    var announced = false
    var wallpaperRevision = ""
    private(set) var capabilitiesVerified = false

    // Only reuse authenticated data from this discovery pass, after the
    // alternate route independently proved its pin, UUID and pairing.
    mutating func reuseCapabilities(from source: CompanionHost?) -> Bool {
        guard let source, source.capabilitiesVerified, source.device.online,
              source.device.canStream, source.binding.matches(binding) else { return false }
        device.supportsPower = source.device.supportsPower
        device.supportsFiles = source.device.supportsFiles
        device.supportsClipboard = source.device.supportsClipboard
        device.supportsTerminal = source.device.supportsTerminal
        lockState = source.lockState
        capabilitiesVerified = true
        return true
    }

    @discardableResult
    mutating func apply(_ capabilities: AuroraAgentCapabilities?) -> Bool {
        let features = capabilities?.declaration ?? aurora_agent_capabilities_t()
        capabilitiesVerified = features.verified
        device.supportsPower = features.power
        device.supportsFiles = features.files
        device.supportsClipboard = features.clipboard && capabilities?.features.contains("clipboardV3") == true
        device.supportsTerminal = features.terminal
        if !features.lock_state { lockState = nil }
        return features.lock_state
    }
}

enum CompanionDiscovery {
    // The Go call waits synchronously for UDP. Keep those waits off the
    // cooperative pool used by the concurrently running pinned LAN probes.
    private static func meshPresence(_ peer: CompanionPeer) async -> DecodedPresencePacket? {
        guard !Task.isCancelled else { return nil }
        return await withCheckedContinuation { continuation in
            DispatchQueue.global(qos: .utility).async {
                continuation.resume(returning: presence(peer))
            }
        }
    }

    private static func presence(_ peer: CompanionPeer) -> DecodedPresencePacket? {
        guard peer.isNode else { return nil }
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

    static func announcements(_ peers: [CompanionPeer]) async -> [String: DecodedPresencePacket] {
        let online = peers.filter { $0.online && $0.isNode && ["windows", "macos", "darwin"].contains($0.os.lowercased()) }
        return await withTaskGroup(of: (String, DecodedPresencePacket?).self) { group in
            var result: [String: DecodedPresencePacket] = [:]
            var remaining = online.makeIterator()
            for _ in 0..<min(online.count, 4) {
                if let peer = remaining.next() { group.addTask { (peer.id, await meshPresence(peer)) } }
            }
            while let (id, packet) = await group.next() {
                result[id] = packet
                if !Task.isCancelled, let peer = remaining.next() { group.addTask { (peer.id, await meshPresence(peer)) } }
            }
            return result
        }
    }

    static func discover(_ peers: [CompanionPeer], known: [String: CompanionBinding],
                         client: AuroraAgentClient, replies: [String: DecodedPresencePacket]? = nil) async -> [CompanionHost] {
        let candidates = peers.filter { peer in
            !peer.id.isEmpty && (known[peer.id] != nil || ["windows", "macos", "darwin"].contains(peer.os.lowercased()))
                && peer.isNode
        }
        // Keep a slow or sleeping PC from serializing discovery for the whole account.
        return await withTaskGroup(of: (Int, CompanionHost?).self) { group in
            var result = [Int: CompanionHost]()
            var next = candidates.enumerated().makeIterator()
            @Sendable func resolve(_ index: Int, _ peer: CompanionPeer) async -> (Int, CompanionHost?) {
                guard !Task.isCancelled else { return (index, nil) }
                let cached = known[peer.id]
                // A fresh batch already tested these peers. Avoid a second UDP scan.
                let reply: DecodedPresencePacket?
                if let replies { reply = replies[peer.id] }
                else { reply = peer.online ? await meshPresence(peer) : nil }
                if let announcement = reply, announcement.hosting,
                   !Task.isCancelled,
                   let grant = try? await AuroraTailnetGrant.authorizeWithServerInfo(
                       peerID: peer.id, address: peer.ipv4, expectedHostCertHex: cached?.pin,
                       expectedHostUUID: cached?.hostUUID),
                   let pin = AuroraHostPin(grant.pin), !Task.isCancelled {
                    var found = await capabilities(address: peer.ipv4, pin: pin.hex, peerID: peer.id,
                        platform: announcement.platform, info: grant.info, client: client)
                    found.binding.presenceUUID = UUID(uuidString: announcement.uuid)
                    found.wallpaperRevision = announcement.wallpaperRevision
                    found.device.publicIPv6 = grant.publicIPv6
                    return (index, found)
                }
                guard var cached else { return (index, nil) }
                if let reply {
                    // A decoded reply establishes presence only, never streaming trust.
                    if !cached.hasHistory { cached.name = reply.name }
                    cached.presenceUUID = UUID(uuidString: reply.uuid)
                }
                guard cached.hasHistory else { return (index, nil) }
                var knownHost = offline(cached, address: peer.ipv4)
                knownHost.announced = reply != nil
                knownHost.wallpaperRevision = reply?.wallpaperRevision ?? ""
                return (index, knownHost)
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
        let kind = MobileAddressKind(address)
        let device = AuroraDevice(id: "host-" + binding.hostUUID, name: binding.name ?? "", platform: binding.platform,
            online: false, canStream: false, lanAddress: kind == .lan ? address : nil,
            tailscaleAddress: kind == .tailnetNode ? address : nil, hostUuid: binding.hostUUID)
        return CompanionHost(binding: binding, device: device)
    }

    static func authenticated(address: String, pin: String, peerID: String, platform: String,
                              info: AuroraProtocolService.ServerInfo) -> CompanionHost {
        let kind = MobileAddressKind(address)
        let binding = CompanionBinding(peerID: peerID, hostUUID: info.uniqueId, pin: pin,
                                       name: info.hostname, platform: platform)
        let device = AuroraDevice(id: "host-" + info.uniqueId, name: info.hostname, platform: platform,
            online: true, canStream: true, lanAddress: kind == .lan ? address : nil, tailscaleAddress: kind == .tailnetNode ? address : nil,
            macAddress: info.mac.flatMap { $0.isEmpty || $0 == "00:00:00:00:00:00" ? nil : $0 },
            hostUuid: info.uniqueId, certSha256Hex: pin, serverCodecModeSupport: info.codecSupport)
        return CompanionHost(binding: binding, device: device)
    }

    private static func capabilities(address: String, pin: String, peerID: String, platform: String,
                                     info: AuroraProtocolService.ServerInfo, client: AuroraAgentClient) async -> CompanionHost {
        let host = authenticated(address: address, pin: pin, peerID: peerID, platform: platform, info: info)
        return await enriched(host, address: address, client: client)
    }

    static func enriched(_ source: CompanionHost, address: String, client: AuroraAgentClient,
                         verified: CompanionHost? = nil) async -> CompanionHost {
        var host = source
        let pin = host.binding.pin
        if host.reuseCapabilities(from: verified) { return host }
        let capabilities = await client.queryCapabilities(host: address, certSha256Hex: pin)
        if host.apply(capabilities) {
            host.lockState = await client.queryLockState(host: address, certSha256Hex: pin)
        }
        return host
    }

    static func verifyLAN(_ candidate: CompanionInventory.LocalRoute) async -> AuroraProtocolService.ServerInfo? {
        guard !Task.isCancelled, MobileAddressKind(candidate.address) == .lan,
              let pin = AuroraHostPin(candidate.binding.pin),
              let client = try? AuroraClientIdentity.existing(),
              let connection = await AuroraProtocolService.startupConnection(
                host: candidate.address, pin: pin, client: client) else { return nil }
        let result = await AuroraProtocolService.startupProbe(connection, uuid: candidate.binding.hostUUID,
                                                              timeout: Double(AURORA_ROUTE_PROBE_MS) / 1000)
        guard case .paired(let info) = result, !Task.isCancelled else { return nil }
        return info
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

    static func load(_ profile: AccountProfile, defaults: UserDefaults = .standard) -> Self {
        guard let data = defaults.data(forKey: key(profile)),
              let inventory = try? JSONDecoder().decode(Self.self, from: data) else { return Self() }
        return inventory
    }

    @discardableResult
    func save(_ profile: AccountProfile, defaults: UserDefaults = .standard) -> Bool {
        guard let data = try? JSONEncoder().encode(self) else { return false }
        defaults.set(data, forKey: Self.key(profile))
        return true
    }

    mutating func recordMesh(_ mesh: [CompanionHost], members: Set<String>) {
        for host in mesh where members.contains(host.binding.peerID) {
            let peer = host.binding.peerID
            if host.device.online || (host.announced && known[peer]?.matches(host.binding) == true) {
                known[peer] = host.binding
            }
        }
    }

    mutating func attach(_ address: String, to binding: CompanionBinding) {
        guard MobileAddressKind(address) == .lan else { return }
        direct = direct.filter { $0.value != binding.peerID }
        direct[address] = binding.peerID
        known[binding.peerID] = binding
    }

    struct LocalRoute: Sendable, Equatable {
        let address: String
        let binding: CompanionBinding

        func canReuse(_ previous: Self) -> Bool {
            // Removing a card preserves the pin. A result from before that
            // removal is still stale even if the roster repeats its LAN IP.
            address == previous.address && binding.matches(previous.binding) &&
                (binding.hasHistory || !previous.binding.hasHistory)
        }
    }

    struct LocalScan: Sendable {
        var attempted: [LocalRoute] = []
        var verified: [CompanionHost] = []

        func host(for route: LocalRoute) -> CompanionHost? {
            verified.first { $0.binding.matches(route.binding) && $0.device.lanAddress == route.address }
        }
    }

    // Only the current account's roster can admit a saved address. A peer
    // marked offline by the mesh can still be reachable on its own LAN.
    func localRoutes(_ peers: [CompanionPeer]) -> [LocalRoute] {
        var routes = [LocalRoute]()
        let members = Set(peers.filter(\.isNode).map(\.id))
        func append(_ address: String, peer: String) {
            guard !peer.isEmpty, members.contains(peer), MobileAddressKind(address) == .lan,
                  let saved = known[peer], saved.peerID == peer, UUID(uuidString: saved.hostUUID) != nil,
                  AuroraHostPin(saved.pin) != nil,
                  !routes.contains(where: { $0.address == address && $0.binding.peerID == peer }) else { return }
            routes.append(LocalRoute(address: address, binding: saved))
        }
        for peer in peers where peer.online {
            if let address = peer.lanCandidate { append(address, peer: peer.id) }
        }
        for address in direct.keys.sorted() {
            if let peer = direct[address] { append(address, peer: peer) }
        }
        return routes
    }

    typealias LANProbe = @Sendable (LocalRoute) async -> AuroraProtocolService.ServerInfo?
    typealias LANReady = @MainActor @Sendable (CompanionHost) -> Void

    // Publish each pinned result before agent RPCs, other LAN addresses or
    // Tailscale presence/grant finish. Do not cache successes across scans.
    func scanLAN(_ peers: [CompanionPeer], previous: LocalScan = .init(),
                 probe: @escaping LANProbe = { await CompanionDiscovery.verifyLAN($0) },
                 ready: @escaping LANReady = { _ in }) async -> LocalScan {
        let started = MobileMediaRoute.uptimeMs
        let routes = localRoutes(peers)
        var scan = LocalScan(attempted: routes)
        var remaining = [LocalRoute]()
        for route in routes {
            if previous.attempted.contains(where: route.canReuse) {
                if let verified = previous.host(for: route) { scan.verified.append(verified) }
            } else {
                remaining.append(route)
            }
        }
        guard !remaining.isEmpty, !Task.isCancelled else { return scan }
        await withTaskGroup(of: CompanionHost?.self) { group in
            var todo = remaining.makeIterator()
            @Sendable func check(_ route: LocalRoute) async -> CompanionHost? {
                guard !Task.isCancelled, let info = await probe(route), !Task.isCancelled,
                      info.uniqueId == route.binding.hostUUID.lowercased() else { return nil }
                let verified = CompanionDiscovery.authenticated(address: route.address, pin: route.binding.pin,
                    peerID: route.binding.peerID, platform: route.binding.platform, info: info)
                var binding = route.binding
                if !binding.hasHistory { binding.name = info.hostname }
                return CompanionHost(binding: binding, device: verified.device)
            }
            for _ in 0..<min(4, remaining.count) {
                if let route = todo.next() { group.addTask { await check(route) } }
            }
            for await result in group {
                guard !Task.isCancelled else { group.cancelAll(); break }
                if let result {
                    scan.verified.append(result)
                    await ready(result)
                }
                if let route = todo.next() { group.addTask { await check(route) } }
            }
        }
        if !Task.isCancelled {
            let verified = remaining.filter { scan.host(for: $0) != nil }.count
            AuroraMobileLog.shared.record("discovery.lan", verified == 0 ? .ignored : .ok, .init("attempts", remaining.count),
                .init("verified", verified), .init("elapsed_ms", MobileMediaRoute.uptimeMs - started))
        }
        return scan
    }

    mutating func merge(_ mesh: [CompanionHost], peers: [CompanionPeer], client: AuroraAgentClient,
                        previous: LocalScan = .init(), ready: @escaping LANReady = { _ in }) async -> [CompanionHost] {
        let members = Set(peers.filter(\.isNode).map(\.id))
        let currentMesh = mesh.filter { host in
            let peer = host.binding.peerID
            return members.contains(peer) && (host.device.online || host.announced || known[peer]?.hasHistory == true)
        }
        // A grant can add a binding or establish a better LAN hint. Recheck
        // membership and identity; probe only newly learned endpoints.
        let scan = await scanLAN(peers, previous: previous, ready: ready)
        var local = [CompanionHost]()
        var selected = Set<String>()
        for route in scan.attempted {
            let binding = route.binding
            guard !Task.isCancelled, let host = scan.host(for: route),
                  !currentMesh.contains(where: { $0.binding.peerID == binding.peerID && !$0.binding.matches(binding) }),
                  selected.insert(binding.peerID).inserted else { continue }
            // Prefer the current pass's mesh metadata over an earlier LAN
            // probe. A verified LAN response can also restore a card alone.
            attach(route.address, to: binding.hasHistory ? binding : host.binding)
            local.append(await CompanionDiscovery.enriched(host, address: route.address, client: client,
                verified: currentMesh.first(where: { $0.binding.matches(binding) })))
        }
        for address in direct.keys.sorted() {
            guard let peer = direct[address], members.contains(peer), !selected.contains(peer),
                  let binding = known[peer], binding.hasHistory, binding.peerID == peer, MobileAddressKind(address) == .lan,
                  !currentMesh.contains(where: { $0.binding.peerID == peer && ($0.device.online || !$0.binding.matches(binding)) })
            else { continue }
            local.append(CompanionDiscovery.offline(binding, address: address))
        }
        return Self.catalog(mesh: currentMesh, local: local)
    }

    static func catalog(mesh: [CompanionHost], local: [CompanionHost]) -> [CompanionHost] {
        let hosts = mesh + local
        guard !hosts.isEmpty else { return [] }
        var keys = [String: Int32]()
        func token(_ value: String) -> Int32 {
            if value.isEmpty { return 0 }
            if let key = keys[value] { return key }
            let key = Int32(keys.count + 1)
            keys[value] = key
            return key
        }
        let candidates = hosts.enumerated().map { index, host in
            aurora_presence_candidate(identity: token(host.binding.peerID),
                host: token(host.binding.hostUUID.lowercased()), mesh: index < mesh.count,
                live: host.announced || host.device.online, stream: host.device.canStream)
        }
        var rows = Array(repeating: aurora_presence_row(), count: hosts.count)
        let count = aurora_presence_merge(candidates, candidates.count, true, &rows)
        return rows.prefix(count).map { row in
            var result = hosts[Int(row.primary)]
            result.device.online = row.online
            result.device.canStream = row.can_stream
            if row.mesh >= 0 {
                let meshHost = hosts[Int(row.mesh)]
                if result.binding.matches(meshHost.binding) {
                    result.wallpaperRevision = meshHost.wallpaperRevision
                }
                let remote = meshHost.device
                result.device.tailscaleAddress = remote.tailscaleAddress
                result.device.publicIPv6 = remote.publicIPv6
            }
            if row.lan >= 0 { result.device.lanAddress = hosts[Int(row.lan)].device.lanAddress }
            return result
        }
    }
}
