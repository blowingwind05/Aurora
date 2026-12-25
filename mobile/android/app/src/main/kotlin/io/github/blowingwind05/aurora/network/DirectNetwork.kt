// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.network

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.protocol.LanProbe
import java.net.Inet4Address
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

    // LinkProperties may be delivered repeatedly with fresh objects and a different order.
    private val subnets = lan.mapTo(mutableSetOf()) { it.local to it.mask }
    fun samePath(other: DirectLink) = handle == other.handle && transport == other.transport &&
        name == other.name && gateway == other.gateway && sources == other.sources && subnets == other.subnets

    // Only literals from Aurora's host protocols. Never resolve a name to decide how to route it.
    fun destination(host: String, relayPort: Int = 0): InetAddress? {
        if (relayPort != 0) return null
        if (':' in host) {
            val literal = host.removeSurrounding("[", "]")
            // isPublicIpv6 uses inet_pton. Only a validated numeric literal reaches getByName.
            if (!publicV6 || !AuroraNative.isPublicIpv6(literal)) return null
            return InetAddress.getByName(literal).takeUnless { it in sources }
        }
        if (transport == PhysicalTransport.Cellular || lan.isEmpty()) return null
        val parts = host.split('.')
        if (parts.size != 4) return null
        val bytes = ByteArray(4)
        parts.forEachIndexed { i, part ->
            val octet = part.toIntOrNull() ?: return null
            if (octet !in 0..255 || octet.toString() != part) return null
            bytes[i] = octet.toByte()
        }
        val peer = InetAddress.getByAddress(bytes)
        return peer.takeIf { lan.none { it.local == peer } && lan.any { it.local != null && it.accepts(peer) } }
    }

    fun accepts(host: String, relayPort: Int = 0) = destination(host, relayPort) != null

    fun canReach(host: String, relayPort: Int, sourceFor: (InetAddress) -> InetAddress): Boolean {
        val peer = destination(host, relayPort) ?: return false
        return runCatching { matchesSource(peer, sourceFor(peer)) }.getOrDefault(false)
    }

    fun matchesSource(peer: InetAddress, source: InetAddress) = when (peer) {
        is Inet4Address -> lan.any { it.local == source && (it.accepts(peer) || it.target == peer) }
        is Inet6Address -> source is Inet6Address && source in sources
        else -> false
    }
}

internal enum class DirectDecision { Default, Blocked, NoMatch, Ambiguous, BindFailed, Selected }

// Only the verified Internet candidate can carry public IPv6. A separate
// local-only Wi-Fi may own the LAN subnet even when the VPN uses cellular.
internal fun Collection<DirectLink>.forPeer(host: String, relay: Int, preferred: Long?): DirectLink? {
    if (relay != 0) return null
    val matches = filter { it.accepts(host) }
    return matches.firstOrNull { it.handle == preferred }
        ?: if (':' !in host) matches.singleOrNull() else null
}

internal fun mediaBinding(requested: Boolean, flags: Int): String = when {
    !requested -> "system"
    flags == 3 -> "mixed"
    flags == 2 -> "system_fallback"
    flags == 1 -> "physical"
    else -> "unobserved"
}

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
