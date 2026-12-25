// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import ImageIO

// Only presentation fields cross launches. No routes, bindings or capabilities.
struct HomeStartup {
    enum Phase {
        case checking, waiting, approval, discovering, ready, signedOut

        var message: String? {
            switch self {
            case .checking: return "正在读取 Tailscale 账户…"
            case .waiting: return "暂时无法连接，正在重试…"
            case .approval: return "正在等待 Tailscale 管理员批准"
            case .discovering: return "正在更新设备状态…"
            case .ready, .signedOut: return nil
            }
        }
    }

    struct Card: Codable, Equatable {
        let name: String
        let wallpaper: String
        let coverKey: String?
    }

    private struct Snapshot: Codable, Equatable {
        let scope: String
        let name: String
        let login: String
        let avatarURL: URL?
        var thumbnail: Data?
        var cards: [Card]
    }

    private let defaults: UserDefaults
    private static let key = "aurora.home.display.v1"
    private var snapshot: Snapshot?
    private(set) var avatar: CGImage?
    var phase = Phase.checking {
        didSet {
            if phase != .discovering && phase != .ready { liveLANKeys.removeAll() }
        }
    }
    // Transient keys only. A partial discovery must never replace the disk
    // snapshot or grant authority to a cached card.
    private(set) var liveLANKeys: [String: String] = [:]

    mutating func stageLAN(id: String, coverKey: String, for profile: AccountProfile) -> Bool {
        guard phase == .discovering || phase == .ready,
              snapshot?.scope == CompanionInventory.key(profile), liveLANKeys[id] == nil else { return false }
        liveLANKeys[id] = coverKey
        return true
    }

    mutating func removeLAN(_ ids: Set<String>) {
        for id in ids { liveLANKeys.removeValue(forKey: id) }
    }

    mutating func endLANScan() { liveLANKeys.removeAll() }

    mutating func removeCards(_ coverKeys: Set<String>, for profile: AccountProfile) {
        guard snapshot?.scope == CompanionInventory.key(profile) else { return }
        snapshot?.cards.removeAll { card in card.coverKey.map(coverKeys.contains) ?? false }
        save()
    }

    var remainingCards: [Card] {
        guard phase == .discovering, !liveLANKeys.isEmpty else { return cards }
        let live = Set(liveLANKeys.values)
        return cards.filter { card in card.coverKey.map { !live.contains($0) } ?? true }
    }
    var cards: [Card] { snapshot?.cards ?? [] }
    var refreshingCards: Bool { !cards.isEmpty && (phase == .checking || phase == .discovering) }
    var preview: AccountProfile? {
        guard let snapshot else { return nil }
        return AccountProfile(id: "", name: snapshot.name, login: snapshot.login, network: "", address: "")
    }

    init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
        if let data = defaults.data(forKey: Self.key),
           let saved = try? PropertyListDecoder().decode(Snapshot.self, from: data) {
            snapshot = saved
            if let png = saved.thumbnail, let source = CGImageSourceCreateWithData(png as CFData, nil) {
                avatar = CGImageSourceCreateImageAtIndex(source, 0, nil)
            }
        }
    }

    mutating func clear(_ next: Phase) {
        endLANScan()
        snapshot = nil
        avatar = nil
        defaults.removeObject(forKey: Self.key)
        phase = next
    }

    mutating func observe(_ state: MobileTailnetState, profile: AccountProfile?, discover: Bool) {
        if let profile, let snapshot, snapshot.scope != CompanionInventory.key(profile) { clear(.checking) }
        switch state {
        case .needsLogin: clear(.signedOut)
        case .needsApproval: clear(.approval)
        case .connected:
            guard let profile, !profile.id.isEmpty else { phase = .waiting; return }
            let url = AccountAvatar.source(profile.avatarUrl)
            if url != snapshot?.avatarURL { avatar = nil }
            let next = Snapshot(scope: CompanionInventory.key(profile), name: profile.name, login: profile.login,
                                avatarURL: url, thumbnail: avatar == nil ? nil : snapshot?.thumbnail, cards: cards)
            if next != snapshot { snapshot = next; save() }
            if discover { phase = .discovering }
        case .starting: phase = .checking
        case .stopped where phase == .signedOut: break
        default: phase = .waiting
        }
    }

    mutating func finish(_ devices: [AuroraDevice], for profile: AccountProfile, warming: Bool,
                         coverKeys: [String: String] = [:]) {
        guard phase == .discovering || phase == .ready,
              snapshot?.scope == CompanionInventory.key(profile) else { return }
        endLANScan()
        if phase == .discovering && devices.isEmpty && warming { return }
        let rows = devices.map { Card(name: $0.name, wallpaper: $0.wallpaperId, coverKey: coverKeys[$0.id]) }
        if rows != cards { snapshot?.cards = rows; save() }
        phase = .ready
    }

    mutating func remember(_ image: CGImage, url: URL, for profile: AccountProfile) {
        guard snapshot?.scope == CompanionInventory.key(profile), snapshot?.avatarURL == url else { return }
        let bytes = NSMutableData()
        guard let target = CGImageDestinationCreateWithData(bytes as CFMutableData, "public.png" as CFString, 1, nil) else { return }
        CGImageDestinationAddImage(target, image, nil)
        guard CGImageDestinationFinalize(target), bytes.length <= 320 * 1024 else { return }
        avatar = image
        if snapshot?.thumbnail != (bytes as Data) { snapshot?.thumbnail = bytes as Data; save() }
    }

    private func save() {
        if let snapshot, let data = try? PropertyListEncoder().encode(snapshot) {
            defaults.set(data, forKey: Self.key)
        }
    }
}
