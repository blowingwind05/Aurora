// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.RouteKindLabel
import io.github.blowingwind05.aurora.protocol.PlaybackRoute
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext

internal data class PlaybackEndpoint(
    val route: PlaybackRoute, val host: String, val port: Int, val lease: String? = null,
) {
    val relayPort get() = if (lease == null) 0 else port + 5
    val label get() = when (route.kind) {
        1 -> RouteKindLabel.LanDirect
        2 -> RouteKindLabel.TailnetRelay
        3 -> RouteKindLabel.PublicIpv6
        else -> error("Unknown playback route")
    }
}

internal fun ActiveStreamSession.canHandoff() =
    choices.empty && safety.desired.isEmpty() && connectionError == null && !switchingDisplay && pendingResolution == null && pendingFps == null &&
        pendingBitrateKbps == null && !changingAdaptive && !privacyBusy && !privacyRestoring && !editingVkLayout &&
        safety.changing == null && !safety.changingGain

// Keep the original relay until commit. A tentative relay stays private until its
// Surface renders. Cancellation must never be treated as a failed resume.
internal suspend fun <T : Any> handoffPlayback(
    original: PlaybackEndpoint,
    acquire: suspend () -> PlaybackEndpoint?,
    close: suspend (String) -> Unit,
    ready: () -> Boolean,
    current: () -> Boolean,
    verify: suspend (PlaybackEndpoint) -> Boolean,
    detach: suspend () -> Unit,
    resume: suspend (PlaybackEndpoint) -> T?,
    commit: (PlaybackEndpoint, T) -> Unit,
    failed: () -> Unit,
    recovery: Boolean = false,
) {
    var pending: PlaybackEndpoint? = null
    suspend fun live(): Boolean {
        currentCoroutineContext().ensureActive()
        return current()
    }
    try {
        if (!live() || !ready()) return
        withContext(NonCancellable) { pending = acquire() }
        val candidate = pending ?: return
        if (!live() || !ready() || candidate.route == original.route ||
            !verify(candidate) || !live() || !ready()) return
        // A terminated transport is not a fallback. Attempt exactly one new endpoint.
        val attempts = if (recovery) listOf(candidate) else listOf(candidate, original)
        for (endpoint in attempts) {
            detach()
            if (!live()) return
            // Recheck after detach, including on fallback. Never launch a missing app.
            if (verify(endpoint) && live()) {
                val result = resume(endpoint)
                if (!live()) return
                if (result != null) {
                    commit(endpoint, result)
                    if (endpoint == candidate) {
                        pending = null
                        original.lease?.let { withContext(NonCancellable) { close(it) } }
                    }
                    return
                }
            }
            if (!live()) return
        }
        detach()
        if (live()) failed()
    } finally {
        pending?.lease?.let { withContext(NonCancellable) { close(it) } }
    }
}
