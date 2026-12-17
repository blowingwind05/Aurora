// SPDX-License-Identifier: GPL-3.0-only
import Foundation

struct DisplayInventory: Decodable, Sendable {
    struct Target: Decodable, Sendable {
        let id: UInt32
        let name: String
        let kind: String
        let ready: Bool
        let selectable: Bool
        let removable: Bool
        let width, height, refreshRate: Int

        func display(canSelect: Bool) -> RemoteDisplay {
            var result = RemoteDisplay(id: String(id), name: name, width: width, height: height,
                                       refreshRate: refreshRate, isVirtual: kind == "virtual")
            result.selectable = canSelect && ready && selectable
            result.removable = result.isVirtual && removable
            return result
        }
    }

    let status: String
    let canCreate, canSelect: Bool
    let activeDisplayId, pendingDisplayId, displayId: UInt32?
    let switchGeneration, firstFrame: UInt32?
    let displays: [Target]

    var active: Target? { displays.first { $0.ready && $0.id == activeDisplayId } }

    enum Command: Equatable {
        case list, create, select(UInt32), remove(UInt32)
        var query: String {
            switch self {
            case .list: return "operation=list"
            case .create: return "operation=create"
            case .select(let id): return "operation=select&id=\(id)"
            case .remove(let id): return "operation=remove&id=\(id)"
            }
        }
    }

    static func parse(_ bytes: Data) -> DisplayInventory? {
        guard let result = try? JSONDecoder().decode(Self.self, from: bytes),
              ["ok", "pending"].contains(result.status),
              (1...32).contains(result.displays.count),
              result.displays.allSatisfy({ $0.id != 0 }),
              Set(result.displays.map(\.id)).count == result.displays.count else { return nil }
        return result
    }

    static func request(_ operation: Command, host: String, certificate: String) async -> DisplayInventory? {
        guard let data = await AuroraProtocolService.sendPinnedControl(host: host, certSha256Hex: certificate,
            path: "aurora-session-displays", query: operation.query) else { return nil }
        return parse(data)
    }
}
