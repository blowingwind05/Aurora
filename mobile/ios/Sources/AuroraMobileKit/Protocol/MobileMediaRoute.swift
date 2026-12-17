// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import Network

/// The media sockets share one relay lease. HTTPS requests continue to pin the
/// original PC identity on their own route, including after a transport change.
struct MobileMediaRoute: Sendable {
    let address: String
    let basePort: UInt16
    private let lease: String?

    private struct Lease: Decodable {
        let lease: String
        let port: UInt16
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
