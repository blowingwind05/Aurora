// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.media.canType
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.MobileView

internal enum class SasResult(val message: String?) {
    Requested(null),
    Unsupported("被控端不支持请求 Windows 安全界面"),
    PolicyDisabled("被控电脑的系统策略未允许发送 Ctrl+Alt+Del。"),
    Rejected("被控端拒绝了安全界面请求"),
    Unavailable("当前串流无法请求 Windows 安全界面"),
    Failed("被控端未能提交安全界面请求"),
    Unknown("未能确认 Windows 安全界面请求是否已提交");

    companion object {
        fun parse(code: Int, body: String?): SasResult = when (code) {
            200 -> when (body) {
                "requested" -> Requested
                "policy-disabled" -> PolicyDisabled
                "unsupported" -> Unsupported
                "unavailable", "starting", "busy" -> Unavailable
                "rejected", "denied" -> Rejected
                "failed" -> Failed
                else -> Unknown
            }
            401, 403 -> Rejected
            404, 405, 501 -> Unsupported
            409, 503 -> Unavailable
            400 -> Rejected
            else -> Unknown
        }
    }
}

// Check both the current view and the immutable launch binding again before
// sending. A new transport may reuse the same safety session after a handoff.
internal fun AuroraUiState.canRequestSas(
    bound: ActiveStreamSession, safetySession: SafetySession, hardware: Boolean,
): Boolean {
    val active = activeSession ?: return false
    val owner = safetySession.owner
    return currentView == MobileView.Stream && activeSheet == null && connectingDesktop == null &&
        active.canType(bound.streamEpoch, hardware) && active.windowsHost && bound.windowsHost &&
        !bound.watchOnly && !active.switchingDisplay && active.safetySessionId == safetySession.id && bound.safetySessionId == safetySession.id &&
        activeAccount?.id.orEmpty() == owner.account && active.device.id == bound.device.id &&
        active.device.serverUuid.equals(owner.uuid, true) && active.device.certSha256Hex.equals(owner.pin, true) &&
        active.controlHost == bound.controlHost && active.controlPort == bound.controlPort &&
        active.activeApp.id == bound.activeApp.id
}
