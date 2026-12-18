// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.core

/** Main-thread value adapter for aurora_privacy_session_t. */
internal class PrivacySession {
    private val state = LongArray(9).also(AuroraNative::privacyRevoke)
    fun revoke() = AuroraNative.privacyRevoke(state)
    fun begin(action: Int, writable: Boolean, displayOff: Boolean): Long =
        AuroraNative.privacyBegin(state, action, writable, displayOff)
    fun finish(ticket: Long, response: Int, nowMs: Long): Boolean =
        AuroraNative.privacyFinish(state, ticket, response, nowMs)

    val mode get() = state[2].toInt()
    val retryMs get() = state[6]
    val mismatch get() = state[7] != 0L
    val receipt get() = state[8].toInt()
    val restoring get() = state[1] != 0L

    companion object {
        const val STATUS = 3
        const val UNSUPPORTED = 5
        const val SAVE = 7
        const val SAVED = 1
        const val SAVED_LIVE = 2
        const val IMAGE_UNSUPPORTED = 4
    }
}
