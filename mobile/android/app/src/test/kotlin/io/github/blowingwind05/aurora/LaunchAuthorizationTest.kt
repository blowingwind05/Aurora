// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import io.github.blowingwind05.aurora.model.ConnectingDesktop
import io.github.blowingwind05.aurora.model.ConnectionPhase
import io.github.blowingwind05.aurora.protocol.AuroraProtocolClient
import io.github.blowingwind05.aurora.protocol.PlaybackRoute
import kotlinx.coroutines.*
import kotlinx.coroutines.test.*
import org.junit.Assert.*
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class LaunchAuthorizationTest {
    private val pin = "ab".repeat(32)
    private val grant = AuroraProtocolClient.GrantExchangeResult(true, pin, listOf("2001:db8::1"))
    private val info = requireNotNull(AuroraProtocolClient.parseServerInfoXml(
        "<root status_code='200'><uniqueid>PC</uniqueid><hostname>PC</hostname><appversion/><PairStatus>1</PairStatus></root>".toByteArray(),
        48989, 48984, 1))
    private val paired = LaunchProbe.Received(info)
    private val calls = mutableListOf<String>()

    private suspend fun attempt(saved: String?, vararg replies: LaunchProbe,
                                known: String? = null, stored: String? = null,
                                exchange: AuroraProtocolClient.GrantExchangeResult = grant): LaunchAuthorization? {
        val responses = replies.iterator()
        return authorizeLaunch(saved, known, { true }, { stored }, {
            calls += "grant"
            exchange
        }) {
            assertEquals(pin, it)
            calls += "https"
            responses.next()
        }
    }

    @Test fun onlyInitialReceptionKeepsTheConnectionScreenAfterLaunch() {
        val start = ConnectingDesktop("PC")
        assertEquals(ConnectionPhase.Route, start.phase)
        assertEquals(listOf("正在选择线路…", "正在验证设备…", "正在启动远程桌面…", "正在接收画面…"),
            ConnectionPhase.entries.map { it.label })
        for (phase in ConnectionPhase.entries) {
            val pending = start.copy(phase = phase)
            assertNull(pending.afterPreparation(false))
            assertEquals(pending.takeIf { phase == ConnectionPhase.Receive }, pending.afterPreparation(true))
        }
    }

    @Test fun firstGrantLearnsServerIdAndReusesTheVerifiedSnapshot() = runTest {
        val result = requireNotNull(attempt(null, paired))
        assertSame(info, result.info)
        assertEquals(grant.publicIpv6Candidates, result.grant?.addresses)
        assertEquals(listOf("grant", "https"), calls)
    }

    @Test fun pairedNeedsOnlyOneProbe() = runTest {
        assertSame(info, attempt(pin, paired, known = "pc")?.info)
        assertEquals(listOf("https"), calls)
    }

    @Test fun onlyExplicitDenialRenewsOnce() = runTest {
        for (denial in listOf(LaunchProbe.Unauthorized, LaunchProbe.Received(info.copy(paired = false)))) {
            calls.clear()
            assertSame(info, attempt(pin, denial, paired)?.info)
            assertEquals(listOf("https", "grant", "https"), calls)
            calls.clear()
            assertNull(attempt(pin, denial, denial))
            assertEquals(3, calls.size)
        }
    }

    @Test fun failuresCannotReplaceBindings() = runTest {
        assertNull(attempt(pin, LaunchProbe.Unreachable))
        assertNull(attempt(pin, LaunchProbe.Mismatch))
        assertNull(attempt(pin, paired, known = "wrong"))
        assertNull(attempt(pin, paired, stored = "cd".repeat(32)))
        assertFalse("grant" in calls)
        assertNull(attempt(pin, LaunchProbe.Unauthorized, exchange = grant.copy(hostCertSha256Hex = "cd".repeat(32))))
        assertEquals("grant", calls.last())
    }

    @Test fun onlyWellFormedAuthorizationResponsesCount() {
        for (status in listOf("401", "403", "500", "200")) {
            var denied = false
            val body = "<root status_code='$status'><uniqueid>PC</uniqueid><hostname>PC</hostname><appversion/><PairStatus>oops</PairStatus></root>"
            assertNull(AuroraProtocolClient.parseServerInfoXml(body.toByteArray(), 48989, 48984, 1) { denied = true })
            assertEquals(status == "401", denied)
        }
    }

    private val lan = PlaybackEndpoint(PlaybackRoute(1, "192.168.1.2"), "192.168.1.2", 48984)
    private val mesh = PlaybackEndpoint(PlaybackRoute(2, "100.64.1.2"), "127.0.0.1", 0)

    @Test fun slowDirectIsCancelledAndFastDirectAvoidsRelay() = runTest {
        var cancelled = false
        val winner = raceLaunchRoutes(listOf(lan, mesh)) {
            if (it == lan) try { awaitCancellation() } finally { cancelled = true }
            paired
        }
        assertEquals(mesh, winner?.first)
        assertEquals(120L, currentTime)
        assertTrue(cancelled)
        assertEquals(lan, raceLaunchRoutes(listOf(lan, mesh)) {
            assertEquals(lan, it)
            paired
        }?.first)
        assertEquals(mesh, raceLaunchRoutes(listOf(lan, mesh)) {
            if (it == lan) LaunchProbe.Unreachable else paired
        }?.first)
        assertEquals(120L, currentTime)
        assertEquals(LaunchProbe.Mismatch, raceLaunchRoutes(listOf(lan, mesh)) {
            assertEquals(lan, it)
            LaunchProbe.Mismatch
        }?.second)
    }
}
