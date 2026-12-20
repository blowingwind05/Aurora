// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import Foundation

@MainActor
final class AuroraUnlockController {
    struct Target {
        let key: AuroraUnlockSecretKey
        let remoteWindows: Bool
        let current: @MainActor () -> Bool
        let queryLockState: @MainActor () async -> AuroraAgentLockState?
        let sendKey: @MainActor (Int32, Bool) -> Bool
        let sendUtf8Text: @MainActor (String) -> Bool
    }

    typealias Delay = @MainActor (Int32) async throws -> Void

    private let state: OpaquePointer
    private let secrets: AuroraUnlockSecretStoring
    private let delay: Delay
    private let publish: @MainActor (Bool, String?) -> Void
    private let lockChanged: @MainActor (AuroraAgentLockState?) -> Void
    private var target: Target?
    private var autoStarted = false
    private var generation = UUID()
    private var actionTask: Task<Void, Never>?
    private var deadlineTask: Task<Void, Never>?
    private var statusTask: Task<Void, Never>?
    private(set) var status: String?
    var isBusy: Bool { aurora_unlock_is_busy(state) }

    init(secrets: AuroraUnlockSecretStoring,
         config: aurora_unlock_config_t = .init(verify_delay_ms: Int32(AU_DEFAULT_VERIFY_DELAY_MS),
             focus_poll_ms: Int32(AU_DEFAULT_FOCUS_POLL_MS), max_focus_polls: Int32(AU_DEFAULT_MAX_FOCUS_POLLS),
             remote_is_windows: false),
         delay: @escaping Delay = { try await Task.sleep(for: .milliseconds(Int64($0))) },
         publish: @escaping @MainActor (Bool, String?) -> Void = { _, _ in },
         lockChanged: @escaping @MainActor (AuroraAgentLockState?) -> Void = { _ in }) {
        state = aurora_unlock_create(config)!
        self.secrets = secrets
        self.delay = delay
        self.publish = publish
        self.lockChanged = lockChanged
    }

    deinit {
        actionTask?.cancel()
        deadlineTask?.cancel()
        statusTask?.cancel()
        aurora_unlock_destroy(state)
    }

    func resetSession() {
        _ = aurora_unlock_step(state, AU_EVT_RESET, .init())
        autoStarted = false
        invalidateAttempt()
        showStatus(nil)
    }

    func playbackLost() {
        advance(AU_EVT_PLAYBACK_LOST)
        // Playback may disappear during a delayed text/Enter or verification phase.
        if isBusy { advance(AU_EVT_DISABLED) }
        invalidateAttempt()
        showStatus(nil)
    }

    func disable() {
        if isBusy { advance(AU_EVT_DISABLED) }
    }

    func startAuto(_ target: Target) {
        guard !autoStarted, aurora_unlock_is_idle(state) else { return }
        if start(AU_EVT_START_AUTO, target) { autoStarted = true }
    }

    func startManual(_ target: Target) {
        _ = start(AU_EVT_START_MANUAL, target)
    }

    @discardableResult
    private func start(_ event: aurora_unlock_event_t, _ target: Target) -> Bool {
        guard !isBusy, target.current() else { return false }
        do {
            guard try secrets.hasPassword(for: target.key) else { return false }
        } catch {
            showStatus(error.localizedDescription)
            return false
        }
        invalidateAttempt()
        self.target = target
        aurora_unlock_set_remote_windows(state, target.remoteWindows)
        showStatus(nil)
        advance(event)
        return isBusy
    }

    private func invalidateAttempt() {
        generation = UUID()
        actionTask?.cancel()
        actionTask = nil
        deadlineTask?.cancel()
        deadlineTask = nil
        target = nil
    }

    private func active(_ id: UUID) -> Bool {
        guard !Task.isCancelled, generation == id, isBusy else { return false }
        guard target?.current() == true else {
            playbackLost()
            return false
        }
        return true
    }

    private func advance(_ event: aurora_unlock_event_t, _ sample: aurora_unlock_sample_t = .init()) {
        let result = aurora_unlock_step(state, event, sample)
        if result.finished {
            invalidateAttempt()
            showStatus(Self.message(result.status))
            return
        }
        publish(isBusy, status)
        guard let target else { return }
        let id = generation
        switch result.action {
        case AU_ACT_QUERY_LOCK:
            actionTask?.cancel()
            actionTask = Task { [weak self] in
                guard let self, self.active(id) else { return }
                let lock = await target.queryLockState()
                guard self.active(id) else { return }
                self.lockChanged(lock)
                self.advance(AU_EVT_LOCK_REPLY, .init(locked: lock?.rawLocked ?? false,
                    supported: lock?.supported ?? false, focus_supported: lock?.focusSupported ?? false,
                    password_focused: lock?.passwordFocused ?? false,
                    session_state_known: lock?.sessionStateKnown ?? false, query_failed: lock == nil,
                    delivered: false))
            }
        case AU_ACT_SEND_WAKE:
            scheduleDeadline(result.deadline_ms)
            actionTask?.cancel()
            actionTask = Task { [weak self] in
                guard let self, self.active(id) else { return }
                let delivered = self.tap(Int32(AU_WAKE_SPACE_VK), target)
                self.advance(AU_EVT_WAKE_SENT, Self.receipt(delivered))
                if delivered {
                    self.deadlineTask?.cancel()
                    self.advance(AU_EVT_WAKE_ACK, Self.receipt(true))
                }
            }
        case AU_ACT_SEND_SECRET:
            deadlineTask?.cancel()
            deadlineTask = nil
            actionTask?.cancel()
            actionTask = Task { [weak self] in
                guard let self, self.active(id) else { return }
                guard let password = try? self.secrets.loadPassword(for: target.key),
                      validUnlockPassword(password) else {
                    self.advance(AU_EVT_SECRET_SENT, Self.receipt(false))
                    return
                }
                let delivered = await self.sendSecret(password, mode: result.mode, target: target, id: id)
                guard self.active(id) else { return }
                self.advance(AU_EVT_SECRET_SENT, Self.receipt(true))
                self.advance(AU_EVT_INPUT_ACK, Self.receipt(delivered))
            }
        case AU_ACT_WAIT_TIMER:
            if result.deadline_ms > 0 { scheduleDeadline(result.deadline_ms) }
            actionTask?.cancel()
            actionTask = Task { [weak self] in
                guard let self else { return }
                do { try await self.delay(result.delay_ms) } catch { return }
                guard self.active(id) else { return }
                self.advance(AU_EVT_TIMER)
            }
        default: break
        }
    }

    private func scheduleDeadline(_ milliseconds: Int32) {
        deadlineTask?.cancel()
        let id = generation
        deadlineTask = Task { [weak self] in
            do { try await Task.sleep(for: .milliseconds(Int64(milliseconds))) } catch { return }
            guard let self, self.active(id) else { return }
            var expired = aurora_unlock_sample_t()
            expired.query_failed = true
            self.advance(AU_EVT_TIMER, expired)
        }
    }

    private static func receipt(_ delivered: Bool) -> aurora_unlock_sample_t {
        var sample = aurora_unlock_sample_t()
        sample.delivered = delivered
        return sample
    }

    private func tap(_ vk: Int32, _ target: Target) -> Bool {
        guard target.sendKey(vk, true) else { return false }
        return target.sendKey(vk, false)
    }

    private func sendSecret(_ password: String, mode: aurora_unlock_mode_t, target: Target, id: UUID) async -> Bool {
        do {
            switch mode {
            case AU_MODE_WINDOWS_FALLBACK:
                guard tap(Int32(AU_WAKE_SPACE_VK), target) else { return false }
                try await delay(Int32(AU_WIN_CLEAR_DELAY_MS))
                guard active(id), target.sendKey(Int32(AU_CTRL_LEFT_VK), true) else { return false }
                let selected = tap(Int32(AU_KEY_A_VK), target)
                let released = target.sendKey(Int32(AU_CTRL_LEFT_VK), false)
                guard selected, released, tap(Int32(AU_WAKE_BACKSPACE_VK), target) else { return false }
                try await delay(Int32(AU_WIN_TEXT_DELAY_MS))
            case AU_MODE_GENERIC:
                guard tap(Int32(AU_WAKE_BACKSPACE_VK), target) else { return false }
                try await delay(Int32(AU_GENERIC_TEXT_DELAY_MS))
            case AU_MODE_DIRECT: break
            default: return false
            }
            guard active(id), target.sendUtf8Text(password) else { return false }
            try await delay(Int32(AU_ENTER_DELAY_MS))
            guard active(id) else { return false }
            return tap(Int32(AU_ENTER_VK), target)
        } catch {
            return false
        }
    }

    private func showStatus(_ message: String?) {
        statusTask?.cancel()
        status = message
        publish(isBusy, status)
        guard message != nil else { return }
        statusTask = Task { [weak self] in
            do { try await Task.sleep(for: .milliseconds(4500)) } catch { return }
            guard let self, !Task.isCancelled else { return }
            self.status = nil
            self.publish(self.isBusy, nil)
        }
    }

    private static func message(_ status: aurora_unlock_status_t) -> String? {
        switch status {
        case AU_STATUS_UNLOCKED: return "远端桌面已解锁"
        case AU_STATUS_NO_FOCUS: return "未检测到锁屏密码框聚焦，请手动解锁"
        case AU_STATUS_UNSUPPORTED: return "无法确认远端锁屏状态，请手动解锁"
        case AU_STATUS_REJECTED: return "播放进程拒绝了自动解锁请求，密码未发送"
        case AU_STATUS_FAILED: return "自动解锁未成功，请手动输入密码"
        default: return nil
        }
    }
}
