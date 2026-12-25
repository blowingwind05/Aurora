// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.network

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.protocol.LanProbe
import java.net.InetAddress
import java.net.Inet6Address
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObjectBuilder
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.put

internal enum class PhysicalTransport { Wifi, Ethernet, Cellular }

internal class DirectLink(
    val handle: Long, val name: String, val gateway: String, val transport: PhysicalTransport,
    val lan: List<LanProbe>, val sources: Set<InetAddress>,
) {
    val publicV6 = sources.any { it is Inet6Address }

    // Only literals from Aurora's host protocols. Never resolve a name to decide how to route it.
    fun accepts(host: String, relayPort: Int = 0): Boolean {
        if (relayPort != 0) return false
        if (':' in host) {
            val literal = host.removeSurrounding("[", "]")
            return publicV6 && '\u0000' !in literal && AuroraNative.isPublicIpv6(literal)
        }
        if (transport == PhysicalTransport.Cellular || lan.isEmpty()) return false
        val parts = host.split('.')
        if (parts.size != 4) return false
        val bytes = ByteArray(4)
        parts.forEachIndexed { i, part ->
            val octet = part.toIntOrNull() ?: return false
            if (octet !in 0..255 || octet.toString() != part) return false
            bytes[i] = octet.toByte()
        }
        val peer = InetAddress.getByAddress(bytes)
        return lan.none { it.local == peer } && lan.any { it.local != null && it.accepts(peer) }
    }
}

internal enum class DirectDecision { Default, Blocked, NoMatch, Ambiguous, BindFailed, Selected }

internal fun cellularDiscovery(systemCellular: Boolean, direct: DirectLink?, hasLan: Boolean) =
    systemCellular || (direct?.transport == PhysicalTransport.Cellular && !hasLan)

internal class DirectSelection(val decision: DirectDecision, val link: DirectLink? = null) {
    fun writeTo(json: JsonObjectBuilder) = with(json) {
        put("directNetworkHandle", link?.handle ?: 0L)
        put("directInterface", link?.name.orEmpty())
        put("directGateway", link?.gateway.orEmpty())
    }
}

// VPN capabilities reflect the underlying transports. Prefer the system's best existing
// non-VPN link within that set. Never walk unrelated networks after a denied bind.
internal fun selectDirectNetwork(
    vpn: Boolean, allowed: Boolean, transports: Set<PhysicalTransport>, best: Long?,
    links: List<DirectLink>, probe: (DirectLink) -> Boolean,
): DirectSelection {
    if (!vpn) return DirectSelection(DirectDecision.Default)
    if (!allowed) return DirectSelection(DirectDecision.Blocked)
    val candidates = links.filter { link ->
        link.handle != 0L && link.name.isNotBlank() && link.sources.isNotEmpty() &&
            (if (transports.isNotEmpty()) link.transport in transports
            else link.transport != PhysicalTransport.Cellular && (best == null || best == link.handle))
    }
    if (candidates.isEmpty()) return DirectSelection(DirectDecision.NoMatch)
    val choice = candidates.firstOrNull { it.handle == best } ?: candidates.singleOrNull()
        ?: return DirectSelection(DirectDecision.Ambiguous)
    if (choice.transport == PhysicalTransport.Cellular &&
        transports.size > 1 && best != choice.handle) return DirectSelection(DirectDecision.Ambiguous)
    return if (probe(choice)) DirectSelection(DirectDecision.Selected, choice)
        else DirectSelection(DirectDecision.BindFailed)
}

internal class UdpEgressLog {
    private var last: String? = null

    @Synchronized fun change(value: JsonElement?): String? {
        val binding = (value as? JsonPrimitive)?.takeIf { it.isString }?.content ?: return null
        if ((binding != "bound" && binding != "system_fallback") || binding == last) return null
        last = binding
        return binding
    }
}
