// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.model.AccountProfile
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.network.AuroraTailnetClient
import io.github.blowingwind05.aurora.protocol.AuroraIdentityStore
import io.github.blowingwind05.aurora.protocol.AuroraProtocolClient
import java.security.MessageDigest
import java.security.SecureRandom
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext

// A LAN row can win the display ranking. Only authenticated mesh announcements
// supply a stable node ID, and two nodes announcing the same UUID are ambiguous.
internal fun mergedDevice(
    devices: List<AuroraDevice>, candidates: List<AuroraNative.PresenceCandidate>, row: AuroraNative.PresenceRow,
): AuroraDevice {
    val mesh = devices.getOrNull(row.mesh)
    val lan = devices.getOrNull(row.lan)
    val conflictingPins = lan?.certSha256Hex != null && mesh?.certSha256Hex != null &&
        !lan.certSha256Hex.equals(mesh.certSha256Hex, true)
    val peer = mesh?.tailnetPeerId?.takeIf { id ->
        !conflictingPins && id.isNotBlank() && candidates.indices.none { i ->
            candidates[i].mesh && candidates[i].identity == candidates[row.mesh].identity &&
                devices[i].tailnetPeerId != id
        }
    }
    return devices[row.primary].copy(
        lanAddress = lan?.lanAddress, tailscaleAddress = mesh?.tailscaleAddress, tailnetPeerId = peer,
        certSha256Hex = lan?.certSha256Hex ?: mesh?.certSha256Hex,
        serverUuid = lan?.serverUuid ?: mesh?.serverUuid,
        wallpaperRevision = mesh?.wallpaperRevision?.takeIf { peer != null && it.isNotEmpty() }
            ?: lan?.wallpaperRevision.orEmpty(),
        online = row.online, canStream = row.canStream,
    )
}

// The same local tsnet profile can log out and sign back in as a different user.
internal fun accountBinding(profile: AccountProfile?) = profile?.takeIf { it.id.isNotBlank() }?.run {
    listOf(id, login, network).joinToString("") { "${it.length}:$it" }
}

internal data class GrantPeer(val account: String, val id: String, val address: String) {
    // A foreground account observer may have been paused during playback.
    // Refuse a reassigned address before opening the authenticated bridge.
    fun unavailable(status: AuroraTailnetClient.TailnetStatusSnapshot?): GrantResult? {
        if (status == null) return GrantResult.Retry
        val active = status.profiles.singleOrNull { it.id == status.activeId }
        if (active != null && accountBinding(active) != account) return GrantResult.Stop
        if (!status.running || active == null) return GrantResult.Retry
        val matches = status.peers.filter { it.id == id || it.ipv4 == address }
        if (matches.isEmpty()) return GrantResult.Retry
        val node = matches.singleOrNull() ?: return GrantResult.Stop
        if (node.id != id || node.ipv4 != address) return GrantResult.Stop
        return if (node.online) null else GrantResult.Retry
    }

    // Persist provenance only. Elapsed realtime must never be reused after reboot.
    fun marker(uuid: String, pin: String, client: ByteArray): String {
        val digest = MessageDigest.getInstance("SHA-256")
        for (part in listOf(account, id, uuid.lowercase(), pin.lowercase())) {
            digest.update("${part.length}:$part".toByteArray())
        }
        return "temporary_grant_" + digest.digest(client).joinToString("") { "%02x".format(it) }
    }

    companion object {
        fun from(device: AuroraDevice, account: String?): GrantPeer? {
            val id = device.tailnetPeerId
            val address = device.tailscaleAddress
            if (account.isNullOrBlank() || id.isNullOrBlank() || address.isNullOrBlank()) return null
            return GrantPeer(account, id, address)
        }
    }
}

internal sealed interface GrantResult {
    data class Verified(val pin: String, val info: AuroraProtocolClient.ServerInfoSnapshot,
                        val addresses: List<String>) : GrantResult
    object Stop : GrantResult
    object Retry : GrantResult
}

internal suspend fun confirmGrant(
    uuid: String, pin: String?, current: () -> Boolean,
    exchange: suspend () -> AuroraProtocolClient.GrantExchangeResult?,
    probe: suspend (String) -> AuroraProtocolClient.ServerInfoSnapshot?,
): GrantResult {
    if (!current() || uuid.isBlank()) return GrantResult.Stop
    val exchangeStart = TraceLog.now()
    val reply = exchange()
    TraceLog.event("grant", "reply", "ms" to (TraceLog.now() - exchangeStart), "received" to (reply != null), "accepted" to reply?.accepted,
        "terminal" to reply?.terminal)
    if (reply == null) return GrantResult.Retry
    if (!current() || reply.terminal) return GrantResult.Stop
    if (!reply.accepted) return GrantResult.Retry
    val leaf = reply.hostCertSha256Hex
    if (!AuroraProtocolClient.isCertificatePin(leaf) || (pin != null && !pin.equals(leaf, true)))
        return GrantResult.Stop
    val verifyStart = TraceLog.now()
    val info = probe(pin ?: leaf)
    TraceLog.event("grant", "verify", "ms" to (TraceLog.now() - verifyStart), "received" to (info != null), "paired" to info?.paired,
        "matches" to info?.uniqueId.equals(uuid, true))
    if (info == null) return GrantResult.Retry
    if (!current() || !info.paired || !info.uniqueId.equals(uuid, true)) return GrantResult.Stop
    return GrantResult.Verified(pin ?: leaf, info, reply.publicIpv6Candidates)
}

internal suspend fun exchangeGrant(
    tailnet: AuroraTailnetClient, protocol: AuroraProtocolClient, random: SecureRandom,
    peer: GrantPeer, identity: AuroraIdentityStore.ClientIdentity, pin: String?, current: () -> Boolean,
): AuroraProtocolClient.GrantExchangeResult? {
    val key = ByteArray(32).also(random::nextBytes)
    // Keep ownership across prompt cancellation on return from the IO dispatcher.
    val bridgeStart = TraceLog.now()
    val bridge = withContext(NonCancellable) { tailnet.openPairBridge(peer.id, peer.address, key) }
    TraceLog.event("grant", "bridge", "ms" to (TraceLog.now() - bridgeStart), "opened" to (bridge != null))
    return try {
        currentCoroutineContext().ensureActive()
        if (bridge == null || !current()) null else
            protocol.performLoopbackClientGrant(bridge.localPort, key, bridge.scope, pin, identity, current)
    } finally {
        key.fill(0)
        if (bridge != null) withContext(NonCancellable) { tailnet.closePairLease(bridge.leaseId) }
    }
}

internal suspend fun requestGrant(
    tailnet: AuroraTailnetClient, protocol: AuroraProtocolClient, random: SecureRandom,
    peer: GrantPeer, identity: AuroraIdentityStore.ClientIdentity, uuid: String, pin: String?,
    host: String, port: Int, httpPort: Int, current: () -> Boolean,
): GrantResult {
    try {
        peer.unavailable(tailnet.readStatus())?.let {
            TraceLog.event("grant", "peer_unavailable", "state" to it.javaClass.simpleName)
            return it
        }
        var pinMismatch = false
        val result = confirmGrant(uuid, pin, current, exchange = {
            exchangeGrant(tailnet, protocol, random, peer, identity, pin, current)
        }, probe = { leaf ->
            protocol.probePairedServerInfo(host, port, leaf, httpPort, boundIdentity = identity,
                onPinMismatch = { pinMismatch = true })
        })
        if (pinMismatch) return GrantResult.Stop
        if (result is GrantResult.Verified) {
            peer.unavailable(tailnet.readStatus())?.let { return it }
            if (!current()) return GrantResult.Stop
        }
        return result
    } catch (cancelled: CancellationException) {
        throw cancelled
    } catch (error: Exception) {
        TraceLog.fault("grant", "exchange", error)
        return GrantResult.Retry
    }
}

// Retain the deadline and terminal refusals across transport replacements.
internal class GrantRenewal {
    private var granted = false
    private var sample: Long? = null
    private var stopped = false

    fun record(result: GrantResult, now: Long) {
        stopped = result == GrantResult.Stop
        granted = result is GrantResult.Verified
        sample = now
    }

    suspend fun run(
        current: () -> Boolean, rendered: () -> Boolean, clock: () -> Long,
        renew: suspend () -> GrantResult,
    ) {
        var retries = 0
        while (!stopped && current()) {
            if (!rendered()) {
                delay(100)
                continue
            }
            val wait = sample?.let { AuroraNative.grantDelayMs(granted, clock() - it) } ?: 0
            if (wait > 0) {
                delay(wait.toLong())
                continue
            }
            val started = clock()
            val result = renew()
            currentCoroutineContext().ensureActive()
            if (!current()) return
            val finished = clock()
            TraceLog.event("grant", "renew", "attempt" to (retries + 1), "ms" to (finished - started),
                "ok" to (result is GrantResult.Verified), "result" to result.javaClass.simpleName,
                "retryInMs" to if (result == GrantResult.Retry) AuroraNative.grantDelayMs(false, 0) else 0)
            retries = if (result == GrantResult.Retry) retries + 1 else 0
            record(result, finished)
        }
    }
}
