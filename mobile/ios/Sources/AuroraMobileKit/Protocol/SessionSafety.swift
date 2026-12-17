// SPDX-License-Identifier: GPL-3.0-only
import Foundation

/// The owner is the paired HTTPS client. The random ID selects just one logical playback for it.
struct SessionSafetyBinding: Equatable, Sendable {
    struct Scope: Equatable, Sendable {
        let account: String?
        let device: String
        let fingerprint: String
        let app: Int

        var preferenceKey: String {
            // Avoid collisions across accounts and hosts, including IDs with embedded separators.
            let parts = [account.map { "account:" + $0 } ?? "direct", device, fingerprint]
            return "aurora.sessionSafety." + parts.map { Data($0.utf8).base64EncodedString() }.joined(separator: ".")
        }
    }

    let scope: Scope
    let host: String
    let port: Int
    let id: String

    init?(account: String?, device: String, app: Int, host: String?, port: Int = 48984,
          fingerprint: String?, continuing: SessionSafetyBinding? = nil) {
        guard let host, AuroraTLSRoute.literal(host) != nil, !device.isEmpty, (1...65535).contains(port),
              let fingerprint, let pin = AuroraHostPin(fingerprint) else { return nil }
        let scope = Scope(account: account, device: device, fingerprint: pin.hex, app: app)
        self.scope = scope
        self.host = host
        self.port = port
        if let continuing, continuing.scope == scope {
            id = continuing.id
        } else {
            id = UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased()
        }
    }

    private static func hex(_ byte: UInt8) -> Bool {
        (48...57).contains(byte) || (97...102).contains(byte)
    }

    static func validID(_ id: String) -> Bool {
        id.utf8.count == 32 && id.utf8.allSatisfy(hex)
    }

    func query(_ action: SessionSafetyAction) -> String? {
        guard let name = action.wireName, Self.validID(id) else { return nil }
        return "session=\(id)&action=\(name)"
    }

    func request(_ action: SessionSafetyAction) async -> SessionSafetyReply {
        guard let query = query(action) else { return .invalid }
        let data = await AuroraProtocolService.sendPinnedControl(
            host: host, httpsPort: port, certSha256Hex: scope.fingerprint,
            path: "aurora-session-safety", query: query, method: "POST",
            body: nil, timeoutSeconds: action == .finish ? 2 : 4, includeUniqueId: false
        )
        // The shared transport can also return nil for pin failure, timeout or a legacy 404.
        guard let data else { return .noResponse }
        return SessionSafetyReply.parse(data)
    }
}

enum SessionSafetySetting: String, CaseIterable, Sendable {
    case mute, restore, lock
}

enum SessionSafetyAction: Equatable, Sendable {
    case status, gainStatus, finish
    case set(SessionSafetySetting, Bool)
    case gain(Int)

    var wireName: String? {
        switch self {
        case .status: return "status"
        case .gainStatus: return "gain-status"
        case .finish: return "finish"
        case let .set(setting, enabled): return setting.rawValue + (enabled ? "-on" : "-off")
        case let .gain(value): return (0...100).contains(value) ? "gain-\(value)" : nil
        }
    }
}

struct SessionSafetySnapshot: Equatable, Sendable {
    let muted: Bool
    let restoreAudio: Bool
    let lockOnEnd: Bool
    let muteAvailable: Bool
    let keepMutedAvailable: Bool
    let lockAvailable: Bool

    func supports(_ setting: SessionSafetySetting) -> Bool {
        switch setting {
        case .mute: return muteAvailable
        case .restore: return keepMutedAvailable
        case .lock: return lockAvailable
        }
    }

    subscript(_ setting: SessionSafetySetting) -> Bool {
        switch setting {
        case .mute: return muted
        case .restore: return restoreAudio
        case .lock: return lockOnEnd
        }
    }
}

enum SessionSafetyReply: Equatable, Sendable {
    case ok(SessionSafetySnapshot), gain(Int)
    case starting, pending, unavailable, rejected, failed, unsupported, invalid, noResponse

    static func parse(_ data: Data) -> Self {
        guard !data.isEmpty, data.count <= 32, let text = String(data: data, encoding: .ascii) else {
            return .invalid
        }
        switch text {
        case "pending": return .pending
        case "unavailable": return .unavailable
        case "rejected": return .rejected
        case "failed": return .failed
        case "unsupported": return .unsupported
        default: break
        }
        let parts = text.split(separator: " ", omittingEmptySubsequences: false)
        if parts.count == 2, parts[0] == "gain", let value = Int(parts[1]),
           (0...100).contains(value), String(value) == parts[1] {
            return .gain(value)
        }
        guard parts.count == 7, parts[0] == "ok" || parts[0] == "starting",
              parts.dropFirst().allSatisfy({ $0 == "0" || $0 == "1" }) else { return .invalid }
        guard parts[0] == "ok" else { return .starting }
        return .ok(SessionSafetySnapshot(
            muted: parts[1] == "1", restoreAudio: parts[2] == "1", lockOnEnd: parts[3] == "1",
            muteAvailable: parts[4] == "1", keepMutedAvailable: parts[5] == "1", lockAvailable: parts[6] == "1"
        ))
    }
}

struct SessionSafetyState: Equatable, Sendable {
    enum Phase: Equatable, Sendable {
        case inactive, checking, ready, changing, unconfirmed, unsupported
    }

    var phase: Phase = .inactive
    var snapshot: SessionSafetySnapshot?
    var gainPhase: Phase = .inactive
    var gain: Int?

    func canChange(_ setting: SessionSafetySetting) -> Bool {
        phase == .ready && snapshot?.supports(setting) == true
    }

    var canChangeGain: Bool { phase == .ready && gainPhase == .ready && gain != nil }
}

struct SessionSafetyPreferences: Codable, Equatable, Sendable {
    var switches: [String: Bool] = [:]
    var gain: Int?

    init() {}

    static func load(for binding: SessionSafetyBinding, defaults: UserDefaults = .standard) -> Self {
        guard let data = defaults.data(forKey: binding.scope.preferenceKey),
              let saved = try? JSONDecoder().decode(Self.self, from: data) else { return Self() }
        return saved
    }

    func save(for binding: SessionSafetyBinding, defaults: UserDefaults = .standard) {
        if let data = try? JSONEncoder().encode(self) {
            defaults.set(data, forKey: binding.scope.preferenceKey)
        }
    }
}
