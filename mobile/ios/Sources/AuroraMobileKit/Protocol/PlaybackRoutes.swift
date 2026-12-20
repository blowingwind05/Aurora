// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import Foundation

/// Create at first frame, once per playback epoch. Cancel the watcher on handoff.
/// The owner must recheck its account and playback epoch before applying a result.
actor PlaybackRoutes {
    struct Winner: Equatable, Sendable {
        let address: String
        let kind: Int
    }

    typealias Hint = @MainActor @Sendable () async -> String?
    typealias Current = @MainActor @Sendable () -> Bool
    typealias Fetch = @Sendable (String, String) async -> Data?

    private let active: Winner?
    private let lan: String?
    private let tailnet: String?
    private var publicIPv6: [String]
    private let hostUUID: String
    private let pin: String
    private let appID: Int
    private let fetch: Fetch
    private let now: @Sendable () -> Int64
    private let hasIPv6Route: @Sendable (String) -> Bool
    private var unavailableUntil: [String: Int64] = [:]
    private var cooling: Bool
    private var last: Int64
    private var busy = false

    // Keep the session's original addresses. Never return a loopback forwarder.
    init(active: String, lan: String?, tailnet: String?, publicIPv6: [String],
         hostUUID: String, certSha256Hex: String, appID: Int, first: Bool,
         now: @escaping @Sendable () -> Int64 = { MobileMediaRoute.uptimeMs },
         hasIPv6Route: @escaping @Sendable (String) -> Bool = { host in
             host.withCString { aurora_route_ipv6_egress($0) }
         },
         fetch: @escaping Fetch = { host, pin in
             // sendPinnedControl owns and closes its temporary AuroraTLSRoute.
             await AuroraProtocolService.sendPinnedControl(host: host, certSha256Hex: pin,
                 path: "serverinfo", query: "", method: "GET",
                 timeoutSeconds: Double(AURORA_ROUTE_PROBE_MS) / 1000, includeUniqueId: true)
         }) {
        self.lan = lan.flatMap { MobileAddressKind($0) == .lan ? $0 : nil }
        self.tailnet = tailnet.flatMap { MobileAddressKind($0) == .tailnetNode ? $0 : nil }
        self.publicIPv6 = publicIPv6.filter { MobileAddressKind($0) == .publicIPv6 }
        self.hostUUID = hostUUID
        self.pin = certSha256Hex
        self.appID = appID
        self.cooling = !first
        self.now = now
        self.last = now()
        self.hasIPv6Route = hasIPv6Route
        self.fetch = fetch
        // A verified LAN hint may have become active after a previous migration.
        let ip = AuroraTLSRoute.literal(active)
        let kind: Int
        switch MobileAddressKind(active) {
        case .lan: kind = 1
        case .tailnetNode where self.tailnet.flatMap(AuroraTLSRoute.literal) == ip: kind = 2
        case .publicIPv6 where self.publicIPv6.contains(where: { AuroraTLSRoute.literal($0) == ip }): kind = 3
        default: kind = 0
        }
        self.active = kind != 0 && UUID(uuidString: hostUUID) != nil && AuroraHostPin(certSha256Hex) != nil
            && appID > 0 ? Winner(address: active, kind: kind) : nil
    }

    func replaceOffer(_ address: String?) {
        let next = [address].compactMap { $0 }.filter { MobileAddressKind($0) == .publicIPv6 }
        unavailableUntil = unavailableUntil.filter { next.contains($0.key) }
        publicIPv6 = next
    }

    func watch(lanHint: Hint = { nil }, isCurrent: Current) async -> Winner? {
        guard active != nil else { return nil }
        while !Task.isCancelled, await isCurrent() {
            if let winner = await survey(lanHint: lanHint, isCurrent: isCurrent) {
                guard await isCurrent(), !Task.isCancelled else { return nil }
                return winner
            }
            do { try await Task.sleep(nanoseconds: 250_000_000) }
            catch { return nil }
        }
        return nil
    }

    /// Poll once. Recovery skips the broken endpoint and keeps its row for C indexing.
    func survey(recovery: Bool = false, networkChanged: Bool = false, lanHint: Hint = { nil }, isCurrent: Current) async -> Winner? {
        guard let active, let activeIP = AuroraTLSRoute.literal(active.address),
              !Task.isCancelled, await isCurrent(), !Task.isCancelled, !busy else { return nil }
        if networkChanged { unavailableUntil.removeAll() }
        let started = now()
        let flags = aurora_route_check_flags(Int32(active.kind), tailnet != nil, !publicIPv6.isEmpty,
            networkChanged, started - last, recovery, cooling)
        guard flags != 0 else { return nil }
        busy = true
        defer {
            busy = false
            cooling = false
            last = now()
        }

        var routes = [active]
        var seen = Set([activeIP])
        func append(_ address: String?, _ kind: Int) {
            guard routes.count < Int(AURORA_ROUTE_SAMPLE_LIMIT), let address,
                  let ip = AuroraTLSRoute.literal(address), seen.insert(ip).inserted else { return }
            routes.append(Winner(address: address, kind: kind))
        }
        if flags & Int32(AURORA_CHECK_LAN) != 0 {
            append(lan, 1)
            if let hint = await lanHint(), MobileAddressKind(hint) == .lan { append(hint, 1) }
        }
        if flags & Int32(AURORA_CHECK_TAILNET) != 0 { append(tailnet, 2) }
        if flags & Int32(AURORA_CHECK_PUBLIC) != 0 {
            for ip in publicIPv6 where (unavailableUntil[ip] ?? 0) <= started && hasIPv6Route(ip) {
                append(ip, 3)
            }
        }
        guard routes.count > 1 else { return nil }

        // A bitrate reduction can clear loss mid-survey. Keep only fresh, same-session samples.
        func valid() async -> Bool {
            guard !Task.isCancelled, await isCurrent(), !Task.isCancelled, now() - started < Int64(AURORA_ROUTE_ROUND_MS)
            else { return false }
            return true
        }

        var rows = [Int32]()
        var decision = 0
        for (index, route) in routes.enumerated() {
            var times = [Int32](repeating: -1, count: 3)
            if index != 0 || (!recovery && (route.kind != 3 || hasIPv6Route(route.address))) {
                for i in times.indices {
                    guard await valid() else { return nil }
                    let before = now()
                    let data = await request(route.address)
                    let elapsed = now() - before
                    guard await valid() else { return nil }
                    guard elapsed >= 0, elapsed < Int64(AURORA_ROUTE_PROBE_MS), let data else { continue }
                    guard let info = AuroraProtocolService.parsePairedServerInfo(data, host: route.address,
                        expectedUUID: hostUUID, rtt: Int(elapsed)), info.currentGame == appID else {
                        // A different app or identity invalidates earlier successes on this endpoint.
                        if index == 0 { return nil }
                        times = [-1, -1, -1]
                        break
                    }
                    times[i] = Int32(max(1, elapsed))
                }
            }
            if index > 0 && route.kind == 3 && times.allSatisfy({ $0 < 0 }) {
                unavailableUntil[route.address] = now() + 60_000
            }
            rows.append(Int32(route.kind))
            rows.append(contentsOf: times)
            decision = Int(aurora_route_pick(rows, index + 1, recovery))
            if decision < 0 { break }
        }
        let index = decision < 0 ? -decision - 1 : decision
        guard index > 0, routes.indices.contains(index), await valid() else { return nil }
        return routes[index]
    }

    private func request(_ host: String) async -> Data? {
        await withTaskGroup(of: Data?.self) { group in
            group.addTask { [fetch, pin] in await fetch(host, pin) }
            group.addTask {
                try? await Task.sleep(for: .milliseconds(Int(AURORA_ROUTE_PROBE_MS)))
                return nil
            }
            defer { group.cancelAll() }
            return await group.next() ?? nil
        }
    }
}
