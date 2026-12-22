// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.network.presenceTrace
import io.github.blowingwind05.aurora.network.presenceOutcome
import io.github.blowingwind05.aurora.viewmodel.probeConcurrently
import io.github.blowingwind05.aurora.viewmodel.discoveryPollDelay
import io.github.blowingwind05.aurora.viewmodel.needsDiscoveryWarmup
import io.github.blowingwind05.aurora.model.AuroraDevice
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.runTest
import org.junit.Assert.*
import org.junit.Test

class DiscoveryTest {
    @Test fun lateHandshakeGetsOneShortProbeBeforeSlowPolling() = runTest {
        suspend fun replay(start: Long, firstReply: Boolean = false): List<Boolean> {
            val calls = mutableListOf<Boolean>()
            var now = start
            val result = io.github.blowingwind05.aurora.viewmodel.probeWithFinalRetry(true, 8000, { now }) { warm ->
                calls += warm
                now += if (warm) 2101 else 53
                if (firstReply || !warm) byteArrayOf(1) else null
            }
            if (calls.size == 2) assertNotNull(result)
            return calls
        }
        assertEquals(listOf(true, false), replay(7345))
        assertEquals(listOf(true), replay(7345, true))
        assertEquals(listOf(true), replay(2429))
        assertEquals(listOf(false), replay(8000))
    }

    @Test fun pathProbeRunsOnlyOncePerPeerAndNetwork() {
        val paths = io.github.blowingwind05.aurora.network.FirstPaths()
        assertTrue(paths.claim("pc", 0))
        assertFalse(paths.claim("pc", 0))
        assertTrue(paths.claim("mac", 0))
        assertTrue(paths.claim("pc", 1))
        assertFalse(paths.claim("pc", 0))
        assertFalse(paths.claim("pc", 1))
    }

    @Test fun lanVerificationOverlapsBroadcastWindow() = runTest {
        val replies = mutableListOf<Int>()
        io.github.blowingwind05.aurora.viewmodel.probeAsReceived<Int, Int>({ emit ->
            emit(1)
            delay(400)
            assertEquals(listOf(1), replies)
            emit(2)
            delay(300)
        }, { _, id -> delay(20); id }) { _, id -> replies += id }
        assertEquals(listOf(1, 2), replies)
    }

    @Test fun responderAndPhoneShareOnlyAnonymousProbeTag() {
        val request = "AURORA/PRESENCE/1".toByteArray() + byteArrayOf(1) + ByteArray(16) { 81 } + ByteArray(158)
        assertEquals("529418e5b5e2", presenceTrace(request))
        assertEquals("no_reply", presenceOutcome(null, false))
        assertEquals("reply", presenceOutcome(null, true))
        assertEquals("send_failed", presenceOutcome("write presence retry: private address", false))
        assertEquals("rpc_failed", presenceOutcome("private address", false))
    }

    @Test fun offlineCardsDoNotEndFastDiscovery() {
        val cached = AuroraDevice("pc", "PC", online = false, tailnetPeerId = "pc")
        val other = AuroraDevice("other", "Other", online = true)
        assertTrue(needsDiscoveryWarmup(listOf(cached), setOf("pc")))
        assertTrue(needsDiscoveryWarmup(listOf(cached, other), setOf("pc")))
        assertFalse(needsDiscoveryWarmup(listOf(cached, other), emptySet()))
        assertFalse(needsDiscoveryWarmup(listOf(cached.copy(online = true)), setOf("pc")))
    }

    @Test fun warmupIsShortAndRespectsInFlightProbes() {
        assertEquals(250L, discoveryPollDelay(true, false, false))
        assertEquals(800L, discoveryPollDelay(true, false, true))
        assertEquals(3000L, discoveryPollDelay(false, false, true))
        assertEquals(1000L, discoveryPollDelay(false, true, false))
    }

    @Test fun firstReplyDoesNotWaitForSlowOrMissingPeers() = runTest {
        val replies = mutableListOf<Int>()
        var active = 0
        var peak = 0
        val scan = launch {
            probeConcurrently((0..16).toList(), { _, id ->
                peak = maxOf(peak, ++active)
                delay(if (id == 3) 10L else 650L)
                active--
                id.takeIf { it == 3 || it == 0 }
            }) { _, id -> replies += id }
        }
        delay(50)
        assertEquals(listOf(3), replies)
        assertTrue(scan.isActive)
        scan.join()
        assertEquals(listOf(3, 0), replies)
        assertEquals(8, peak)
    }

    @Test fun cancelledAccountCannotPublishLateResults() = runTest {
        val replies = mutableListOf<Int>()
        val scan = launch {
            probeConcurrently(listOf(1, 2), { _, id -> delay(300); id }) { _, id -> replies += id }
        }
        delay(20)
        scan.cancel()
        scan.join()
        assertTrue(replies.isEmpty())
    }
}
