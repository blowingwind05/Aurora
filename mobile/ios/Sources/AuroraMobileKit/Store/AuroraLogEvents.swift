// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import Foundation

extension AuroraMobileLog.Field {
    static func route(_ host: String) -> Self {
        switch MobileAddressKind(host) {
        case .lan: return .init("route", "lan")
        case .tailnetNode: return .init("route", "tailscale")
        case .publicIPv6: return .init("route", "public_ipv6")
        default: return .init("route", "unknown")
        }
    }

    static func power(_ action: PowerActionKind) -> Self {
        switch action {
        case .lock: return .init("action", "lock")
        case .restart: return .init("action", "restart")
        case .shutdown: return .init("action", "shutdown")
        }
    }

    static func display(_ command: DisplayInventory.Command) -> Self {
        switch command {
        case .list: return .init("action", "list")
        case .create: return .init("action", "create")
        case .remove: return .init("action", "remove")
        case .select: return .init("action", "select")
        case .cadence: return .init("action", "fps")
        case .configure(let plan): return .init("action", plan.chroma == nil ? "resize" : "chroma")
        }
    }
}

// Translate protocol replies at the boundary. Do not interpolate messages,
// stage names, status strings, request parameters or error descriptions.
extension AuroraMobileLog {
    func accountPoll(_ state: MobileTailnetState, hasProfile: Bool, offline: Bool, elapsed: Int64 = -1) {
        if offline {
            poll(.account, .failed("offline"), .init("stage", "network"), .init("elapsed_ms", elapsed))
            return
        }
        switch state {
        case .connected:
            poll(.account, hasProfile ? .ok : .failed("missing_profile"), .init("state", "connected"), .init("elapsed_ms", elapsed))
        case .needsLogin: poll(.account, .ok, .init("state", "signed_out"), .init("elapsed_ms", elapsed))
        case .needsApproval: poll(.account, .pending, .init("state", "approval"), .init("elapsed_ms", elapsed))
        case .starting: poll(.account, .pending, .init("state", "starting"), .init("elapsed_ms", elapsed))
        case .stopped: poll(.account, .ok, .init("state", "stopped"), .init("elapsed_ms", elapsed))
        case .unknown: poll(.account, .failed("unknown_state"), .init("stage", "account_status"), .init("elapsed_ms", elapsed))
        }
    }

    func updateCheck(_ message: String, source: AuroraUpdateChecker.FeedSource? = nil, elapsedMs: Int64 = 0) {
        let origin: StaticString
        switch source {
        case .github: origin = "github"
        case .cnb: origin = "cnb"
        case nil: origin = "none"
        }
        let feed = Field("source", origin)
        let elapsed = Field("elapsed_ms", elapsedMs)
        switch message {
        case AuroraUpdateChecker.upToDate: record("update.check", .ok, .init("state", "current"), feed, elapsed)
        case AuroraUpdateChecker.timeoutError: record("update.check", .failed("timeout"), feed, elapsed)
        case AuroraUpdateChecker.networkError: record("update.check", .failed("network"), feed, elapsed)
        case AuroraUpdateChecker.notFoundRelease: record("update.check", .failed("http_status"), .init("code", 404), feed, elapsed)
        default:
            if message.hasPrefix("发现新版本 ") || message.hasPrefix("当前版本高于已发布的正式版本 ") {
                record("update.check", .ok, .init("state", message.hasPrefix("发现") ? "available" : "ahead"), feed, elapsed)
            } else if message.hasPrefix("无法检查更新。更新源返回 HTTP "),
                      let code = Int(message.dropLast().suffix(3)), (100...599).contains(code) {
                record("update.check", .failed("http_status"), .init("code", code), feed, elapsed)
            } else {
                record("update.check", .failed("invalid_release"), feed, elapsed)
            }
        }
    }

    func controlFailure(endpoint: String, httpStatus: Int? = nil, error: URLError? = nil) {
        let stage: StaticString
        switch endpoint {
        case "launch": stage = "launch"
        case "resume": stage = "resume"
        case "serverinfo": stage = "probe"
        case "aurora-session-displays", "aurora-session-displays-v2": stage = "displays"
        case "aurora-session-safety": stage = "safety"
        case "aurora-video-bitrate-v2": stage = "bitrate"
        case "aurora-session-privacy", "aurora-privacy-appearance": stage = "privacy"
        default: return
        }
        if let httpStatus {
            record("stream.http", .failed("http_status"), .init("stage", stage), .init("code", httpStatus))
        } else if let error, error.code != .cancelled {
            let reason: StaticString
            switch error.code {
            case .timedOut: reason = "timeout"
            case .notConnectedToInternet: reason = "offline"
            case .networkConnectionLost: reason = "connection_lost"
            case .cannotConnectToHost: reason = "unreachable"
            case .secureConnectionFailed: reason = "tls"
            default: reason = "transport"
            }
            record("stream.http", .failed(reason), .init("stage", stage), .init("code", error.code.rawValue))
        }
    }

    func grantFailure(_ error: Error) {
        let reason: StaticString
        switch error as? AuroraTailnetGrant.Failure {
        case .unavailable: reason = "unavailable"
        case .disconnected: reason = "disconnected"
        case .unverifiedPeer: reason = "unverified_peer"
        case .invalidFrame: reason = "invalid_frame"
        case .invalidProof: reason = "invalid_proof"
        case .trustMismatch: reason = "trust_mismatch"
        case .rejected: reason = "rejected"
        case .unsupported: reason = "unsupported"
        case .notPaired: reason = "not_paired"
        case nil: reason = "unknown"
        }
        poll(.grant, .failed(reason))
    }

    func pathPoll(_ sample: String?, elapsed: Int64) {
        guard elapsed >= 0, elapsed <= Int64(AURORA_PATH_REPLY_MS) else {
            poll(.path, .failed("stale"), .init("elapsed_ms", elapsed))
            return
        }
        switch sample {
        case "direct": poll(.path, .ok, .init("path", "p2p"), .init("elapsed_ms", elapsed))
        case "derp": poll(.path, .ok, .init("path", "derp"), .init("elapsed_ms", elapsed))
        case "peer-relay": poll(.path, .ok, .init("path", "peer_relay"), .init("elapsed_ms", elapsed))
        case "unknown": poll(.path, .ok, .init("path", "unknown"), .init("elapsed_ms", elapsed))
        case nil: poll(.path, .failed("no_reply"), .init("elapsed_ms", elapsed))
        default: poll(.path, .failed("invalid_reply"), .init("elapsed_ms", elapsed))
        }
    }

    func displayPoll(_ command: DisplayInventory.Command, _ reply: DisplayInventory?,
                     deadline: ContinuousClock.Instant?) {
        let outcome: Outcome
        if let deadline, ContinuousClock.now >= deadline {
            outcome = .failed("timeout")
        } else if let reply {
            switch reply.status {
            case "ok", "pending": outcome = reply.settled ? .ok : .pending
            case "busy": outcome = .failed("busy")
            case "not-ready": outcome = .failed("not_ready")
            case "mode-unavailable": outcome = .failed("mode_unavailable")
            case "switch-unavailable": outcome = .failed("switch_unavailable")
            case "incompatible-aspect": outcome = .failed("incompatible_aspect")
            case "unsupported": outcome = .failed("unsupported")
            case "invalid-request": outcome = .failed("invalid_request")
            default: outcome = .failed("unavailable")
            }
        } else {
            outcome = .failed("no_valid_reply")
        }
        poll(.displays, outcome, .display(command), .init("count", reply?.displays.count ?? 0))
    }

    func safetyReply(_ action: SessionSafetyAction, _ reply: SessionSafetyReply) {
        let outcome: Outcome
        switch reply {
        case .ok, .gain: outcome = .ok
        case .starting, .pending: outcome = .pending
        case .rejected: outcome = .failed("rejected")
        case .noResponse: outcome = .failed("no_reply")
        case .unsupported: outcome = .failed("unsupported")
        case .invalid: outcome = .failed("invalid_reply")
        case .unavailable: outcome = .failed("unavailable")
        case .failed: outcome = .failed("host_failure")
        }
        switch action {
        case .finish: record("stream.finish", outcome)
        case .status: poll(.safety, outcome)
        case .gainStatus: poll(.gain, outcome)
        case .set(let setting, _): record("safety.set", outcome, .init("option", setting.option))
        case .gain: record("gain.set", outcome)
        }
    }

    func privacyReply(action: Int32, reply: Int32, mismatch: Bool) {
        let outcome: Outcome
        switch reply {
        case Int32(AURORA_PRIVACY_UNSUPPORTED): outcome = .failed("unsupported")
        case Int32(AURORA_PRIVACY_UNAVAILABLE): outcome = .failed("unavailable")
        case Int32(AURORA_PRIVACY_INVALID): outcome = .failed("no_valid_reply")
        default: outcome = mismatch ? .failed("mode_mismatch") : .ok
        }
        if action == Int32(AURORA_PRIVACY_STATUS) {
            poll(.privacy, outcome, .init("code", reply))
        } else {
            record("privacy.set", outcome, .init("action", action), .init("code", reply))
        }
    }

    func screensaverReceipt(_ receipt: Int32) {
        let outcome: Outcome
        switch receipt {
        case Int32(AURORA_PRIVACY_SAVED), Int32(AURORA_PRIVACY_SAVED_LIVE): outcome = .ok
        case Int32(AURORA_PRIVACY_IMAGE_UNSUPPORTED): outcome = .failed("unsupported")
        case Int32(AURORA_PRIVACY_UNCONFIRMED): outcome = .pending
        default: outcome = .failed("save_failed")
        }
        record("screensaver.save", outcome, .init("code", receipt))
    }

    // Numeric values follow the pinned Moonlight Limelight.h.
    func streamStageFailure(_ stage: Int32, code: Int32) {
        let reason: StaticString
        switch stage {
        case 1: reason = "platform_init"
        case 2: reason = "name_resolution"
        case 3: reason = "audio_init"
        case 4: reason = "rtsp_handshake"
        case 5: reason = "control_init"
        case 6: reason = "video_init"
        case 7: reason = "input_init"
        case 8: reason = "control_start"
        case 9: reason = "video_start"
        case 10: reason = "audio_start"
        case 11: reason = "input_start"
        default: reason = "unknown_stage"
        }
        record("stream.stage", .failed(reason), .init("stage", stage), .init("code", code))
    }

    func streamTermination(_ code: Int32) {
        let reason: StaticString
        switch code {
        case -100: reason = "no_video_traffic"
        case -101: reason = "no_video_frame"
        case -102: reason = "early_termination"
        case -103: reason = "protected_content"
        case -104: reason = "frame_conversion"
        case -105: reason = "transport_lost"
        default: reason = "terminated"
        }
        record("stream.terminated", .failed(reason), .init("code", code))
    }
}
