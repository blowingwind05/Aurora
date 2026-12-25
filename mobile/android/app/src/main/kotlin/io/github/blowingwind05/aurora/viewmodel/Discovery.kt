// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import io.github.blowingwind05.aurora.model.AuroraDevice
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit

// The caller owns the UI state. Network calls switch to IO themselves and
// return to the caller's dispatcher before publishing an individual result.
internal suspend fun <T, R : Any> probeConcurrently(
    targets: List<T>,
    probe: suspend (Int, T) -> R?,
    publish: (Int, R) -> Unit,
) = coroutineScope {
    probeAsReceived({ emit -> targets.forEach { emit(it) } }, probe, publish = publish)
}

internal suspend fun <T, R : Any> probeAsReceived(
    scan: suspend (suspend (T) -> Unit) -> Unit,
    probe: suspend (Int, T) -> R?,
    onReceived: (T) -> Unit = {},
    publish: (Int, R) -> Unit,
) = coroutineScope {
    val slots = Semaphore(8)
    // Serialize hits from concurrent network interfaces on the caller's dispatcher.
    val hits = kotlinx.coroutines.channels.Channel<T>(128)
    launch {
        try { scan { hits.send(it) } } finally { hits.close() }
    }
    var count = 0
    for (target in hits) {
        // A valid LAN announcement proves liveness even before a probe slot opens.
        onReceived(target)
        val index = count++
        launch {
            val result = slots.withPermit { probe(index, target) } ?: return@launch
            currentCoroutineContext().ensureActive()
            publish(index, result)
        }
    }
}

// A cached offline card is not a successful presence reply.
internal fun needsDiscoveryWarmup(devices: List<AuroraDevice>, onlinePeers: Set<String>): Boolean =
    devices.none { it.online } || devices.any { !it.online && it.tailnetPeerId in onlinePeers }

// A freshly connected tsnet node can report Running before receiving the peer map.
// Once peers are present, let the 650 ms presence and 700 ms LAN probes finish.
internal fun discoveryPollDelay(warming: Boolean, waitingForLogin: Boolean, hasPeers: Boolean): Long = when {
    warming && !hasPeers -> 250L
    warming -> 800L
    waitingForLogin -> 1000L
    else -> 3000L
}

// If a cold probe straddled the transition to the 3 s poll interval, give this
// peer one normal probe now. Never repeat the path warmup or restart the scan.
internal suspend fun probeWithFinalRetry(
    eligible: Boolean, warmUntil: Long, now: () -> Long,
    probe: suspend (Boolean) -> ByteArray?,
): ByteArray? {
    val warm = eligible && now() < warmUntil
    val reply = probe(warm)
    if (reply != null || !warm || now() < warmUntil) return reply
    currentCoroutineContext().ensureActive()
    return probe(false)
}
