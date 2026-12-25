// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.RoutePolicy
import io.github.blowingwind05.aurora.network.*
import io.github.blowingwind05.aurora.network.PhysicalTransport.*
import io.github.blowingwind05.aurora.protocol.LanProbe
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
