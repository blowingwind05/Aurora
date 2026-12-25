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

private fun NetworkCapabilities.usablePhysical() =
    hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET) &&
        hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN) &&
        hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED) &&
        hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_RESTRICTED) &&
        hasCapability(NetworkCapabilities.NET_CAPABILITY_TRUSTED) &&
        !hasCapability(NetworkCapabilities.NET_CAPABILITY_CAPTIVE_PORTAL) &&
        !hasTransport(NetworkCapabilities.TRANSPORT_VPN) &&
        (Build.VERSION.SDK_INT < 28 || hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_SUSPENDED))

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
// A successful bind alone does not prove that VPN policy permits physical egress.
internal fun Network.localRoute(link: DirectLink, destination: InetAddress): Boolean =
    DatagramSocket(null).use { socket ->
        bindSocket(socket)
        socket.connect(InetSocketAddress(destination, AuroraNative.GAMESTREAM_HTTPS_PORT))
        socket.localAddress in link.sources
    }

internal fun Network.canBindDirect(link: DirectLink): Boolean = try {
    Socket(Proxy.NO_PROXY).use { bindSocket(it) }
    (link.sources.none { it is Inet4Address } ||
        localRoute(link, Os.inet_pton(OsConstants.AF_INET, "192.0.2.1")!!)) &&
        (!link.publicV6 || localRoute(link, Os.inet_pton(OsConstants.AF_INET6, "2001:db8::1")!!))
} catch (error: Exception) {
    TraceLog.fault("network", "bind_probe", error)
    false
}

// The callbacks are passive. No requestNetwork, cellular activation or process binding.
// Keep blocked state per request, since switching defaults can also lose a physical default.
internal class AndroidNetworkWatch(private val refresh: () -> Unit) {
    private var version = 0L
    private var default: Network? = null
    private var best: Network? = null
    private val physical = mutableSetOf<Network>()
    private var selected: Network? = null

    class Access(val version: Long, val default: Network?, val best: Network?, val physical: Set<Network>)

    @Synchronized fun access() = Access(version, default, best, physical.toSet())

    @Synchronized fun publish(access: Access, network: Network?, link: DirectLink?): Boolean {
        if (access.version != version) return false
        selected = network
        DirectSockets.publish(network, link)
        return true
    }

    private fun changed(revoke: Boolean = false) {
        version++
        if (revoke && selected != null) {
            selected = null
            DirectSockets.publish(null, null)
        }
        refresh()
    }

    private fun callback(isDefault: Boolean) = object : ConnectivityManager.NetworkCallback() {
        private fun accessChanged(network: Network, allowed: Boolean) = synchronized(this@AndroidNetworkWatch) {
            if (isDefault) {
                if (allowed) default = network else if (default == network) default = null
            } else {
                if (allowed) physical.add(network) else physical.remove(network)
            }
            changed(!allowed && (isDefault || network == selected))
        }

        // From API 29 wait for the explicit unblocked callback, including at startup.
        override fun onAvailable(network: Network) = accessChanged(network, Build.VERSION.SDK_INT < 29)
        override fun onBlockedStatusChanged(network: Network, blocked: Boolean) = accessChanged(network, !blocked)
        override fun onLost(network: Network) = accessChanged(network, false)

        override fun onLinkPropertiesChanged(network: Network, properties: LinkProperties) =
            synchronized(this@AndroidNetworkWatch) { changed() }

        override fun onCapabilitiesChanged(network: Network, caps: NetworkCapabilities) =
            synchronized(this@AndroidNetworkWatch) {
                changed(if (isDefault) !caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)
                    else network == selected && !caps.usablePhysical())
            }
    }

    fun register(cm: ConnectivityManager) {
        val request = NetworkRequest.Builder().addCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN)
        cm.registerDefaultNetworkCallback(callback(true))
        cm.registerNetworkCallback(request.build(), callback(false))
        if (Build.VERSION.SDK_INT >= 31) {
            val internet = request.addCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET).build()
            cm.registerBestMatchingNetworkCallback(internet, object : ConnectivityManager.NetworkCallback() {
                override fun onAvailable(network: Network) = synchronized(this@AndroidNetworkWatch) {
                    best = network
                    changed()
                }
                override fun onLost(network: Network) = synchronized(this@AndroidNetworkWatch) {
                    if (best == network) best = null
                    changed()
                }
            }, Handler(Looper.getMainLooper()))
        }
    }
}
