// SPDX-License-Identifier: GPL-3.0-only
import Foundation

// An explicit gesture, not a restorable SessionSafetyAction. No retries,
// no preference writes and no fallback to a keyboard packet.
struct WindowsSecurityRequest: Sendable {
    let binding: SessionSafetyBinding
    let current: @MainActor @Sendable () -> Bool
    let method = "POST"
    let path = "aurora-session-safety"
    let body: Data? = nil
    var query: String { "session=\(binding.id)&action=sas" }

    static func matches(vk: Int, modifiers: Int, sticky: Int) -> Bool {
        vk == 0x2e && (modifiers | sticky) == 0x06
    }

    static func acceptsContentType(_ header: String?) -> Bool {
        guard let header else { return false }
        let mime = header.split(separator: ";", maxSplits: 1, omittingEmptySubsequences: false)[0]
        return mime.trimmingCharacters(in: .whitespaces).lowercased() == "text/plain"
    }

    static func eligible(_ session: ActiveStreamSession, epoch: UUID, hardware: Bool) -> Bool {
        session.device.isWindowsHost && session.displayEpoch == epoch && session.playbackActive &&
            !session.watchOnly && !session.switchingDisplay && session.pendingResolution == nil &&
            session.pendingFps == nil && session.connectionPhase == nil &&
            (hardware || session.extendedKeyboardVisible)
    }

    enum Reply: Equatable, Sendable {
        case requested, policyDisabled, denied, unavailable, unsupported, failed, unconfirmed

        static func parse(status: Int, body: Data) -> Self {
            switch status {
            case 401, 403: return .denied
            case 404, 405, 501: return .unsupported
            case 409, 429, 503: return .unavailable
            case 400: return .failed
            case 200:
                if body == Data("requested".utf8) { return .requested }
                if body == Data("policy-disabled".utf8) { return .policyDisabled }
                if body == Data("unsupported".utf8) { return .unsupported }
                if body == Data("rejected".utf8) { return .denied }
                if body == Data("unavailable".utf8) || body == Data("pending".utf8) { return .unavailable }
                if body == Data("failed".utf8) { return .failed }
                return .unconfirmed
            default: return .unconfirmed
            }
        }

        var message: String? {
            switch self {
            case .requested: return nil
            case .policyDisabled: return "被控电脑的系统策略未允许发送 Ctrl+Alt+Del。"
            case .denied: return "被控端拒绝了 Windows 安全请求"
            case .unavailable: return "当前会话暂时无法请求 Windows 安全界面"
            case .unsupported: return "被控端不支持请求 Windows 安全界面"
            case .failed: return "被控端未能处理 Windows 安全请求"
            case .unconfirmed: return "未能确认 Windows 安全请求是否已提交"
            }
        }
    }
}
