// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.core.RoutePolicy
import io.github.blowingwind05.aurora.network.AuroraTailnetClient
import io.github.blowingwind05.aurora.network.AuroraTailnetClient.StreamRelayLease
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import java.io.IOException

private const val LAN = 1
private const val TAILNET = 2
private const val PUBLIC = 3
private const val CHECK_PUBLIC = 4
private val PROBE_MS = RoutePolicy.timeoutMs(false)
private val ROUND_MS = RoutePolicy.timeoutMs(true).toLong()

/** Always the peer literal, never the loopback relay. */
internal data class PlaybackRoute(val kind: Int, val address: String)

private fun String.validV4(kind: Int): Boolean {
    val parts = split('.')
    if (parts.size != 4) return false
    val bytes = ByteArray(4)
    for ((i, part) in parts.withIndex()) {
        val n = part.toIntOrNull() ?: return false
        if (n !in 0..255 || n.toString() != part) return false
        bytes[i] = n.toByte()
    }
    return AuroraNative.addressKind(bytes) == kind
}

/** One instance per authenticated playback. current must cover account and playback generation. */
internal class PlaybackRoutes internal constructor(
    private val serverUuid: String,
    private val appId: Int,
    lan: String?,
    tailnetIp: String?,
    publicIpv6: List<String>,
    private val httpsPort: Int,
    private val probe: suspend (String, Int) -> AuroraProtocolClient.ServerInfoSnapshot?,
    private val open: suspend (String) -> StreamRelayLease?,
    private val close: suspend (String) -> Unit,
    private val hasIpv6Route: (String) -> Boolean = RoutePolicy::hasIpv6Route,
    private val networkRevision: () -> Long = { 0L },
    private val now: () -> Long = { System.nanoTime() / 1_000_000L },
    private val waitTick: suspend () -> Unit = { delay(500) },
) {
    constructor(
        protocol: AuroraProtocolClient, tailnet: AuroraTailnetClient,
        identity: AuroraIdentityStore.ClientIdentity, serverUuid: String, pin: String, appId: Int,
        lan: String?, tailnetIp: String?, publicIpv6: List<String>,
        httpsPort: Int = AuroraNative.GAMESTREAM_HTTPS_PORT,
    ) : this(serverUuid, appId, lan, tailnetIp, publicIpv6, httpsPort,
        probe = { host, port ->
            protocol.probePairedServerInfo(host, port, pin, timeoutMs = PROBE_MS, boundIdentity = identity)
        },
        open = { tailnet.openStreamRelay(it) },
        close = tailnet::closeStreamLease, networkRevision = { tailnet.networkRevision },
    )

    private var observedRevision = networkRevision()
    private val unavailableUntil = mutableMapOf<String, Long>()
    private val originalLan = lan?.takeIf { it.validV4(LAN) }
    private val mesh = tailnetIp?.takeIf { it.validV4(TAILNET) }
    private fun candidates(addresses: List<String>) =
        addresses.filter { AuroraNative.isPublicIpv6(it) }.distinct().take(4)

    // The playback owner publishes authenticated snapshots on the same dispatcher
    // as survey/awaitBetter. Withdrawal must not invalidate the playing endpoint.
    var public = candidates(publicIpv6)
        private set
    private var playingPublic: String? = null

    fun replacePublic(addresses: List<String>, activePublic: String?) {
        playingPublic = activePublic?.takeIf { AuroraNative.isPublicIpv6(it) }
        val next = candidates(addresses)
        if (next != public) {
            public = next
            unavailableUntil.keys.retainAll(next.toSet())
        }
    }

    fun stillAdvertised(route: PlaybackRoute) = route.kind != PUBLIC || route.address in public

    private fun accepts(active: PlaybackRoute) = serverUuid.isNotBlank() && appId > 0 &&
        httpsPort in 1..65535 && when (active.kind) {
            LAN -> active.address.validV4(LAN)
            TAILNET -> active.address == mesh
            PUBLIC -> active.address in public || active.address == playingPublic
            else -> false
        }

    /** Start at first frame. Re-enter with first=false after a handoff. */
    suspend fun awaitBetter(
        active: PlaybackRoute, relayBasePort: Int, first: Boolean, current: () -> Boolean,
        discoverLan: suspend () -> List<String> = { emptyList() },
    ): PlaybackRoute? {
        if (!accepts(active)) return null
        var since = now()
        var cooling = !first
        while (current()) {
            currentCoroutineContext().ensureActive()
            val revision = networkRevision()
            val flags = RoutePolicy.checkFlags(active.kind, mesh != null, public.isNotEmpty(),
                revision != observedRevision, now() - since, false, cooling)
            if (flags == 0) {
                waitTick()
                continue
            }
            if (revision != observedRevision) unavailableUntil.clear()
            observedRevision = revision
            val result = compare(active, relayBasePort, { current() && networkRevision() == revision }, discoverLan, flags, false)
            if (result != null) return result
            cooling = false
            since = now()
        }
        return null
    }

    /** One policy-gated check. Recovery leaves row zero empty and never reopens the dead path. */
    suspend fun survey(
        active: PlaybackRoute, relayBasePort: Int, current: () -> Boolean,
        discoverLan: suspend () -> List<String> = { emptyList() },
        recovery: Boolean = true, sinceLastMs: Long = 0, networkChanged: Boolean = false,
    ): PlaybackRoute? {
        if (!current() || !accepts(active)) return null
        val flags = RoutePolicy.checkFlags(active.kind, mesh != null, public.isNotEmpty(),
            networkChanged, sinceLastMs, recovery, false)
        if (flags == 0) return null
        return compare(active, relayBasePort, current, discoverLan, flags, recovery)
    }

    private suspend fun compare(
        active: PlaybackRoute, relayBasePort: Int, current: () -> Boolean,
        discoverLan: suspend () -> List<String>, flags: Int, recovery: Boolean,
    ): PlaybackRoute? {
        val snapshot = public
        val started = now()
        suspend fun valid(): Boolean {
            currentCoroutineContext().ensureActive()
            val elapsed = now() - started
            return current() && elapsed in 0 until ROUND_MS
        }

        val result = withTimeoutOrNull(ROUND_MS) {
            val rows = mutableListOf(active)
            val samples = IntArray(40) { -1 }
            samples[0] = active.kind
            if (!valid()) return@withTimeoutOrNull null
            if (!recovery && (active.kind != PUBLIC || hasIpv6Route(active.address))) {
                if (!measure(active, relayBasePort, samples, 0, ::valid)) return@withTimeoutOrNull null
                if (RoutePolicy.pick(samples.copyOf(4), false) < 0) return@withTimeoutOrNull null
            }
            val candidates = mutableListOf<PlaybackRoute>()
            if (flags and LAN != 0) {
                val hints = withTimeoutOrNull(1500) { networkCall { discoverLan() } }.orEmpty()
                (listOfNotNull(originalLan) + hints).asSequence().distinct()
                    .filter { it.validV4(LAN) && it != active.address }.take(4)
                    .mapTo(candidates) { PlaybackRoute(LAN, it) }
            }
            if (flags and TAILNET != 0 && mesh != null) candidates += PlaybackRoute(TAILNET, mesh)
            if (flags and CHECK_PUBLIC != 0 && public === snapshot) snapshot.mapTo(candidates) { PlaybackRoute(PUBLIC, it) }

            var pick = 0
            for (route in candidates) {
                if (route == active || !stillAdvertised(route)) continue
                if (route.kind == PUBLIC && ((unavailableUntil[route.address] ?: 0L) > now() ||
                    !hasIpv6Route(route.address))) continue
                if (!valid()) return@withTimeoutOrNull null
                val offset = rows.size * 4
                rows += route
                samples[offset] = route.kind
                if (!measure(route, 0, samples, offset) { valid() && stillAdvertised(route) })
                    return@withTimeoutOrNull null
                if (route.kind == PUBLIC && (1..3).all { samples[offset + it] < 0 })
                    unavailableUntil[route.address] = now() + 60_000L
                pick = RoutePolicy.pick(samples.copyOf(rows.size * 4), recovery)
                if (pick < 0) {
                    pick = -(pick + 1)
                    break
                }
            }
            if (pick > 0) rows[pick].takeIf(::stillAdvertised) else null
        }
        return if (result != null && valid()) result else null
    }

    private suspend fun measure(
        route: PlaybackRoute, relayBasePort: Int, samples: IntArray, offset: Int,
        valid: suspend () -> Boolean,
    ): Boolean {
        var temporary: StreamRelayLease? = null
        try {
            val relay = route.kind == TAILNET
            val port = if (!relay) httpsPort else {
                val base = if (relayBasePort > 0) relayBasePort else {
                    // Keep ownership even when cancellation races the IO dispatcher returning the lease.
                    withContext(NonCancellable) { temporary = networkCall { open(route.address) } }
                    temporary?.localBasePort ?: return valid()
                }
                if (base !in 6..65535) return false
                base - 5
            }
            val host = if (relay) "127.0.0.1" else route.address
            for (i in 1..3) {
                if (!valid()) return false
                val start = now()
                val info = withTimeoutOrNull(PROBE_MS.toLong()) { networkCall { probe(host, port) } }
                if (!valid()) return false
                if (info == null || now() - start >= PROBE_MS) continue
                if (!info.paired || !info.uniqueId.equals(serverUuid, true) || info.currentGame != appId) {
                    // Never let earlier successes override a contradictory authenticated reply.
                    samples.fill(-1, offset + 1, offset + 4)
                    return offset != 0
                }
                samples[offset + i] = info.rttMs
            }
            return true
        } finally {
            temporary?.let { lease -> withContext(NonCancellable) { close(lease.leaseId) } }
        }
    }

    private suspend fun <T> networkCall(call: suspend () -> T): T? = try {
        call()
    } catch (cancelled: CancellationException) {
        throw cancelled
    } catch (_: IOException) {
        null
    }
}
