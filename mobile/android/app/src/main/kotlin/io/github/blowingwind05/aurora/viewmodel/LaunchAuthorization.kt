// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import io.github.blowingwind05.aurora.protocol.AuroraProtocolClient
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull

internal sealed interface LaunchProbe {
    data class Received(val info: AuroraProtocolClient.ServerInfoSnapshot) : LaunchProbe
    object Unauthorized : LaunchProbe
    object Unreachable : LaunchProbe
    object Mismatch : LaunchProbe
}

internal data class LaunchAuthorization(
    val pin: String, val info: AuroraProtocolClient.ServerInfoSnapshot,
    val grant: GrantResult.Verified?,
)

// A presence UUID is not a server UUID. Learn the latter only from pinned HTTPS.
internal suspend fun authorizeLaunch(
    savedPin: String?, knownUuid: String?, current: () -> Boolean,
    savedForUuid: (String) -> String?,
    exchange: suspend () -> AuroraProtocolClient.GrantExchangeResult?,
    probe: suspend (String) -> LaunchProbe,
): LaunchAuthorization? {
    var needsGrant = false
    var pin = savedPin
    var uuid = knownUuid
    var grant: AuroraProtocolClient.GrantExchangeResult? = null
    if (pin != null && !AuroraProtocolClient.isCertificatePin(pin)) return null
    while (current()) {
        if (pin == null || needsGrant) {
            val reply = exchange() ?: return null
            if (!current() || reply.terminal || !reply.accepted ||
                !AuroraProtocolClient.isCertificatePin(reply.hostCertSha256Hex) ||
                (pin != null && !pin.equals(reply.hostCertSha256Hex, true))) return null
            grant = reply
            pin = pin ?: reply.hostCertSha256Hex
        }
        val result = probe(pin)
        if (!current()) return null
        when (result) {
            LaunchProbe.Mismatch, LaunchProbe.Unreachable -> return null
            LaunchProbe.Unauthorized -> Unit
            is LaunchProbe.Received -> {
                val info = result.info
                if (info.uniqueId.isBlank() || (uuid != null && !info.uniqueId.equals(uuid, true))) return null
                uuid = info.uniqueId
                val stored = savedForUuid(uuid)
                if (stored != null && !stored.equals(pin, true)) return null
                if (info.paired) return LaunchAuthorization(pin, info,
                    grant?.let { GrantResult.Verified(it.hostCertSha256Hex, info, it.publicIpv6Candidates) })
            }
        }
        if (grant != null) return null
        needsGrant = true
    }
    return null
}


// Give direct routes a head start. An immediate failure releases the next
// candidate early. A definite identity failure is terminal, never a fallback.
internal suspend fun raceLaunchRoutes(
    routes: List<PlaybackEndpoint>, probe: suspend (PlaybackEndpoint) -> LaunchProbe,
): Pair<PlaybackEndpoint, LaunchProbe>? = coroutineScope {
    val results = Channel<Pair<PlaybackEndpoint, LaunchProbe>>(routes.size)
    val gates = routes.map { CompletableDeferred<Unit>() }
    val tasks = routes.mapIndexed { index, endpoint ->
        launch {
            if (index > 0) withTimeoutOrNull(120L * index) { gates[index].await() }
            val result = probe(endpoint)
            results.send(endpoint to result)
            if (result == LaunchProbe.Unreachable) gates.getOrNull(index + 1)?.complete(Unit)
        }
    }
    try {
        repeat(routes.size) {
            val answer = results.receive()
            if (answer.second != LaunchProbe.Unreachable) return@coroutineScope answer
        }
        null
    } finally {
        tasks.forEach { it.cancel() }
    }
}
