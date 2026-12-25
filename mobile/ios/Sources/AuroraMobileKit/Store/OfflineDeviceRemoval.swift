// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import Foundation

// Capture the selection before showing the confirmation. Neither a recycled
// card ID nor a switch away from and back to this account can retarget it.
struct OfflineDeviceRemoval: Equatable {
    let deviceID: String
    let name: String
    private let scope: String
    private let epoch: UUID
    private let binding: CompanionBinding

    init?(device: AuroraDevice, binding: CompanionBinding, profile: AccountProfile, epoch: UUID) {
        guard !profile.id.isEmpty, !device.online, !device.canStream, binding.hasHistory,
              !binding.peerID.isEmpty, device.hostUuid == binding.hostUUID else { return nil }
        deviceID = device.id
        name = device.name
        scope = CompanionInventory.key(profile)
        self.epoch = epoch
        self.binding = binding
    }

    // Called synchronously on the store's actor. Check all visible rows as
    // well as aliases that were collapsed or dropped from the current roster.
    func confirm(profile: AccountProfile, epoch: UUID, selectedID: String, devices: [AuroraDevice],
                 defaults: UserDefaults = .standard) -> Set<String>? {
        guard scope == CompanionInventory.key(profile), self.epoch == epoch, selectedID == deviceID,
              let selected = devices.first(where: { $0.id == deviceID }),
              selected.hostUuid == binding.hostUUID, !selected.online, !selected.canStream else { return nil }
        var inventory = CompanionInventory.load(profile, defaults: defaults)
        let history = inventory.known.compactMap { peer, saved in
            saved.hasHistory && saved.peerID == peer ? saved : nil
        }
        guard let index = history.firstIndex(of: binding) else { return nil }

        // Presence and pinned server UUIDs are independent. A peer ID, name
        // or IP address must never substitute for either UUID.
        var tokens = [UUID: Int32]()
        func token(_ uuid: UUID?) -> Int32 {
            guard let uuid, uuid.uuidString != "00000000-0000-0000-0000-000000000000" else { return 0 }
            if let value = tokens[uuid] { return value }
            let value = Int32(tokens.count + 1)
            tokens[uuid] = value
            return value
        }
        let visible = Dictionary(grouping: devices) { $0.hostUuid.lowercased() }
        let items = history.map { entry in
            let rows = visible[entry.hostUUID.lowercased()] ?? []
            return aurora_presence_candidate(identity: token(entry.presenceUUID),
                host: token(UUID(uuidString: entry.hostUUID)), mesh: false,
                live: rows.contains(where: \.online), stream: rows.contains(where: \.canStream))
        }
        var indices = [Int32](repeating: 0, count: items.count)
        let count = aurora_presence_forget(items, items.count, index, &indices)
        guard count > 0 else { return nil }
        var peers = Set<String>()
        var removed = Set<String>()
        for i in indices.prefix(count) {
            let entry = history[Int(i)]
            peers.insert(entry.peerID)
            inventory.known[entry.peerID]?.name = nil
            inventory.known[entry.peerID]?.presenceUUID = nil
            let rows = visible[entry.hostUUID.lowercased()] ?? []
            removed.formUnion(rows.map(\.id))
        }
        inventory.direct = inventory.direct.filter { !peers.contains($0.value) }
        guard inventory.save(profile, defaults: defaults) else { return nil }
        return removed
    }
}
