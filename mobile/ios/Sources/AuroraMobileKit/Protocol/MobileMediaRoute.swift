// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import Network
import AuroraCoreC

/// The media sockets share one relay lease. HTTPS requests continue to pin the
/// original PC identity on their own route, including after a transport change.
struct MobileMediaRoute: Sendable {
    let address: String
    let basePort: UInt16
    let lease: String?

    var initialPathLabel: String {
        if lease != nil { return "Tailscale" }
        if MobileAddressKind(address) == .publicIPv6 { return "IPv6" }
        return "局域网"
    }

    static var uptimeMs: Int64 { Int64(DispatchTime.now().uptimeNanoseconds / 1_000_000) }

    // Only the caller that still owns the display epoch may publish this result to the core.
    func samplePath(request: @escaping @Sendable (String) -> String? = { lease in
        AuroraNativeBridge.shared.tailnetResult("stream-path", id: 86, params: ["lease": lease], as: String.self)
    }) async -> String? {
        guard let lease, !Task.isCancelled else { return nil }
        let result = await Task.detached(priority: .utility) { request(lease) }.value
        return Task.isCancelled ? nil : result
    }

    private struct Lease: Decodable {
        let lease: String
        let port: UInt16
    }

    static func startupCandidates(lan: String?, tailnet: String?) -> [String] {
        candidates(lan: lan.flatMap { MobileAddressKind($0) == .lan ? $0 : nil },
                   tailnet: tailnet.flatMap { MobileAddressKind($0) == .tailnetNode ? $0 : nil })
    }

    static func candidates(lan: String?, tailnet: String?) -> [String] {
        (0...1).compactMap { index -> String? in
            switch aurora_route_initial(lan != nil, tailnet != nil, UInt32(index)) {
            case Int32(AURORA_ROUTE_LAN.rawValue): return lan
            case Int32(AURORA_ROUTE_TAILNET.rawValue): return tailnet
            default: return nil
            }
        }
    }

    static func powerRoutes(active: String?, lan: String?, tailnet: String?) -> [String] {
        var routes = candidates(lan: lan, tailnet: tailnet)
        if let active, !active.isEmpty {
            routes.removeAll { $0 == active }
            routes.insert(active, at: 0)
        }
        return routes
    }

    static func open(_ host: String) async -> Self? {
        guard let ip = AuroraTLSRoute.literal(host) else { return nil }
        guard AuroraTLSRoute.isTailnet(ip) else {
            return Self(address: ip, basePort: 0, lease: nil)
        }
        guard IPv4Address(ip) != nil, !Task.isCancelled,
              let result = AuroraNativeBridge.shared.tailnetResult("open", id: 77,
                params: ["address": ip, "port": 48989], as: Lease.self), !result.lease.isEmpty
        else { return nil }
        let route = Self(address: "127.0.0.1", basePort: result.port, lease: result.lease)
        guard result.port > 5, result.port <= UInt16.max - 21, !Task.isCancelled else {
            route.close()
            return nil
        }
        return route
    }

    func close() {
        guard let lease else { return }
        Task.detached {
            _ = AuroraNativeBridge.shared.tailnetResult("close", id: 78,
                params: ["lease": lease], as: [String: Bool].self)
        }
    }
}
