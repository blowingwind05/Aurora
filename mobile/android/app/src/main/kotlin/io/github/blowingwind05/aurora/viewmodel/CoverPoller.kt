// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.network.AuroraTailnetClient
import io.github.blowingwind05.aurora.protocol.DesktopCoverCache
import java.util.UUID
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull

// Playback and UI visibility are independent of the authenticated device list.
internal fun AuroraUiState.coverAccount(changingAccount: Boolean) =
    activeAccount?.takeIf { signedIn && !changingAccount && it.connected }

private const val REVISION_RETRY_MS = 15_000L

/** Discovery and resume only ask the serial worker to reconsider current targets. */
internal class CoverPoller(
    private val scope: CoroutineScope,
    private val now: () -> Long,
    private val intervalMs: Long,
    private val check: suspend CoverPoller.(String?) -> Unit,
) {
    private val changes = Channel<Unit>(Channel.CONFLATED)
    private val lock = Mutex()
    private data class Attempt(val revision: String, val legacyAt: Long, val retryAt: Long)
    private val attempts = mutableMapOf<String, Attempt>()
    private var earliest: Long? = null
    private var worker: Job? = null
    private var authorizedDevice: String? = null

    // Main thread. A cancelled relay may still be closing under the lock.
    fun refresh(firstImageFor: String? = null) {
        if (firstImageFor != null) authorizedDevice = firstImageFor
        if (worker?.isActive == true) {
            changes.trySend(Unit)
            return
        }
        worker = scope.launch {
            lock.withLock {
                while (true) {
                    currentCoroutineContext().ensureActive()
                    changes.tryReceive()
                    val start = now()
                    attempts.entries.removeAll { it.value.legacyAt <= start }
                    earliest = null
                    val first = authorizedDevice
                    authorizedDevice = null
                    check(first)
                    val deadline = earliest
                    if (deadline == null) changes.receive()
                    else withTimeoutOrNull(deadline - now()) { changes.receive() }
                }
            }
        }
    }

    fun pause() {
        authorizedDevice = null
        worker?.cancel()
    }

    // Read cold caches even when offline. A warm match needs only an eviction check.
    fun <T : Any> needsFetch(
        cache: DesktopCoverCache<T>, hint: String, displayed: String?, reachable: Boolean,
        afterAuthorization: Boolean = false, publish: (T) -> Unit,
    ): Boolean {
        if (afterAuthorization && displayed == null) {
            cache.read()?.let { publish(it); return false }
            // A failed pre-grant check must not delay the first authorized request.
            attempts.remove(cache.key)
            return reachable
        }
        if (displayed != null) {
            if (!reachable || !due(cache.key, hint)) return false
            if (hint.isNotEmpty() && displayed.startsWith(hint, ignoreCase = true) && cache.exists()) return false
        }
        cache.read()?.let { if (displayed != cache.revision) publish(it) }
        return reachable && due(cache.key, hint, cache.revision)
    }

    // Keep absent targets' deadlines, but don't arm timers for them.
    fun due(key: String, revision: String = "", cached: String = ""): Boolean {
        if (revision.isNotEmpty() && cached.startsWith(revision, ignoreCase = true)) return false
        val attempt = attempts[key] ?: return true
        val deadline = when {
            revision.isEmpty() -> attempt.legacyAt
            revision != attempt.revision -> return true
            else -> attempt.retryAt
        }
        if (deadline <= now()) return true
        schedule(deadline)
        return false
    }

    // Reserve before I/O, including cancellation. A new hint bypasses the old deadline.
    fun begin(key: String, revision: String = ""): Boolean {
        if (!due(key, revision)) return false
        val start = now()
        val attempt = Attempt(revision, start + intervalMs, start + REVISION_RETRY_MS)
        attempts[key] = attempt
        if (revision.isEmpty()) schedule(attempt.legacyAt)
        return true
    }

    fun finish(key: String, cached: String) {
        val attempt = attempts[key] ?: return
        if (attempt.revision.isEmpty()) return
        // A 204 or a different JPEG does not confirm the discovery hint.
        if (cached.startsWith(attempt.revision, ignoreCase = true)) {
            attempts[key] = attempt.copy(retryAt = 0)
        } else {
            val retryAt = now() + REVISION_RETRY_MS
            attempts[key] = attempt.copy(retryAt = retryAt)
            schedule(retryAt)
        }
    }

    private fun schedule(deadline: Long) {
        earliest = minOf(earliest ?: deadline, deadline)
    }
}

internal const val COVER_FORWARD_PREFIX = "cover-bridge-"

// A private TCP listener for HTTPS only. Never open, borrow or close a playback relay.
internal suspend fun withCoverForward(
    peer: String,
    open: suspend (String, Int) -> AuroraTailnetClient.PortForwardStatus?,
    close: suspend (String) -> Boolean,
    fetch: suspend (Int) -> ByteArray?,
): ByteArray? {
    val id = COVER_FORWARD_PREFIX + UUID.randomUUID()
    val remote = AuroraNative.GAMESTREAM_HTTPS_PORT
    try {
        val forward = open(id, remote) ?: return null
        currentCoroutineContext().ensureActive()
        if (forward.id != id || !forward.viaTailnet || forward.targetHost != peer ||
            forward.remotePort != remote || forward.localPort !in 1..65535) return null
        return fetch(forward.localPort)
    } finally {
        // Cancellation can race the return from the native open call.
        withContext(NonCancellable) { close(id) }
    }
}
