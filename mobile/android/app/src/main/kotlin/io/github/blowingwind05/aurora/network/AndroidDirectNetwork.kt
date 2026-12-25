// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.network

import android.net.ConnectivityManager
import android.net.LinkProperties
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.system.Os
import android.system.OsConstants
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.protocol.LanProbe
import java.net.DatagramSocket
import java.net.Inet4Address
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Proxy
import java.net.Socket

internal fun NetworkCapabilities.physicalTransports() = buildSet {
    if (hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) add(PhysicalTransport.Wifi)
    if (hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) add(PhysicalTransport.Ethernet)
    if (hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR)) add(PhysicalTransport.Cellular)
}

internal fun LinkProperties.gatewayV4(): String = routes.firstOrNull {
    it.isDefaultRoute && it.gateway is Inet4Address && it.gateway?.isAnyLocalAddress == false
}?.gateway?.hostAddress.orEmpty()

private fun NetworkCapabilities.usableLink() =
    hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN) &&
        hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_RESTRICTED) &&
        hasCapability(NetworkCapabilities.NET_CAPABILITY_TRUSTED) &&
        !hasCapability(NetworkCapabilities.NET_CAPABILITY_CAPTIVE_PORTAL) &&
        !hasTransport(NetworkCapabilities.TRANSPORT_VPN) &&
        (Build.VERSION.SDK_INT < 28 || hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_SUSPENDED))

private fun NetworkCapabilities.usablePhysical() =
    usableLink() && hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET) &&
        hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED)

// A local-only Wi-Fi may be useful for discovery without being a validated Internet path.
internal fun NetworkCapabilities.hasLan(lp: LinkProperties): Boolean =
    !hasTransport(NetworkCapabilities.TRANSPORT_VPN) &&
        (hasTransport(NetworkCapabilities.TRANSPORT_WIFI) || hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) &&
        (Build.VERSION.SDK_INT < 28 || hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_SUSPENDED)) &&
        LanProbe.plans(lp.linkAddresses.map { it.address to it.prefixLength }).any { it.local != null }

internal fun Network.physicalLink(caps: NetworkCapabilities, lp: LinkProperties): DirectLink? {
    if (!caps.usablePhysical()) return null
    val transport = caps.physicalTransports().singleOrNull() ?: return null
    val cellular = transport == PhysicalTransport.Cellular
    if (cellular && Build.VERSION.SDK_INT >= 28 &&
        !caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_FOREGROUND)) return null
    val addresses = lp.linkAddresses
    val defaults = lp.routes.filter { it.isDefaultRoute }
    val sources = addresses.map { it.address }.filterTo(mutableSetOf()) { ip ->
        !ip.isAnyLocalAddress && !ip.isLoopbackAddress && !ip.isLinkLocalAddress &&
            defaults.any { it.destination.address.javaClass == ip.javaClass } &&
            (ip is Inet4Address || AuroraNative.isPublicIpv6(ip.hostAddress.orEmpty().substringBefore('%')))
    }
    if (sources.isEmpty()) return null
    val lan = if (cellular) emptyList() else LanProbe.plans(addresses.map { it.address to it.prefixLength })
        .filter { it.local != null }
    return DirectLink(networkHandle, lp.interfaceName?.trim().orEmpty(), lp.gatewayV4(), transport, lan, sources)
}

// UDP connect selects a source locally. No send, DNS, HTTP or external connectivity check.
internal fun Network.sourceFor(destination: InetAddress): InetAddress =
    DatagramSocket(null).use { socket ->
        if (destination is Inet4Address) socket.broadcast = true
        bindSocket(socket)
        socket.connect(InetSocketAddress(destination, AuroraNative.GAMESTREAM_HTTPS_PORT))
        socket.localAddress
    }

// Keep the existing all-family permission check for the node snapshot. Streaming
// checks the actual destination separately, including on partially working links.
internal fun Network.canBindDirect(link: DirectLink): Boolean = try {
    Socket(Proxy.NO_PROXY).use { bindSocket(it) }
    (link.sources.none { it is Inet4Address } ||
        sourceFor(Os.inet_pton(OsConstants.AF_INET, "192.0.2.1")!!) in link.sources) &&
        (!link.publicV6 || sourceFor(Os.inet_pton(OsConstants.AF_INET6, "2001:db8::1")!!) in link.sources)
} catch (error: Exception) {
    TraceLog.fault("network", "bind_probe", error)
    false
}

// DNS and signal-strength notifications do not move a socket to a different network.
internal fun LinkProperties.sameRoutes(other: LinkProperties) =
    interfaceName == other.interfaceName && mtu == other.mtu &&
        linkAddresses.toSet() == other.linkAddresses.toSet() && routes.toSet() == other.routes.toSet()

private fun NetworkCapabilities.sameRoutes(other: NetworkCapabilities) =
    hasTransport(NetworkCapabilities.TRANSPORT_VPN) == other.hasTransport(NetworkCapabilities.TRANSPORT_VPN) &&
        physicalTransports() == other.physicalTransports() && usablePhysical() == other.usablePhysical() &&
        usableLink() == other.usableLink() && (Build.VERSION.SDK_INT < 28 ||
        hasCapability(NetworkCapabilities.NET_CAPABILITY_FOREGROUND) == other.hasCapability(NetworkCapabilities.NET_CAPABILITY_FOREGROUND))

internal fun Network.streamingLink(caps: NetworkCapabilities, lp: LinkProperties): DirectLink? {
    physicalLink(caps, lp)?.let { return it }
    if (!caps.usableLink()) return null
    val transport = caps.physicalTransports().singleOrNull() ?: return null
    if (transport == PhysicalTransport.Cellular) return null
    val lan = LanProbe.plans(lp.linkAddresses.map { it.address to it.prefixLength }).filter { it.local != null }
    // No Internet validation required for an on-link peer. Never use this link for public IPv6.
    if (lan.isEmpty() || lp.interfaceName.isNullOrBlank()) return null
    return DirectLink(networkHandle, lp.interfaceName.orEmpty(), lp.gatewayV4(), transport, lan, emptySet())
}

// Callbacks only observe existing networks. The caller publishes on its IO dispatcher.
internal class AndroidNetworkWatch(private val refresh: () -> Unit) {
    private var version = 0L
    private var best: Network? = null
    private val defaults = Observer(true)
    private val physical = Observer(false)

    class Access(val version: Long, val default: Network?, val best: Network?, val physical: Set<Network>)

    @Synchronized fun access() = Access(version, defaults.ready().singleOrNull(), best, physical.ready())

    @Synchronized fun publish(access: Access, network: Network?, link: DirectLink?): Boolean {
        if (access.version != version) return false
        val caps = defaults.entries[access.default]?.caps
        val vpn = caps?.hasTransport(NetworkCapabilities.TRANSPORT_VPN) == true
        val paths = mutableMapOf<Network, DirectLink>()
        if (vpn) {
            for (net in access.physical) {
                if (net == access.default) continue
                val entry = physical.entries[net] ?: continue
                val candidate = if (net == network && link != null) link else entry.link ?: continue
                paths[net] = candidate
            }
        }
        // The node snapshot requires all families. For streaming, choose a candidate
        // without making one family's probe a prerequisite for the other. Every
        // actual target still needs an allowed bind and a matching local source.
        val preferred = link ?: selectDirectNetwork(vpn, access.default != null,
            caps?.physicalTransports().orEmpty(), best?.networkHandle, paths.values.toList()) { it.publicV6 }.link
        DirectSockets.publish(paths, preferred?.handle)
        return true
    }

    private fun changed() {
        version++
        DirectSockets.invalidate()
        refresh()
    }

    private class Entry {
        var allowed = Build.VERSION.SDK_INT < 29
        var caps: NetworkCapabilities? = null
        var properties: LinkProperties? = null
        var link: DirectLink? = null

        fun update(net: Network) = caps?.let { c -> properties?.let { net.streamingLink(c, it) } }
    }

    private inner class Observer(private val isDefault: Boolean) : ConnectivityManager.NetworkCallback() {
        val entries = mutableMapOf<Network, Entry>()
        fun ready() = entries.filterValues { it.allowed }.keys.toSet()

        override fun onAvailable(network: Network) = synchronized(this@AndroidNetworkWatch) {
            if (network in entries) return@synchronized
            if (isDefault) entries.clear()
            entries[network] = Entry()
            changed()
        }

        override fun onBlockedStatusChanged(network: Network, blocked: Boolean) = synchronized(this@AndroidNetworkWatch) {
            val entry = entries[network] ?: return@synchronized
            if (entry.allowed == !blocked) return@synchronized
            entry.allowed = !blocked
            changed()
        }

        override fun onLost(network: Network) = synchronized(this@AndroidNetworkWatch) {
            if (entries.remove(network) != null) changed()
        }

        override fun onLinkPropertiesChanged(network: Network, properties: LinkProperties) =
            synchronized(this@AndroidNetworkWatch) {
                val entry = entries[network] ?: return@synchronized
                if (entry.properties?.sameRoutes(properties) == true) return@synchronized
                entry.properties = properties
                if (!isDefault) entry.link = entry.update(network)
                changed()
            }

        override fun onCapabilitiesChanged(network: Network, caps: NetworkCapabilities) =
            synchronized(this@AndroidNetworkWatch) {
                val entry = entries[network] ?: return@synchronized
                if (entry.caps?.sameRoutes(caps) == true) return@synchronized
                entry.caps = caps
                if (!isDefault) entry.link = entry.update(network)
                changed()
            }
    }

    fun register(cm: ConnectivityManager) {
        val request = NetworkRequest.Builder().addCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN)
        cm.registerDefaultNetworkCallback(defaults)
        cm.registerNetworkCallback(request.build(), physical)
        if (Build.VERSION.SDK_INT >= 31) {
            val internet = request.addCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET).build()
            cm.registerBestMatchingNetworkCallback(internet, object : ConnectivityManager.NetworkCallback() {
                override fun onAvailable(network: Network) = synchronized(this@AndroidNetworkWatch) {
                    if (best == network) return@synchronized
                    best = network
                    changed()
                }
                override fun onLost(network: Network) = synchronized(this@AndroidNetworkWatch) {
                    if (best != network) return@synchronized
                    best = null
                    changed()
                }
            }, Handler(Looper.getMainLooper()))
        }
    }
}
