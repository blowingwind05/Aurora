// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.network.DirectSockets
import java.io.IOException
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.Inet4Address
import java.net.InetAddress
import java.net.NetworkInterface
import java.net.SocketTimeoutException
import java.nio.ByteBuffer
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.isActive

private fun ipv4(value: Int) = InetAddress.getByAddress(ByteBuffer.allocate(4).putInt(value).array())

internal class LanProbe private constructor(val local: InetAddress?, val target: InetAddress, private val mask: Int) {
    fun accepts(peer: InetAddress): Boolean {
        if (peer !is Inet4Address) return false
        // Limited broadcast is only used when Android exposes no usable subnet.
        if (local == null) return AuroraNative.addressKind(peer.address) == AuroraNative.LAN_V4
        return AuroraNative.lanContains(ByteBuffer.wrap(local.address).int, mask, ByteBuffer.wrap(peer.address).int)
    }

    companion object {
        fun plans(addresses: List<Pair<InetAddress, Int>>): List<LanProbe> = addresses.distinct().mapNotNull { (ip, prefix) ->
            if (ip !is Inet4Address || prefix !in 1..32) return@mapNotNull null
            val mask = -1 shl (32 - prefix)
            val broadcast = AuroraNative.lanBroadcast(ByteBuffer.wrap(ip.address).int, mask)
            if (broadcast == 0) null else LanProbe(ip, ipv4(broadcast), mask)
        }.ifEmpty { listOf(LanProbe(null, ipv4(-1), 0)) }
    }
}

private fun activeLinks() = buildList<Pair<InetAddress, Int>> {
    runCatching {
        for (link in NetworkInterface.getNetworkInterfaces()?.toList().orEmpty()) {
            runCatching {
                if (link.isUp && !link.isLoopback) {
                    for (entry in link.interfaceAddresses) add(entry.address to entry.networkPrefixLength.toInt())
                }
            }
        }
    }
}

// Separate source sockets keep each reply tied to the subnet that sent the request.
internal suspend fun <T : Any> scanLanReplies(
    request: ByteArray, timeoutMs: Int, onHit: suspend (T) -> Unit = {}, decode: (String, ByteArray) -> T?,
): List<T> = coroutineScope {
    val links = activeLinks()
    val probes = LanProbe.plans(links)
    probes.map { probe ->
        async {
            val hits = linkedMapOf<String, T>()
            try {
                DatagramSocket(0, probe.local).use { socket ->
                    DirectSockets.bindProbe(socket, probe.local, probe.target)
                    socket.broadcast = true
                    socket.send(DatagramPacket(request, request.size, probe.target, AuroraNative.PRESENCE_PORT))
                    val start = System.nanoTime()
                    val buffer = ByteArray(AuroraNative.PRESENCE_PACKET_SIZE + 1)
                    while (isActive && hits.size < 128) {
                        val remaining = timeoutMs - (System.nanoTime() - start) / 1_000_000
                        if (remaining <= 0) break
                        socket.soTimeout = minOf(remaining, 150L).toInt()
                        val packet = DatagramPacket(buffer, buffer.size)
                        try {
                            socket.receive(packet)
                        } catch (_: SocketTimeoutException) {
                            continue
                        }
                        if (packet.length != AuroraNative.PRESENCE_PACKET_SIZE || !probe.accepts(packet.address)) continue
                        val source = packet.address.hostAddress ?: continue
                        if (links.any { it.first == packet.address }) continue
                        if (source in hits) continue
                        val hit = decode(source, buffer.copyOf(packet.length)) ?: continue
                        hits[source] = hit
                        onHit(hit)
                    }
                }
            } catch (_: IOException) {
                // An interface can disappear during a scan. Keep other probes and replies.
            } catch (_: SecurityException) {
                // Android can restrict individual interfaces.
            }
            hits.values.toList()
        }
    }.awaitAll().flatten()
}
