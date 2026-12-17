// SPDX-License-Identifier: GPL-3.0-only
import Foundation

/// One controller per transport. Replacements keep the logical ID, never the old transport's tasks.
@MainActor
final class SessionSafetyController {
    typealias Send = @MainActor (SessionSafetyAction) async -> SessionSafetyReply
    typealias Delay = @MainActor (UInt64) async throws -> Void

    let binding: SessionSafetyBinding
    private(set) var state = SessionSafetyState()
    private var preferences: SessionSafetyPreferences
    private let persist: (SessionSafetyPreferences) -> Void
    private let current: () -> Bool
    private let publish: (SessionSafetyState) -> Void
    private let report: (String) -> Void
    private let send: Send
    private let delay: Delay
    private var safetyTask: Task<Void, Never>?
    private var gainTask: Task<Void, Never>?
    private var revoked = false
    private var restoreSwitches = true
    private var restoreGain = true

    init(binding: SessionSafetyBinding, preferences: SessionSafetyPreferences,
         current: @escaping () -> Bool, publish: @escaping (SessionSafetyState) -> Void,
         persist: @escaping (SessionSafetyPreferences) -> Void, report: @escaping (String) -> Void,
         send: @escaping Send, delay: @escaping Delay = { try await Task.sleep(nanoseconds: $0) }) {
        self.binding = binding
        self.preferences = preferences
        self.current = current
        self.publish = publish
        self.persist = persist
        self.report = report
        self.send = send
        self.delay = delay
    }

    private var active: Bool { !revoked && !Task.isCancelled && current() }

    func revoke() {
        revoked = true
        safetyTask?.cancel()
        gainTask?.cancel()
    }

    /// No speculative defaults and no polling task allowed to race a mutation on the same channel.
    func refresh() {
        guard active else { return }
        if state.phase == .ready {
            if state.gainPhase == .unconfirmed { startGain() }
            return
        }
        guard state.phase == .inactive || state.phase == .unconfirmed else { return }
        state.phase = .checking
        publish(state)
        safetyTask = Task {
            let reply = await read(.status)
            guard active else { return }
            guard case let .ok(snapshot) = reply else {
                unconfirmed(reply, gain: false)
                return
            }
            state.snapshot = snapshot
            if restoreSwitches {
                restoreSwitches = false
                for setting in SessionSafetySetting.allCases {
                    guard let target = preferences.switches[setting.rawValue],
                          let latest = state.snapshot, latest.supports(setting), latest[setting] != target else { continue }
                    await write(setting, target: target, restoring: true)
                    guard active, state.snapshot != nil else { return }
                }
            }
            state.phase = .ready
            publish(state)
            if state.gainPhase == .inactive || state.gainPhase == .unconfirmed { startGain() }
        }
    }

    func set(_ setting: SessionSafetySetting, enabled: Bool) {
        guard active, state.canChange(setting), state.snapshot?[setting] != enabled else { return }
        state.phase = .changing
        publish(state)
        safetyTask = Task {
            await write(setting, target: enabled, restoring: false)
            guard active, state.snapshot != nil else { return }
            state.phase = .ready
            publish(state)
        }
    }

    func setGain(_ value: Int) {
        guard active, state.canChangeGain, (0...100).contains(value), value != state.gain else { return }
        state.gainPhase = .changing
        publish(state)
        gainTask = Task { await writeGain(value, restoring: false) }
    }

    private func startGain() {
        state.gainPhase = .checking
        publish(state)
        gainTask = Task {
            let reply = await read(.gainStatus)
            guard active else { return }
            guard case let .gain(value) = reply else {
                unconfirmed(reply, gain: true)
                return
            }
            state.gain = value
            if restoreGain, let target = preferences.gain, (0...100).contains(target), target != value,
               state.snapshot != nil {
                restoreGain = false
                await writeGain(target, restoring: true)
                return
            }
            restoreGain = false
            state.gainPhase = .ready
            publish(state)
        }
    }

    private func write(_ setting: SessionSafetySetting, target: Bool, restoring: Bool) async {
        guard active else { return }
        let result = await send(.set(setting, target))
        guard active else { return }
        // A lost reply or pending mute might already have changed the PC. Read back, never replay the write.
        let reply: SessionSafetyReply
        if case .ok = result { reply = result }
        else { reply = await read(.status, afterWrite: true) }
        guard active else { return }
        guard case let .ok(snapshot) = reply else {
            unconfirmed(reply, gain: false)
            report("被控端未确认安全设置")
            return
        }
        state.snapshot = snapshot
        guard result.mayHaveApplied, snapshot[setting] == target else {
            report("被控端未应用这项安全设置")
            return
        }
        if !restoring {
            preferences.switches[setting.rawValue] = target
            persist(preferences)
        }
    }

    private func writeGain(_ target: Int, restoring: Bool) async {
        guard active else { return }
        let result = await send(.gain(target))
        guard active else { return }
        let reply: SessionSafetyReply
        if case .gain = result { reply = result }
        else { reply = await read(.gainStatus, afterWrite: true) }
        guard active else { return }
        guard case let .gain(value) = reply else {
            unconfirmed(reply, gain: true)
            report("被控端未确认采集音量")
            return
        }
        state.gain = value
        state.gainPhase = .ready
        if !result.mayHaveApplied || value != target {
            report("被控端未应用所选采集音量")
        } else if !restoring {
            preferences.gain = value
            persist(preferences)
        }
        publish(state)
    }

    private func unconfirmed(_ reply: SessionSafetyReply, gain: Bool) {
        let phase: SessionSafetyState.Phase = reply == .unsupported ? .unsupported : .unconfirmed
        if gain {
            state.gainPhase = phase
            state.gain = nil
        } else {
            state.phase = phase
            state.snapshot = nil
        }
        publish(state)
    }

    private func read(_ action: SessionSafetyAction, afterWrite: Bool = false) async -> SessionSafetyReply {
        var wait: UInt64 = 350_000_000
        var missing = 0
        var unsupported = false
        var attempt = 0
        while active {
            if attempt > 0 || afterWrite {
                do { try await delay(wait) } catch { return .noResponse }
                guard active else { return .noResponse }
                wait = min(4_000_000_000, wait * 2)
            }
            let reply = await send(action)
            attempt += 1
            switch reply {
            case .pending, .starting, .unavailable: break
            case .noResponse:
                missing += 1
                if missing >= 5 { return .noResponse }
            case .unsupported:
                if unsupported { return .unsupported }
            default: return reply
            }
            unsupported = reply == .unsupported
            if afterWrite && attempt >= 5 { return .unavailable }
        }
        return .noResponse
    }
}

private extension SessionSafetyReply {
    var mayHaveApplied: Bool {
        switch self {
        case .ok, .gain, .pending, .noResponse: return true
        default: return false
        }
    }
}
