// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

/** Main-thread state for one playback epoch. Only the pinned POST runs on IO. */
internal class BitrateSession(
    private val scope: CoroutineScope,
    private val current: () -> ActiveStreamSession?,
    private val post: suspend (String) -> ByteArray?,
    private val suggest: (ByteArray?, Int) -> Int = AuroraNative::adaptiveTarget,
    private val reset: () -> Unit = AuroraNative::adaptiveReset,
) {
    private var job: Job? = null
    // A cancelled blocking HTTPS request can still be completing on IO.
    private val transport = Mutex()

    fun start() {
        job?.cancel()
        job = scope.launch { poll() }
    }

    // DisplaySession excludes manual adjustments and mode changes before it reserves
    // chroma. Cancel even a sleeping reconciliation, and discard its cached revision.
    fun chromaChanging(busy: Boolean) {
        job?.cancel()
        job = null
        if (!busy && current()?.hostProfile?.adaptiveBitrate == true) {
            reset()
            start()
        }
    }

    fun changeAdaptive(enabled: Boolean, confirmed: (ActiveStreamSession, Boolean) -> Unit) {
        val before = current() ?: return
        if (before.watchOnly || before.pendingChroma != null || before.pendingBitrateKbps != null) return
        job?.cancel()
        reset()
        job = scope.launch {
            val ceiling = before.metrics.bitrateKbps
            // Wait for any old blocking POST to leave the mutex. Always take a fresh
            // revision, including when the last sample already reported the ceiling.
            val restored = enabled || transport.withLock {
                ensureActive()
                if (current()?.streamEpoch != before.streamEpoch) return@launch
                val raw = post("action=status") ?: return@withLock false
                write(raw, ceiling) == ceiling
            }
            ensureActive()
            val active = current()?.takeIf { it.streamEpoch == before.streamEpoch } ?: return@launch
            confirmed(active, restored)
            if (enabled || !restored) poll()
        }
    }

    private fun ActiveStreamSession.canAdapt() =
        hostProfile.adaptiveBitrate && !watchOnly && !changingAdaptive && !switchingDisplay &&
            pendingChroma == null && pendingFps == null && pendingBitrateKbps == null

    private suspend fun poll() {
        // Cancelling this loop also retires its cached revision, even on a late reply.
        var status: ByteArray? = null
        while (true) {
            delay(1_000)
            val active = current() ?: return
            if (active.watchOnly || !active.hostProfile.adaptiveBitrate) return
            if (!active.canAdapt()) {
                status = null
                continue
            }
            val cached = status
            // Metrics retain the initial or last manually confirmed rate even after FPS changes.
            val target = suggest(cached, active.metrics.bitrateKbps)
            if (target == -1) {
                val reply = transport.withLock {
                    if (current()?.canAdapt() == true) post("action=status") else null
                }
                currentCoroutineContext().ensureActive()
                if (current() == null) return
                status = reply.takeIf { current()?.canAdapt() == true }
            } else if (target > 0 && cached != null) {
                status = null
                transport.withLock { write(cached, target, automatic = true) }
            }
        }
    }

    fun adjust(target: Int, confirmed: (ActiveStreamSession, Int?) -> Unit) {
        job?.cancel()
        reset()
        job = scope.launch {
            delay(AuroraNative.rateDebounceMs().toLong())
            val applied = transport.withLock {
                if (current()?.pendingBitrateKbps != target) return@launch
                val raw = post("action=status") ?: return@withLock null
                write(raw, target)
            }
            ensureActive()
            val active = current() ?: return@launch
            val result = AuroraNative.rateFinish(active.pendingBitrateKbps ?: 0, target, applied ?: 0)
            if (result < 0) return@launch
            confirmed(active, result.takeIf { it > 0 })
            poll()
        }
    }

    private suspend fun write(raw: ByteArray, target: Int, automatic: Boolean = false): Int? {
        val query = AuroraNative.bitratePlan(raw, target) ?: return null
        var attempt = 0
        var result: Int
        do {
            currentCoroutineContext().ensureActive()
            val active = current() ?: return null
            if (active.pendingChroma != null || (automatic && !active.canAdapt())) return null
            val reply = post(if (attempt == 0) query else "action=status")
            currentCoroutineContext().ensureActive()
            if (automatic && current()?.canAdapt() != true) return null
            result = AuroraNative.bitrateReconcile(raw, target, reply, attempt)
            if (result < 0) delay(-result.toLong())
            attempt++
        } while (result < 0)
        return result.takeIf { it > 0 }
    }

    fun close() {
        job?.cancel()
        job = null
    }
}
