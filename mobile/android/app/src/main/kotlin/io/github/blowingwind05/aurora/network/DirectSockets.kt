// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.network

import android.net.Network
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import java.io.IOException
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
    private class Routes(val paths: Map<DirectLink, Path> = emptyMap(), val preferred: Long? = null) {
        val system = PeerSockets()
    }
    @Volatile private var current = Routes()
    val systemSockets get() = current.system
    private var generation = 0L

    // Even the unbound socket pool belongs to one default network.
    @Synchronized fun invalidate() {
        if (AuroraNative.isJniLoaded) AuroraNative.nativeAllowNetwork(0L, 0L)
        current = Routes()
    }

    @Synchronized fun publish(links: Map<Network, DirectLink>, preferred: Long?) {
        val old = current
        if (preferred == old.preferred && links.size == old.paths.size && old.paths.values.all { path ->
                links[path.network]?.let(path.link::samePath) == true
            }) return
        if (AuroraNative.isJniLoaded) AuroraNative.nativeAllowNetwork(0L, 0L)
        current = Routes(links.entries.associate { (net, link) -> link to Path(net, link, ++generation) }, preferred)
    }

    private fun route(host: String, relayPort: Int = 0): Path? {
        val snapshot = current
        val link = snapshot.paths.keys.forPeer(host, relayPort, snapshot.preferred) ?: return null
        val path = snapshot.paths.getValue(link)
        if (!path.link.canReach(host, relayPort, path.network::sourceFor)) return null
        return path.takeIf { snapshot === current }
    }

    fun streamHandle(host: String, relayPort: Int) = route(host, relayPort)?.link?.handle ?: 0L
    fun sockets(host: String): PeerSockets = route(host) ?: systemSockets
    fun isCurrent(sockets: PeerSockets) = current.let { sockets === it.system || it.paths.containsValue(sockets) }

    // A path ID is unique to the physical network and this generation of its routes.
    // A late launch may fall back, but must never follow a newer network handle.
    @Synchronized fun prepareMedia(id: Long, host: String, relay: Int) {
        val path = current.paths.values.firstOrNull { it.id == id && it.link.accepts(host, relay) }
        AuroraNative.nativeAllowNetwork(path?.id ?: 0L, path?.link?.handle ?: 0L)
    }

    fun bindProbe(socket: DatagramSocket, local: InetAddress?, broadcast: InetAddress) {
        if (local == null) return
        val path = current.paths.values.singleOrNull { path ->
            path.link.lan.any { it.local == local && it.target == broadcast }
        } ?: return
        try {
            if (path.network.sourceFor(broadcast) != local || !isCurrent(path)) return
            path.network.bindSocket(socket)
        } catch (error: Exception) {
            TraceLog.fault("network", "lan_bind_fallback", error)
        }
    }

    fun configure(builder: OkHttpClient.Builder, host: String) {
        builder.socketFactory(route(host)?.withFallback ?: systemSockets)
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
    internal open class PeerSockets(val id: Long = 0L) : SocketFactory() {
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

    // Only a failure before TCP connect permits a second attempt on the system path.
    internal class BindDenied : IOException("Peer socket could not be bound")

    private class Path(val network: Network, val link: DirectLink, id: Long) : PeerSockets(id) {
        // Non-pooled companion and session calls can fall back in place.
        val withFallback = object : PeerSockets() {
            override fun createSocket() = try {
                this@Path.createSocket()
            } catch (_: BindDenied) {
                super.createSocket()
            }
        }

        override fun createSocket(): Socket {
            if (!isCurrent(this)) throw BindDenied()
            val socket = super.createSocket()
            return try {
                network.bindSocket(socket)
                if (!isCurrent(this)) throw BindDenied()
                socket
            } catch (error: Exception) {
                socket.close()
                TraceLog.fault("network", "tcp_bind_fallback", error)
                throw BindDenied()
            }
        }
    }
}
