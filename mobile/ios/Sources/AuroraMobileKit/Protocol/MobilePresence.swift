// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import Foundation
import Network

enum MobileAddressKind: Int32, Sendable {
    case other = 0, lan = 1, tailnetNode = 2, tailnetReserved = 3, publicIPv6 = 4

    init(_ address: String) {
        guard let literal = AuroraTLSRoute.literal(address),
              let bytes = IPv4Address(literal)?.rawValue ?? IPv6Address(literal)?.rawValue else {
            self = .other
            return
        }
        let kind = bytes.withUnsafeBytes { raw in
            aurora_address_kind(raw.bindMemory(to: UInt8.self).baseAddress, raw.count)
        }
        self = Self(rawValue: kind) ?? .other
    }
}

enum MobileTailnetState: Int32, Sendable {
    case unknown = 0, starting = 1, stopped = 2, needsLogin = 3, needsApproval = 4, connected = 5

    init(_ state: String) {
        let code = state.withCString { aurora_tailnet_state($0, state.utf8.count) }
        self = Self(rawValue: code) ?? .unknown
    }
}
