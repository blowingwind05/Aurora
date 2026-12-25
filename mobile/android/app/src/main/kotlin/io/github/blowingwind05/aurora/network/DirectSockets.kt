// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.network

import android.net.Network
import android.system.Os
import android.system.OsConstants
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import java.net.DatagramSocket
import java.net.HttpURLConnection
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Proxy
import java.net.Socket
import java.net.URL
import java.net.URLConnection
import javax.net.SocketFactory
import okhttp3.OkHttpClient

// Only Aurora's discovery, streaming and companion clients opt in. No process or resolver changes.
internal object DirectSockets {
    @Volatile private var current: Path? = null
    private val systemSockets = PeerSockets()

    fun publish(network: Network?, link: DirectLink?) {
        val next = if (network != null && link != null) Path(network, link) else null
        if (AuroraNative.isJniLoaded) AuroraNative.nativeAllowNetwork(next?.link?.handle ?: 0L)
        current = next
    }

    private fun route(host: String, relayPort: Int = 0): Path? {
        val path = current ?: return null
        if (!path.link.accepts(host, relayPort)) return null
        if (':' in host) {
            val ip = Os.inet_pton(OsConstants.AF_INET6, host.removeSurrounding("[", "]")) ?: return null
            if (!runCatching { path.network.localRoute(path.link, ip) }.getOrDefault(false)) return null
        }
        return path.takeIf { it === current }
    }

    fun streamHandle(host: String, relayPort: Int) = route(host, relayPort)?.link?.handle ?: 0L

    fun bindProbe(socket: DatagramSocket, local: InetAddress?, broadcast: InetAddress) {
        val path = current ?: return
        if (local == null || path.link.lan.none { it.local == local && it.target == broadcast }) return
        try {
            path.network.bindSocket(socket)
        } catch (error: Exception) {
            TraceLog.fault("network", "lan_bind_fallback", error)
        }
    }

    fun configure(builder: OkHttpClient.Builder, host: String) {
        builder.socketFactory(route(host) ?: systemSockets)
    }

    fun open(url: URL, proxy: Proxy? = null): URLConnection {
        val path = route(url.host)
        if (path != null) {
            try {
                return (path.network.openConnection(url, Proxy.NO_PROXY) as HttpURLConnection).apply {
                    instanceFollowRedirects = false
                }
            } catch (error: Exception) {
                TraceLog.fault("network", "open_fallback", error)
            }
        }
        // Only fall back before writing anything. Never replay a launch or a control request.
        return if (proxy == null) url.openConnection() else url.openConnection(proxy)
    }

    // OkHttp's explicit HTTP proxy policy does not suppress a JVM SOCKS proxy on Socket().
    // This factory is scoped to Aurora peer clients which already specify Proxy.NO_PROXY.
    private open class PeerSockets : SocketFactory() {
        override fun createSocket() = Socket(Proxy.NO_PROXY)
        override fun createSocket(host: String, port: Int) = connect(InetSocketAddress(host, port))
        override fun createSocket(host: String, port: Int, local: InetAddress?, localPort: Int) =
            connect(InetSocketAddress(host, port), InetSocketAddress(local, localPort))
        override fun createSocket(host: InetAddress, port: Int) = connect(InetSocketAddress(host, port))
        override fun createSocket(host: InetAddress, port: Int, local: InetAddress?, localPort: Int) =
            connect(InetSocketAddress(host, port), InetSocketAddress(local, localPort))

        private fun connect(remote: InetSocketAddress, local: InetSocketAddress? = null): Socket {
            val socket = createSocket()
            try {
                if (local != null) socket.bind(local)
                socket.connect(remote)
                return socket
            } catch (error: Exception) {
                socket.close()
                throw error
            }
        }
    }

    // Keep one factory per selection so pooled TLS connections cannot cross a network change.
    private class Path(val network: Network, val link: DirectLink) : PeerSockets() {
        override fun createSocket(): Socket {
            val socket = super.createSocket()
            if (current !== this) return socket
            return try {
                network.bindSocket(socket)
                socket
            } catch (error: Exception) {
                socket.close()
                TraceLog.fault("network", "tcp_bind_fallback", error)
                super.createSocket()
            }
        }
    }
}
