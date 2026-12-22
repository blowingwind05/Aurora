// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import AuroraCoreC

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

    func moving(to address: String) -> Self? {
        Self(account: scope.account, device: scope.device, app: scope.app, host: address,
             port: port, fingerprint: scope.fingerprint, continuing: self)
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
    case lock, mute, restore

    var option: Int32 {
        switch self {
        case .lock: return Int32(AURORA_SAFETY_LOCK)
        case .mute: return Int32(AURORA_SAFETY_MUTE)
        case .restore: return Int32(AURORA_SAFETY_RESTORE)
        }
    }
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
        case let .set(setting, enabled): return Self.command(setting.option, enabled ? 1 : 0)
        case let .gain(value): return Self.command(Int32(AURORA_SAFETY_GAIN), value)
        }
    }

    private static func command(_ option: Int32, _ target: Int) -> String? {
        guard let value = Int32(exactly: target) else { return nil }
        var buffer = [CChar](repeating: 0, count: 16)
        return buffer.withUnsafeMutableBufferPointer { bytes in
            guard let name = aurora_safety_action(option, value, bytes.baseAddress) else { return nil }
            return String(cString: name)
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

    var native: aurora_safety_state_t {
        aurora_safety_state_t(muted: muted, restore_audio: restoreAudio, lock_on_end: lockOnEnd,
                              mute_available: muteAvailable, keep_muted_available: keepMutedAvailable,
                              lock_available: lockAvailable, starting: false)
    }

    func view(_ setting: SessionSafetySetting, target: Bool = false) -> aurora_safety_view_t {
        var state = native
        return aurora_safety_view(&state, -1, setting.option, target ? 1 : 0, false)
    }

    func supports(_ setting: SessionSafetySetting) -> Bool { view(setting).available }
    subscript(_ setting: SessionSafetySetting) -> Bool { view(setting).value == 1 }
}

enum SessionSafetyReply: Equatable, Sendable {
    case ok(SessionSafetySnapshot), gain(Int)
    case starting, pending, unavailable, rejected, failed, unsupported, invalid, noResponse

    static func parse(_ data: Data) -> Self {
        guard !data.isEmpty, data.count <= 32 else { return .invalid }
        return data.withUnsafeBytes { (bytes: UnsafeRawBufferPointer) -> Self in
            let raw = bytes.bindMemory(to: CChar.self).baseAddress
            var state = aurora_safety_state_t()
            var gain: Int32 = -1
            switch aurora_safety_response(raw, bytes.count, &state, &gain) {
            case Int32(AURORA_SAFE_OK): break
            case Int32(AURORA_SAFE_GAIN): return .gain(Int(gain))
            case Int32(AURORA_SAFE_STARTING): return .starting
            case Int32(AURORA_SAFE_PENDING): return .pending
            case Int32(AURORA_SAFE_UNAVAILABLE): return .unavailable
            case Int32(AURORA_SAFE_REJECTED): return .rejected
            case Int32(AURORA_SAFE_FAILED): return .failed
            case Int32(AURORA_SAFE_UNSUPPORTED): return .unsupported
            default: return .invalid
            }
            return .ok(SessionSafetySnapshot(
                muted: state.muted, restoreAudio: state.restore_audio, lockOnEnd: state.lock_on_end,
                muteAvailable: state.mute_available, keepMutedAvailable: state.keep_muted_available,
                lockAvailable: state.lock_available
            ))
        }
    }
}

extension SessionSafetyReply {
    func decision(_ step: inout aurora_safety_step_t) -> aurora_safety_decision_t {
        var state = aurora_safety_state_t()
        var gain: Int32 = -1
        switch self {
        case let .ok(snapshot): step.reply = Int32(AURORA_SAFE_OK); state = snapshot.native
        case let .gain(value): step.reply = Int32(AURORA_SAFE_GAIN); gain = Int32(clamping: value)
        case .pending: step.reply = Int32(AURORA_SAFE_PENDING)
        case .starting: step.reply = Int32(AURORA_SAFE_STARTING)
        case .unavailable: step.reply = Int32(AURORA_SAFE_UNAVAILABLE)
        case .unsupported: step.reply = Int32(AURORA_SAFE_UNSUPPORTED)
        case .failed: step.reply = Int32(AURORA_SAFE_FAILED)
        case .rejected: step.reply = Int32(AURORA_SAFE_REJECTED)
        case .noResponse: step.reply = Int32(AURORA_SAFE_MISSING)
        case .invalid: step.reply = Int32(AURORA_SAFE_INVALID)
        }
        return aurora_safety_decide(step, &state, gain)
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

    var desired: [SessionSafetySetting: Bool] = [:]
    var desiredGain: Int?
    func selection(_ setting: SessionSafetySetting) -> Bool {
        desired[setting] ?? snapshot?[setting] ?? false
    }

    func canChange(_ setting: SessionSafetySetting) -> Bool {
        (phase == .ready || phase == .changing) && snapshot?.supports(setting) == true
    }

    func gainView(_ target: Int) -> aurora_safety_view_t {
        aurora_safety_view(nil, Int32(clamping: gain ?? -1), Int32(AURORA_SAFETY_GAIN),
                           Int32(clamping: target), false)
    }

    var canChangeGain: Bool {
        (phase == .ready || phase == .changing) &&
            (gainPhase == .ready || gainPhase == .changing) && gainView(-1).available
    }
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
