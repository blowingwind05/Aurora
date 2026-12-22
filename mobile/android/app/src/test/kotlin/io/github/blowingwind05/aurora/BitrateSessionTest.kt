// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.HostStreamProfile
import io.github.blowingwind05.aurora.model.HostResolutionMode
import io.github.blowingwind05.aurora.model.PrivacyProtectionMode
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

    @Test fun returningToInflightValueDropsOnlyThatFollowup() {
        val active = stream.copy(pendingFps = 120)
        val queued = active.coalesce(active.choices.copy(fps = 60, bitrate = 15000))
        assertEquals(60, queued.fps)
        val reverted = active.coalesce(queued.copy(fps = 120))
        assertNull(reverted.fps)
        assertEquals(15000, reverted.bitrate)
        assertEquals(120, active.copy(choices = reverted).selectedFps)
    }

    @Test fun newChoicesSurviveOldReceiptsAndStayOutOfConfirmedProfile() {
        val inFlight = stream.copy(pendingFps = 120, videoChroma = 420)
        val first = inFlight.choices.copy(fps = 30, chroma = 444, bitrate = 15000)
        val edited = inFlight.copy(choices = first.copy(fps = 60, bitrate = 10000,
            resolution = HostResolutionMode.P720, adaptive = !stream.hostProfile.adaptiveBitrate))
        val receipt = edited.copy(pendingFps = null, hostProfile = edited.hostProfile.copy(fps = 120))
        assertEquals(60, receipt.selectedFps)
        assertEquals(444, receipt.selectedChroma)
        assertEquals(10000, receipt.selectedBitrate)
        assertEquals(HostResolutionMode.P720, receipt.selectedResolution)
        assertEquals(!stream.hostProfile.adaptiveBitrate, receipt.selectedAdaptive)
        assertEquals(20000, receipt.metrics.bitrateKbps)
        assertEquals(120, receipt.copy(choices = receipt.choices.copy(fps = null)).selectedFps)
        assertTrue(stream.choices.empty)
    }

    @Test fun privacyReversalSurvivesOldReceiptAndFailureRollsBack() {
        val off = PrivacyProtectionMode.Off
        val saver = PrivacyProtectionMode.Screensaver
        val active = stream.copy(privacyConfirmed = true, desiredPrivacy = off, privacyBusy = true)
        val reply = active.afterPrivacyReply(saver, saver, unsupported = false, restoring = false)
        assertEquals(off, reply.selectedPrivacy)
        assertEquals(saver, reply.privacyMode)
        val failure = reply.afterPrivacyReply(off, null, unsupported = false, restoring = false)
        assertNull(failure.desiredPrivacy)
        assertEquals(saver, failure.selectedPrivacy)
        val denied = active.afterPrivacyReply(saver, null, unsupported = true, restoring = false)
        assertNull(denied.selectedPrivacy)
        assertNull(denied.desiredPrivacy)
    }

    @Test fun disablingWaitsForOldPostRestoresCeilingAndEnablingResumes() = runTest {
        var active = stream
        val requests = mutableListOf<String>()
        val session = BitrateSession(backgroundScope, { active }, { query ->
            requests += query
            when (requests.size) {
                1 -> status
                2 -> withContext(NonCancellable) {
                    delay(600)
                    "applied $token 12000 11900 25000 5".toByteArray()
                }
                3 -> "status $token 12000 11900 25000 5".toByteArray()
                4 -> "applied $token 20000 19500 25000 6".toByteArray()
                else -> status
            }
        }, { raw, _ -> if (raw == null) -1 else 12000 }, {})
        session.start()
        advanceTimeBy(2100)
        active = active.copy(changingAdaptive = true)
        session.changeAdaptive(false) { before, success ->
            assertTrue(success)
            active = before.copy(hostProfile = before.hostProfile.copy(adaptiveBitrate = false), changingAdaptive = false)
        }
        advanceTimeBy(400)
        assertEquals(2, requests.size)
        assertTrue(active.hostProfile.adaptiveBitrate)
        advanceTimeBy(3500)
        assertFalse(active.hostProfile.adaptiveBitrate)
        assertEquals(4, requests.size)
        assertEquals("action=set&session=$token&revision=5&kbps=20000", requests.last())
        session.changeAdaptive(true) { before, success ->
            assertTrue(success)
            active = before.copy(hostProfile = before.hostProfile.copy(adaptiveBitrate = true))
        }
        advanceTimeBy(1100)
        assertEquals(5, requests.size)
        assertEquals("action=status", requests.last())
        session.close()
    }

    @Test fun failedRestoreKeepsAdaptiveAndRestartsSampling() = runTest {
        var active = stream.copy(changingAdaptive = true)
        var resumed = false
        val session = BitrateSession(backgroundScope, { active }, { query ->
            if (query == "action=status") status else "rejected".toByteArray()
        }, { _, _ -> resumed = true; 0 }, {})
        session.changeAdaptive(false) { before, success ->
            assertFalse(success)
            active = before.copy(changingAdaptive = false)
        }
        advanceTimeBy(5000)
        assertTrue(resumed && active.hostProfile.adaptiveBitrate)
        assertFalse(active.changingAdaptive)
        session.close()
    }

    @Test fun chromaInterruptsPendingReconciliationAndResumesFromFreshStatus() = runTest {
        for (finalChroma in listOf(420, 444)) {
            var active = stream
            val requests = mutableListOf<String>()
            val session = BitrateSession(backgroundScope, { active }, { query ->
                requests += query
                if (query == "action=status") status else "pending".toByteArray()
            }, { raw, _ -> if (raw == null) -1 else 12000 }, {})
            session.start()
            advanceTimeBy(2001)
            assertEquals(2, requests.size)
            active = active.copy(switchingDisplay = true, pendingChroma = 444)
            session.chromaChanging(true)
            advanceTimeBy(4000)
            assertEquals(2, requests.size)
            active = active.copy(switchingDisplay = false, pendingChroma = null, videoChroma = finalChroma)
            session.chromaChanging(false)
            advanceTimeBy(1100)
            assertEquals(3, requests.size)
            assertEquals("action=status", requests.last())
            session.close()
        }
    }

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
