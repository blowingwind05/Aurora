// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.RouteKindLabel
import io.github.blowingwind05.aurora.protocol.LanProbe
import io.github.blowingwind05.aurora.ui.screens.streamPathBadge
import java.net.InetAddress
import org.junit.Assert.*
import org.junit.Test

class PresenceNetworkTest {
    private fun ip(text: String) = InetAddress.getByAddress(text.split('.').map { it.toInt().toByte() }.toByteArray())

    @Test fun statesAndLiteralAddressesUseSharedJni() {
        listOf("unknown", "NoState", "Stopped", "NeedsLogin", "NeedsMachineAuth", "Running")
            .forEachIndexed { value, name -> assertEquals(value, AuroraNative.tailnetState(name)) }
        assertEquals(1, AuroraNative.tailnetState("Starting"))
        assertEquals(0, AuroraNative.tailnetState("RunningX"))
        assertEquals(0, AuroraNative.addressKind(ByteArray(5)))
        assertEquals(4, AuroraNative.addressKind(ByteArray(16).also { it[0] = 0x20 }))
        assertEquals(2, AuroraNative.addressKind(ip("100.64.0.1").address))
        assertEquals(3, AuroraNative.addressKind(ip("100.100.100.100").address))
        assertEquals("IPv6", streamPathBadge(RouteKindLabel.LanDirect, "[2001:db8::1]"))
        for (host in listOf("2001:hostname", "2001::1::1", "example.org", "fd00::1", "[2001::1")) {
            assertEquals("局域网", streamPathBadge(RouteKindLabel.LanDirect, host))
        }
    }

    @Test fun probesOnlyAcceptTheirOwnSubnet() {
        val (wide, narrow) = LanProbe.plans(listOf(ip("192.168.17.3") to 20, ip("10.1.2.132") to 26))
        assertEquals(ip("192.168.31.255"), wide.target)
        assertEquals(ip("10.1.2.191"), narrow.target)
        assertTrue(wide.accepts(ip("192.168.30.255")))
        assertTrue(narrow.accepts(ip("10.1.2.190")))
        for (peer in listOf("192.168.17.3", "192.168.16.0", "192.168.31.255", "192.168.32.1", "10.1.2.190"))
            assertFalse(wide.accepts(ip(peer)))
    }

    @Test fun fallbackStillAcceptsLanButNeverTailnet() {
        val plans = LanProbe.plans(listOf(ip("100.64.0.1") to 10, ip("10.0.0.1") to 31, ip("10.0.0.2") to -1))
        val fallback = plans.single()
        assertNull(fallback.local)
        assertEquals(ip("255.255.255.255"), fallback.target)
        assertTrue(fallback.accepts(ip("192.168.1.20")))
        for (peer in listOf("100.64.0.1", "100.100.100.100", "127.0.0.1", "255.255.255.255"))
            assertFalse(fallback.accepts(ip(peer)))
    }
}
