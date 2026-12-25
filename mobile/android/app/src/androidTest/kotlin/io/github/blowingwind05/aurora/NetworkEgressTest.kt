// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import android.app.Application
import android.content.Context
import android.net.ConnectivityManager
import android.net.LinkProperties
import android.net.NetworkCapabilities
import android.os.Bundle
import android.os.ParcelFileDescriptor
import androidx.test.filters.SdkSuppress
import androidx.test.platform.app.InstrumentationRegistry
import androidx.test.runner.AndroidJUnitRunner
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.network.*
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.InetSocketAddress
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit
import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Test

// Build :app:assembleDebugAndroidTest -PauroraEgressTests=true, then run:
// adb shell am instrument -w io.github.blowingwind05.aurora.test/io.github.blowingwind05.aurora.NetworkEgressRunner
// Do not launch an Activity or start the normal Application's network services.
class NetworkEgressRunner : AndroidJUnitRunner() {
    override fun newApplication(cl: ClassLoader, name: String, context: Context): Application =
        super.newApplication(cl, Application::class.java.name, context)

    override fun onCreate(arguments: Bundle) {
        arguments.putString("class", NetworkEgressTest::class.java.name)
        super.onCreate(arguments)
    }
}

class NetworkEgressTest {
    private external fun bindMediaProbe(path: Long, fd: Int): Boolean
    private val runner get() = InstrumentationRegistry.getInstrumentation()

    @Test @SdkSuppress(minSdkVersion = 29)
    fun dnsChangesAloneDoNotMoveSockets() {
        val servers = listOf("192.0.2.1", "192.0.2.2").map(InetAddress::getByName)
        val a = LinkProperties().apply { interfaceName = "test"; setDnsServers(servers) }
        val b = LinkProperties().apply { interfaceName = "test"; setDnsServers(servers.reversed()) }
        assertTrue(a.sameRoutes(b))
        b.interfaceName = "other"
        assertFalse(a.sameRoutes(b))
    }

    @Test fun loopbackAndRelayNeverBind() {
        assertTrue(AuroraNative.isJniLoaded)
        for (host in listOf("127.0.0.1", "::1", "100.64.0.1", "fd7a:115c:a1e0::1")) {
            assertEquals(0L, DirectSockets.sockets(host).id)
            assertEquals(0L, DirectSockets.streamHandle(host, 0))
        }
        assertEquals(0L, DirectSockets.streamHandle("2001:db8::1", 49100))
    }

    @Test fun checkDefaultLinkWithoutSendingPayload() {
        // Only the test-only process may change the in-memory candidate set.
        assumeTrue(runner is NetworkEgressRunner)
        val cm = runner.targetContext.getSystemService(ConnectivityManager::class.java)!!
        val before = cm.boundNetworkForProcess
        val network = cm.activeNetwork
        val caps = network?.let(cm::getNetworkCapabilities)
        val properties = network?.let(cm::getLinkProperties)
        if (network == null || caps == null || properties == null) skip("no_network_not_measured")
        try {
            if (caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) {
                // Never publish a synthetic candidate behind a VPN. Use the app's
                // passive callbacks, including the per-network blocked state.
                val changes = LinkedBlockingQueue<Unit>()
                val watch = AndroidNetworkWatch { changes.offer(Unit) }
                watch.register(cm)
                changes.poll(2, TimeUnit.SECONDS)
                repeat(8) {
                    changes.clear()
                    changes.poll(100, TimeUnit.MILLISECONDS)
                }
                val access = watch.access()
                if (access.default != network || cm.activeNetwork != network ||
                    !watch.publish(access, null, null)) skip("vpn_not_measured")
                var measured = false
                for (net in access.physical) {
                    val c = cm.getNetworkCapabilities(net) ?: continue
                    val lp = cm.getLinkProperties(net) ?: continue
                    val candidate = net.streamingLink(c, lp) ?: continue
                    if (probe(candidate)) measured = true
                }
                if (!measured) skip("vpn_not_measured")
                return
            }
            // Exercise a real socket on the current system default, even without a VPN.
            val link = network.streamingLink(caps, properties) ?: skip("no_eligible_link_not_measured")
            DirectSockets.publish(mapOf(network to link), link.handle)
            val sockets = DirectSockets.systemSockets
            DirectSockets.publish(mapOf(network to link), link.handle)
            assertSame(sockets, DirectSockets.systemSockets)
            if (!probe(link)) skip("default_not_measured")
            DirectSockets.invalidate()
            DirectSockets.publish(mapOf(network to link), link.handle)
            assertFalse(DirectSockets.isCurrent(sockets))
        } finally {
            DirectSockets.invalidate()
            assertTrue(cm.boundNetworkForProcess == before)
        }
    }

    private fun probe(link: DirectLink): Boolean {
        val lan = link.gateway.takeIf { link.accepts(it) } ?: link.lan.firstNotNullOfOrNull { probe ->
            val bytes = probe.local!!.address.clone()
            bytes[3] = (bytes[3].toInt() xor 1).toByte()
            InetAddress.getByAddress(bytes).hostAddress?.takeIf { link.accepts(it) }
        }
        val v4 = lan != null && checkPeer(link, lan, "lan")
        val v6 = link.publicV6 && checkPeer(link, "2001:db8::1", "v6")
        return v4 || v6
    }

    // Only UDP connect/getsockname and an unconnected TCP socket. Never send or log addresses.
    private fun checkPeer(link: DirectLink, host: String, family: String): Boolean {
        val factory = DirectSockets.sockets(host)
        if (factory.id == 0L || DirectSockets.streamHandle(host, 0) != link.handle) {
            report("${family}_not_measured")
            return false
        }
        assertSame(factory, DirectSockets.sockets(host))
        try {
            factory.createSocket().use { assertFalse(it.isConnected) }
        } catch (_: DirectSockets.BindDenied) {
            report("${family}_bind_denied")
            return false
        }
        DirectSockets.prepareMedia(factory.id, host, 0)
        val peer = requireNotNull(link.destination(host))
        DatagramSocket(null).use { udp ->
            ParcelFileDescriptor.fromDatagramSocket(udp).use { assertTrue(bindMediaProbe(factory.id, it.fd)) }
            udp.connect(InetSocketAddress(peer, AuroraNative.GAMESTREAM_HTTPS_PORT))
            assertTrue(link.matchesSource(peer, udp.localAddress))
        }
        DirectSockets.prepareMedia(factory.id, host, 49100)
        DatagramSocket(null).use { udp ->
            ParcelFileDescriptor.fromDatagramSocket(udp).use { assertFalse(bindMediaProbe(factory.id, it.fd)) }
        }
        report("${family}_physical")
        return true
    }

    private fun skip(reason: String): Nothing {
        report(reason)
        throw org.junit.AssumptionViolatedException(reason)
    }

    private fun report(result: String) {
        runner.sendStatus(0, Bundle().apply { putString("stream", "egress=$result\n") })
    }
}
