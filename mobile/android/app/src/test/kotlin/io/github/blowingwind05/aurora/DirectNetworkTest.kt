// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.RoutePolicy
import io.github.blowingwind05.aurora.network.*
import io.github.blowingwind05.aurora.network.PhysicalTransport.*
import io.github.blowingwind05.aurora.protocol.LanProbe
import java.io.IOException
import java.net.InetAddress
import kotlinx.serialization.json.*
import org.junit.Assert.*
import org.junit.Test

class DirectNetworkTest {
    private val local = InetAddress.getByAddress(byteArrayOf(10, 10, 10, 6))
    private val v6 = InetAddress.getByAddress(ByteArray(16).apply { this[0] = 0x20; this[1] = 1; this[15] = 1 })
    private val wifi = DirectLink(0x12345678cafed00dL, "wifi", "10.10.10.1", Wifi,
        LanProbe.plans(listOf(local to 24)), setOf(local, v6))
    private val cell = DirectLink(52, "cell", "", Cellular, emptyList(), setOf(v6))
    private val wired = DirectLink(71, "wired", "", Ethernet, wifi.lan, setOf(local))

    @Test fun inactiveOrBlockedDefaultsNeverProbeAndClearEveryField() {
        for ((vpn, allowed) in listOf(false to true, true to false)) {
            val choice = selectDirectNetwork(vpn, allowed, setOf(Wifi), wifi.handle, listOf(wifi)) {
                error("must not bind")
            }
            assertNull(choice.link)
            val json = buildJsonObject { choice.writeTo(this) }
            assertEquals(JsonPrimitive(0L), json["directNetworkHandle"])
            assertEquals(JsonPrimitive(""), json["directGateway"])
            assertEquals(JsonPrimitive(""), json["directInterface"])
        }
    }

    @Test fun snapshotPreservesOpaqueLongAndSystemDefault() {
        val choice = selectDirectNetwork(true, true, setOf(Wifi), cell.handle, listOf(cell, wifi)) { it === wifi }
        val json = buildJsonObject {
            put("defaultInterface", "vpn")
            put("defaultGateway", "")
            choice.writeTo(this)
        }
        assertEquals("vpn", json.getValue("defaultInterface").jsonPrimitive.content)
        assertEquals("", json.getValue("defaultGateway").jsonPrimitive.content)
        assertEquals(wifi.handle, json.getValue("directNetworkHandle").jsonPrimitive.long)
        assertFalse(json.getValue("directNetworkHandle").jsonPrimitive.isString)
        assertEquals("wifi", json.getValue("directInterface").jsonPrimitive.content)
        assertEquals(wifi.gateway, json.getValue("directGateway").jsonPrimitive.content)
    }

    @Test fun prefersActualTransportAndDoesNotGuessOrWakeCellular() {
        fun pick(hints: Set<PhysicalTransport>, best: DirectLink?, vararg links: DirectLink) =
            selectDirectNetwork(true, true, hints, best?.handle, links.toList()) { true }.link
        assertSame(wifi, pick(setOf(Wifi, Cellular), wifi, cell, wifi))
        assertSame(cell, pick(setOf(Cellular), wifi, wifi, cell))
        assertSame(wired, pick(setOf(Ethernet), null, cell, wired))
        assertNull(pick(setOf(Wifi), null, cell, wired))
        assertNull(pick(setOf(Wifi, Cellular), null, cell))
        assertNull(pick(emptySet(), cell, cell, wifi))
        assertNull(pick(emptySet(), null, cell))
        assertNull(pick(emptySet(), null, wired, wifi))
        assertSame(wifi, pick(emptySet(), wifi, cell, wifi))
        assertNull(pick(setOf(Wifi), wifi))
        val lost = DirectLink(wifi.handle, wifi.name, wifi.gateway, Wifi, wifi.lan, emptySet())
        assertNull(pick(setOf(Wifi), wifi, lost))
    }

    @Test fun bindDenialDoesNotTryOtherLinks() {
        val probes = mutableListOf<DirectLink>()
        val choice = selectDirectNetwork(true, true, setOf(Wifi, Cellular), wifi.handle, listOf(wifi, cell)) {
            probes += it
            false
        }
        assertEquals(DirectDecision.BindFailed, choice.decision)
        assertNull(choice.link)
        assertEquals(listOf(wifi), probes)
    }

    @Test fun cellularFastPathRequiresPositiveSelectionAndNoConcurrentLan() {
        assertTrue(cellularDiscovery(true, null, false))
        assertTrue(cellularDiscovery(false, cell, false))
        assertFalse(cellularDiscovery(false, cell, true))
        assertFalse(cellularDiscovery(false, wifi, false))
        assertFalse(cellularDiscovery(false, null, false))
    }

    @Test fun onlyOnLinkPeersAndPublicV6CanUseDirectSockets() {
        assertTrue(wifi.accepts("10.10.10.7"))
        assertTrue(wifi.accepts("[2001:db8::8]"))
        assertTrue(cell.accepts("2001:db8::8"))
        assertFalse(wired.accepts("2001:db8::8"))
        assertFalse(cell.accepts("10.10.10.7"))
        for (host in listOf("10.10.10.7", "2001:db8::8")) assertFalse(wifi.accepts(host, 50000))
        for (host in listOf("10.10.10.0", "10.10.10.6", "10.10.10.255", "10.10.11.2", "10.10.10.07",
            "1.1.1.1", "localhost", "example.org", "127.0.0.1", "::1", "::ffff:10.10.10.7",
            "100.64.0.1", "100.100.100.100", "fd7a:115c:a1e0::1234", "fe80::1%wlan0", "fd00::2",
            "198.18.0.1", "198.19.255.254", "2001:db8::3%vpn", "2001:db8::2\u0000evil"))
            assertFalse(host, wifi.accepts(host))
        assertFalse(RoutePolicy.hasIpv6Route("[::1]"))
        assertEquals(0L, DirectSockets.streamHandle("10.10.10.7", 0))
    }

    @Test fun udpSourceChecksArePerPeerAndPerFamily() {
        val lan = "10.10.10.7"
        val peer6 = "2001:db8::8"
        fun route(destination: InetAddress): InetAddress {
            if (destination.address.size == 16) throw IOException("IPv6 unavailable")
            return local
        }
        assertFalse(wifi.canReach(peer6, 0, ::route))
        assertTrue(wifi.canReach(lan, 0, ::route))
        assertFalse(wifi.canReach(lan, 0) { v6 })
        assertFalse(wifi.canReach(peer6, 0) { local })
        assertFalse(wifi.canReach(lan, 0) { throw SecurityException() })
        assertTrue(wifi.canReach("[$peer6]", 0) { v6 })
        assertFalse(wifi.canReach(peer6, 0) { InetAddress.getByName("2001:db8::1") })
        val other = InetAddress.getByName("192.168.100.1")
        val dual = DirectLink(wifi.handle, wifi.name, wifi.gateway, Wifi,
            wifi.lan + LanProbe.plans(listOf(other to 24)), wifi.sources + other)
        assertFalse(dual.canReach(lan, 0) { other })
        assertTrue(dual.canReach("192.168.100.7", 0) { other })
        for (excluded in listOf("127.0.0.1", "::1", "example.org", "100.64.0.1",
            "198.18.1.1", "fd7a:115c:a1e0::1", "10.10.11.1", "2001::1::2")) {
            assertFalse(wifi.canReach(excluded, 0) { fail("unexpected probe"); local })
        }
        assertFalse(wifi.canReach(lan, 5555) { fail("relay was probed"); local })
    }

    @Test fun sameHandleDoesNotImplySameRoute() {
        val ip = InetAddress.getByName("10.10.10.200")
        fun link(prefix: Int, handle: Long = wifi.handle, gateway: String = wifi.gateway,
                 sources: Set<InetAddress> = setOf(ip, v6)) =
            DirectLink(handle, wifi.name, gateway, Wifi, LanProbe.plans(listOf(ip to prefix)), sources)
        val first = link(24)
        assertTrue(first.samePath(link(24, sources = setOf(v6, ip))))
        assertFalse(first.samePath(link(24, handle = 37)))
        assertFalse(first.samePath(link(24, gateway = "10.10.10.2")))
        assertFalse(first.samePath(link(24, sources = setOf(ip))))
        // Both networks have the same source and broadcast; the peer range changed.
        assertFalse(first.samePath(link(25)))
        assertTrue(first.accepts("10.10.10.7"))
        assertFalse(link(25).accepts("10.10.10.7"))
    }

    @Test fun lanOnlyWifiAndCellularPublicV6AreIndependent() {
        val onlyLan = DirectLink(83, "local", "", Wifi, wifi.lan, emptySet())
        val paths = listOf(cell, onlyLan)
        assertSame(onlyLan, paths.forPeer("10.10.10.8", 0, cell.handle))
        assertSame(cell, paths.forPeer("2001:db8::7", 0, cell.handle))
        assertNull(paths.forPeer("2001:db8::7", 0, onlyLan.handle))
        assertNull(paths.forPeer("10.10.10.8", 4567, cell.handle))
        assertNull(paths.forPeer("10.10.11.8", 0, cell.handle))
        assertNull((paths + wired).forPeer("10.10.10.8", 0, cell.handle))
        assertNull(paths.forPeer("2001:db8::7", 0, null))
        assertTrue(onlyLan.canReach("10.10.10.8", 0) { local })
        assertFalse(onlyLan.canReach("10.10.10.8", 0) { throw SecurityException() })
        assertFalse(onlyLan.canReach("2001:db8::7", 0) { v6 })
    }

    @Test fun mediaBindingReportsActualSocketOutcomes() {
        assertEquals("system", mediaBinding(false, 0))
        assertEquals("unobserved", mediaBinding(true, 0))
        assertEquals("physical", mediaBinding(true, 1))
        assertEquals("system_fallback", mediaBinding(true, 2))
        assertEquals("mixed", mediaBinding(true, 3))
    }

    @Test fun tunnelAndFakeDnsSubnetsCannotSupplyLanProbes() {
        for (address in listOf("198.18.0.1", "198.19.255.254", "100.64.0.1", "100.100.100.100")) {
            val plan = LanProbe.plans(listOf(InetAddress.getByName(address) to 24)).single()
            assertNull(plan.local)
            assertFalse(plan.accepts(InetAddress.getByName(address)))
        }
    }

    @Test fun udpDiagnosticsOnlyAcceptStateChangesFromTheAllowlist() {
        val log = UdpEgressLog()
        assertEquals("bound", log.change(JsonPrimitive("bound")))
        for (value in listOf(null, JsonNull, JsonPrimitive(false), JsonPrimitive("unexpected"),
            JsonPrimitive("192.0.2.1"), JsonArray(emptyList()), JsonPrimitive("bound")))
            assertNull(log.change(value))
        assertEquals("system_fallback", log.change(JsonPrimitive("system_fallback")))
        assertNull(log.change(JsonPrimitive("system_fallback")))
        assertEquals("bound", log.change(JsonPrimitive("bound")))
    }
}
