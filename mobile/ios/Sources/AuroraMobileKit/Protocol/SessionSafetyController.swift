// SPDX-License-Identifier: GPL-3.0-only
import Foundation
import AuroraCoreC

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
    private var securityRequest: Task<Void, Never>?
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
        cancelWindowsSecurity()
        state.desired.removeAll()
        state.desiredGain = nil
        safetyTask?.cancel()
        gainTask?.cancel()
    }

    func cancelWindowsSecurity() { securityRequest?.cancel() }

    // Keep one in-flight gesture. Overlapping presses must never schedule
    // another operation for when the first response arrives.
    @discardableResult
    func requestWindowsSecurity(focused: @escaping @MainActor @Sendable () -> Bool,
                                sendOnce: @escaping @MainActor (WindowsSecurityRequest) async -> WindowsSecurityRequest.Reply)
        -> Task<Void, Never>? {
        guard active, focused(), SessionSafetyBinding.validID(binding.id) else {
            if !revoked { report("当前会话无法请求 Windows 安全界面") }
            return nil
        }
        guard securityRequest == nil else {
            report("Windows 安全请求正在处理中")
            return nil
        }
        let request = WindowsSecurityRequest(binding: binding, current: { [weak self] in
            self?.active == true && focused()
        })
        let task = Task { @MainActor [weak self] in
            defer { self?.securityRequest = nil }
            guard request.current() else { return }
            let reply = await sendOnce(request)
            guard request.current(), let message = reply.message else { return }
            self?.report(message)
        }
        securityRequest = task
        return task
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
            let (reply, _) = await exchange(.status)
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
                          state.snapshot?.view(setting, target: target).change == true else { continue }
                    state.desired[setting] = target
                }
                if !state.desired.isEmpty {
                    state.phase = .changing
                    publish(state)
                    await drainSwitches(restoring: true)
                    guard active, state.phase == .changing else { return }
                }
            }
            state.phase = .ready
            publish(state)
            if state.gainPhase == .inactive || state.gainPhase == .unconfirmed { startGain() }
        }
    }

    func set(_ setting: SessionSafetySetting, enabled: Bool) {
        guard active, state.canChange(setting), state.selection(setting) != enabled else { return }
        let running = state.phase == .changing
        state.desired[setting] = enabled
        state.phase = .changing
        publish(state)
        guard !running else { return }
        safetyTask = Task {
            await drainSwitches(restoring: false)
            guard active, state.phase == .changing else { return }
            state.phase = .ready
            publish(state)
        }
    }

    private func drainSwitches(restoring: Bool) async {
        while active, state.phase == .changing,
              let key = SessionSafetySetting.allCases.first(where: { state.desired[$0] != nil }),
              let target = state.desired[key] {
            if state.canChange(key), state.snapshot?[key] != target {
                let saved = restoring && preferences.switches[key.rawValue] == target
                await write(key, target: target, restoring: saved)
                guard active else { return }
            }
            if state.desired[key] == target { state.desired[key] = nil }
            publish(state)
        }
    }

    func setGain(_ value: Int) {
        guard active, state.canChangeGain, (state.desiredGain ?? state.gain) != value,
              state.gainView(value).change || value == state.gain else { return }
        let running = state.gainPhase == .changing
        state.desiredGain = value
        state.gainPhase = .changing
        publish(state)
        guard !running else { return }
        gainTask = Task { await drainGain(restoring: false) }
    }

    private func drainGain(restoring: Bool) async {
        while active, state.canChangeGain, let target = state.desiredGain, target != state.gain {
            await writeGain(target, restoring: restoring && preferences.gain == target)
            guard active else { return }
            if state.desiredGain == target { break }
            publish(state)
        }
        guard active else { return }
        state.desiredGain = nil
        if state.gainPhase == .changing { state.gainPhase = .ready }
        publish(state)
    }

    private func startGain() {
        state.gainPhase = .checking
        publish(state)
        gainTask = Task {
            let (reply, _) = await exchange(.gainStatus)
            guard active else { return }
            guard case let .gain(value) = reply else {
                unconfirmed(reply, gain: true)
                return
            }
            state.gain = value
            if restoreGain, let target = preferences.gain, state.gainView(target).change,
               state.snapshot != nil {
                restoreGain = false
                state.desiredGain = target
                state.gainPhase = .changing
                publish(state)
                await drainGain(restoring: true)
                return
            }
            restoreGain = false
            state.gainPhase = .ready
            publish(state)
        }
    }

    private func write(_ setting: SessionSafetySetting, target: Bool, restoring: Bool) async {
        guard active else { return }
        let (reply, matched) = await exchange(.set(setting, target))
        guard active else { return }
        guard case let .ok(snapshot) = reply else {
            if reply == .unsupported || reply == .rejected {
                unconfirmed(reply, gain: false)
            }
            report("安全设置未生效")
            return
        }
        state.snapshot = snapshot
        guard matched else {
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
        let (reply, matched) = await exchange(.gain(target))
        guard active else { return }
        guard case let .gain(value) = reply else {
            if reply == .unsupported || reply == .rejected {
                unconfirmed(reply, gain: true)
            }
            report("采集音量调整失败")
            return
        }
        state.gain = value
        if !matched {
            report("被控端未应用所选采集音量")
        } else if !restoring {
            preferences.gain = value
            persist(preferences)
        }
    }

    private func unconfirmed(_ reply: SessionSafetyReply, gain: Bool) {
        let phase: SessionSafetyState.Phase = reply == .unsupported ? .unsupported : .unconfirmed
        if gain {
            state.gainPhase = phase
            state.desiredGain = nil
        } else {
            state.phase = phase
            state.desired.removeAll()
        }
        publish(state)
    }

    /// The shared policy chooses whether to verify. Only a status read can follow a write.
    private func exchange(_ action: SessionSafetyAction) async -> (SessionSafetyReply, Bool) {
        var step = aurora_safety_step_t()
        step.policy = Int32(AURORA_SAFE_IOS)
        step.phase = Int32(AURORA_SAFE_READ)
        step.target = -1
        switch action {
        case .status: step.option = Int32(AURORA_SAFETY_STATUS)
        case .gainStatus: step.option = Int32(AURORA_SAFETY_GAIN)
        case let .set(setting, enabled):
            step.phase = Int32(AURORA_SAFE_WRITE)
            step.option = setting.option
            step.target = enabled ? 1 : 0
        case let .gain(value):
            step.phase = Int32(AURORA_SAFE_WRITE)
            step.option = Int32(AURORA_SAFETY_GAIN)
            step.target = Int32(clamping: value)
        case .finish: return (.invalid, false)
        }
        var request = action
        while active {
            let reply = await send(request)
            guard active else { return (.noResponse, false) }
            let next = reply.decision(&step)
            guard next.delay_ms > 0 else {
                return (next.exhausted ? .unavailable : reply, next.matched)
            }
            if step.phase == Int32(AURORA_SAFE_WRITE) {
                step.original = step.reply
                step.phase = Int32(AURORA_SAFE_VERIFY)
                request = step.option == Int32(AURORA_SAFETY_GAIN) ? .gainStatus : .status
            }
            step.attempt += 1
            step.missing = next.missing
            step.previous_unsupported = next.previous_unsupported
            do { try await delay(UInt64(next.delay_ms) * 1_000_000) }
            catch { return (.noResponse, false) }
        }
        return (.noResponse, false)
    }
}
