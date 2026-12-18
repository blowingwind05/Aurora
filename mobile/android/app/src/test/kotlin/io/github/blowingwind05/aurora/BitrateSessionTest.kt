// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.HostStreamProfile
import io.github.blowingwind05.aurora.protocol.BitrateSession
import kotlinx.coroutines.*
import kotlinx.coroutines.test.*
import org.junit.Assert.*
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class BitrateSessionTest {
    private val token = "abcdef0123456789abcdef0123456789"
    private val status = "status $token 20000 16000 25000 4".toByteArray()
    private val stream = ActiveStreamSession(AuroraDevice("host", "Host", online = true),
        HostStreamProfile("host", bitrateOverrideKbps = 20000), "127.0.0.1", 55000, streamEpoch = 1)

    @Test fun noEngineIsInert() {
        assertFalse(AuroraNative.isJniLoaded)
        assertEquals(0, AuroraNative.adaptiveTarget(null, 20000))
        AuroraNative.adaptiveReset()
        AuroraNative.videoDecoded(5000)
    }

    @Test fun holdsRawRevisionUntilWriteAndDiscardsItEvenOnFailure() = runTest {
        val requests = mutableListOf<String>()
        val samples = mutableListOf<ByteArray?>()
        val session = BitrateSession(this, { stream }, { query ->
            requests += query
            if (query == "action=status") status else "rejected".toByteArray()
        }, { raw, ceiling ->
            assertEquals(20000, ceiling)
            samples += raw
            when (samples.size) { 1 -> -1; 3 -> 12000; else -> 0 }
        }, { fail("automatic reset") })
        session.start()
        advanceTimeBy(4500)
        session.close()
        assertEquals(listOf(null, status, status, null), samples)
        assertEquals(listOf("action=status", "action=set&session=$token&revision=4&kbps=12000"), requests)
    }

    @Test fun pendingWriteReconcilesWithoutRepostingOrChangingCeiling() = runTest {
        val requests = mutableListOf<String>()
        val samples = mutableListOf<ByteArray?>()
        val session = BitrateSession(this, { stream }, { query ->
            requests += query
            when (requests.size) {
                1 -> status
                2 -> "pending".toByteArray()
                else -> "status $token 12000 11900 25000 5".toByteArray()
            }
        }, { raw, ceiling ->
            assertEquals(20000, ceiling)
            samples += raw
            when (samples.size) {
                1 -> -1
                2 -> 12000
                else -> 0
            }
        }, { fail("automatic reset") })
        session.start()
        advanceTimeBy(5000)
        session.close()
        assertTrue(samples.size >= 3)
        assertSame(status, samples[1])
        assertNull(samples[2])
        assertEquals(listOf("action=status", "action=set&session=$token&revision=4&kbps=12000",
            "action=status"), requests)
    }

    @Test fun manualPreemptsLateReadAndOnlyConfirmationChangesCeiling() = runTest {
        var active = stream
        var resets = 0
        val ceilings = mutableListOf<Int>()
        val requests = mutableListOf<String>()
        val session = BitrateSession(this, { active }, { query ->
            requests += query
            if (requests.size == 1) withContext(NonCancellable) { delay(600) }
            if (query == "action=status") status else "applied $token 15000 14900 25000 5".toByteArray()
        }, { raw, ceiling ->
            assertNull(raw)
            ceilings += ceiling
            if (ceilings.size == 1) -1 else 0
        }, { resets++ })
        session.start()
        advanceTimeBy(1100)
        active = active.copy(pendingBitrateKbps = 15000)
        session.adjust(15000) { before, applied ->
            assertEquals(15000, applied)
            active = before.copy(pendingBitrateKbps = null, metrics = before.metrics.copy(bitrateKbps = applied!!))
        }
        advanceTimeBy(400)
        assertEquals(1, requests.size)
        advanceTimeBy(1200)
        session.close()
        assertEquals(1, resets)
        assertEquals(listOf(20000, 15000), ceilings)
        assertEquals(listOf("action=status", "action=status", "action=set&session=$token&revision=4&kbps=15000"), requests)
    }

    @Test fun retiredWriteCannotConfirmOrResumePolling() = runTest {
        val active = stream.copy(pendingBitrateKbps = 15000)
        val requests = mutableListOf<String>()
        val session = BitrateSession(this, { active }, { query ->
            requests += query
            if (query == "action=status") status else withContext(NonCancellable) {
                delay(500)
                "applied $token 15000 14900 25000 5".toByteArray()
            }
        }, { _, _ -> error("retired") }, {})
        session.adjust(15000) { _, _ -> fail("late confirmation") }
        advanceTimeBy(300)
        session.close()
        advanceUntilIdle()
        assertEquals(2, requests.size)
    }

    @Test fun skipsBusyAndWatchOnlyAndStopsWithEpoch() = runTest {
        var active: ActiveStreamSession? = stream.copy(switchingDisplay = true)
        val session = BitrateSession(this, { active }, { error("unexpected POST") }, { _, _ -> error("busy") })
        session.start()
        advanceTimeBy(1100)
        active = stream.copy(pendingFps = 120)
        advanceTimeBy(1000)
        active = stream.copy(pendingBitrateKbps = 15000)
        advanceTimeBy(1000)
        active = stream.copy(watchOnly = true)
        advanceTimeBy(1000)
        active = null
        session.start()
        advanceUntilIdle()
    }
}
