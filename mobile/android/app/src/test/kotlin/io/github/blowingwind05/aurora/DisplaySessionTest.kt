// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.model.*
import io.github.blowingwind05.aurora.media.DecoderFormats
import io.github.blowingwind05.aurora.protocol.*
import kotlinx.coroutines.*
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.*
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class DisplaySessionTest {
    private val first = requireNotNull(DisplayInventory.parse("""
        {"status":"ok","activeDisplayId":7,"canSelect":true,"canCreate":true,
         "canConfigure":true,"canSetFps":true,"videoWidth":1920,"videoHeight":1080,"videoFps":60,
         "displays":[{"id":7,"name":"A","kind":"physical","ready":true,"selectable":true,"refreshRate":120},
                     {"id":9,"name":"B","kind":"virtual","ready":true,"selectable":true,"removable":true}]}
    """))
    private val second = first.copy(activeId = "9", videoWidth = 1280, videoHeight = 720)
    private val original = "operation=cadence&id=7&width=1920&height=1080&fps=120"
    private val followup = "operation=cadence&id=9&width=1280&height=720&fps=120"

    private val wide = first.copy(displays = first.displays.map { it.copy(width = 2560, height = 1600) })
    private val configure = "operation=configure&id=7&width=1152&height=720&fps=60"

    private class Fixture(scope: CoroutineScope, timeout: Long = 3000, initial: Int? = null) {
        var state = ActiveStreamSession(AuroraDevice("host", "Host", online = true),
            HostStreamProfile("host"), "127.0.0.1", 55000, streamEpoch = 1)
        val writes = mutableListOf<String>()
        val barriers = mutableListOf<Pair<Int, Long>>()
        val saved = mutableListOf<Int>()
        val notices = mutableListOf<String>()
        val prepared = mutableListOf<Triple<Int, Int, Int>>()
        val armed = mutableListOf<List<Long>>()
        val finished = mutableListOf<Boolean>()
        val modes = mutableListOf<HostResolutionMode>()
        var localFailure = false
        var supported = true
        var supports444 = true
        var rendered = true
        var formats = 0
        var confirmedFormats: Int? = null
        val preparedFormats = mutableListOf<Int>()
        val savedFormats = mutableListOf<Int>()
        val sampling = mutableListOf<Int>()
        private val requests = Channel<CompletableDeferred<DisplayInventory?>>(Channel.UNLIMITED)
        val controller = DisplaySession(1, scope, { state }, { request ->
            writes += request.query
            val response = CompletableDeferred<DisplayInventory?>()
            requests.send(response)
            // Simulate a transport that finishes even after its caller cancels.
            withContext(NonCancellable) { withTimeout(timeout) { response.await() } }
        }, { state = it }, { saved += it }, { generation, frame -> barriers += generation to frame }, { notices += it },
            prepareResize = { w, h, fps -> prepared += Triple(w, h, fps); supported },
            armResize = { gen, frame, w, h, fps -> armed += listOf(gen.toLong(), frame, w.toLong(), h.toLong(), fps.toLong()) },
            finishResize = { finished += it; it && rendered }, saveResolution = { modes += it },
            localFormats = { _, _, _ -> DecoderFormats(formats, confirmedFormats ?: formats) },
            formatFailed = { localFailure },
            prepareFormat = { _, _, _, bit -> preparedFormats += bit; supported },
            saveFormat = { format, _ -> savedFormats += format.bit },
            supports444 = { _, _, _ -> supports444 }, saveChroma = { sampling += it }, initialChroma = initial)

        suspend fun next(query: String): CompletableDeferred<DisplayInventory?> {
            val result = requests.receive()
            assertEquals(query, writes.last())
            return result
        }

        suspend fun reply(query: String, snapshot: DisplayInventory?) {
            next(query).complete(snapshot)
            yield()
        }
    }

    private val av1 = wide.copy(videoFormat = 4096, videoFormats = 4096 or 16384 or 1024, videoChroma = 420,
        videoFps = 144)
    private val change444 = "operation=configure&id=7&width=1920&height=1080&fps=144&chroma=444&format="
    private val rollback420 = "operation=configure&id=7&width=1920&height=1080&fps=144&chroma=420&format=4096"

    private suspend fun kotlinx.coroutines.test.TestScope.beginUnknown444(): Fixture {
        val f = Fixture(backgroundScope)
        f.formats = av1.videoFormats
        f.confirmedFormats = av1.videoFormat
        f.controller.start()
        advanceTimeBy(801)
        f.reply("operation=list", av1)
        runCurrent()
        f.controller.chroma(f.state, 444)
        assertEquals(listOf(16384), f.preparedFormats)
        return f
    }

    @Test fun localFailureRestoresOriginalAndReportsTheFailedSampling() = runTest {
        val f = Fixture(backgroundScope)
        val host = av1.copy(videoFormats = 4096 or 1024)
        f.formats = host.videoFormats
        f.controller.start()
        advanceTimeBy(801)
        f.reply("operation=list", host)
        runCurrent()
        f.controller.chroma(f.state, 444)
        f.localFailure = true
        f.reply(change444 + 1024, host.copy(settled = false, pendingId = "7", generation = 5, firstFrame = 50L))
        runCurrent()
        f.localFailure = false
        f.reply(rollback420, host.copy(settled = false, pendingId = "7", generation = 6, firstFrame = 60L))
        advanceTimeBy(351)
        f.reply("operation=list", host)
        runCurrent()
        assertEquals(listOf(1024, 4096), f.preparedFormats)
        assertEquals(420, f.state.videoChroma)
        assertTrue(f.savedFormats.isEmpty())
        assertTrue(f.notices.single().contains("4:4:4"))
        f.controller.close()
    }

    @Test fun savedUnknown444IsTriedOnlyOnceAfterTheFirstVisibleFrame() = runTest {
        val f = Fixture(backgroundScope, initial = 444)
        f.formats = av1.videoFormats
        f.confirmedFormats = av1.videoFormat
        f.controller.start()
        advanceTimeBy(801)
        f.reply("operation=list", av1)
        f.next(change444 + 16384).completeExceptionally(ResizeRejected(av1))
        f.next(change444 + 1024).completeExceptionally(ResizeRejected(av1))
        f.reply("operation=list", av1)
        runCurrent()
        assertEquals(listOf(16384, 1024), f.preparedFormats)
        assertTrue(f.savedFormats.isEmpty())
        f.controller.close()
    }

    @Test fun refusalTriesEachUnknownFormatOnlyOnceAndDoesNotBlacklistTheNextOperation() = runTest {
        val f = beginUnknown444()
        for (bit in listOf(16384, 1024)) {
            f.next(change444 + bit).completeExceptionally(ResizeRejected(av1))
            runCurrent()
        }
        assertEquals(listOf(16384, 1024), f.preparedFormats)
        assertTrue(f.savedFormats.isEmpty())
        assertFalse(f.state.switchingDisplay)
        assertEquals(1, f.notices.size)
        f.reply("operation=list", av1)
        runCurrent()
        f.controller.chroma(f.state, 444)
        assertEquals(listOf(16384, 1024, 16384), f.preparedFormats)
        f.next(change444 + 16384).completeExceptionally(ResizeRejected())
        runCurrent()
        assertFalse(f.state.switchingDisplay)
        f.controller.close()
    }

    @Test fun nextCandidateRequiresConfirmedRollbackAndUsesItsOwnGeneration() = runTest {
        for (restored in listOf(false, true)) {
            val f = beginUnknown444()
            fun pending(id: Int) = av1.copy(settled = false, pendingId = "7", generation = id, firstFrame = id * 10L)
            f.reply(change444 + 16384, pending(5))
            advanceTimeBy(351)
            f.rendered = false
            f.reply("operation=list", av1.copy(videoFormat = 16384, videoChroma = 444))
            runCurrent()
            assertEquals(listOf(16384, 4096), f.preparedFormats)
            f.reply(rollback420, pending(6))
            advanceTimeBy(351)
            assertEquals(listOf(16384, 4096), f.preparedFormats)
            assertTrue(f.state.switchingDisplay)
            f.rendered = restored
            f.reply("operation=list", av1)
            runCurrent()
            if (restored) {
                assertEquals(listOf(16384, 4096, 1024), f.preparedFormats)
                assertTrue(f.savedFormats.isEmpty())
                f.reply(change444 + 1024, pending(7))
                advanceTimeBy(351)
                f.reply("operation=list", av1.copy(videoFormat = 1024, videoChroma = 444))
                runCurrent()
                assertEquals(listOf(5L, 6L, 7L), f.armed.map { it.first() })
                assertEquals(listOf(1024), f.savedFormats)
                assertEquals("HEVC", f.state.metrics.codecLabel)
                assertTrue(f.notices.isEmpty())
            } else {
                assertEquals(listOf(16384, 4096), f.preparedFormats)
                assertTrue(f.savedFormats.isEmpty())
            }
            assertEquals(1L, f.state.streamEpoch)
            assertFalse(f.state.switchingDisplay)
            f.controller.close()
        }
    }

    @Test fun staleProofOrANewerChoiceStopsFurtherCandidates() = runTest {
        for (proof in listOf(av1.copy(activeId = "9"), av1.copy(videoFormats = 0),
            av1.copy(videoFps = 60), av1.copy(pendingId = "7"), av1)) {
            val f = beginUnknown444()
            if (proof == av1) f.state = f.state.copy(choices = QualityChoices(chroma = 420))
            f.next(change444 + 16384).completeExceptionally(ResizeRejected(proof))
            runCurrent()
            assertEquals(listOf(16384), f.preparedFormats)
            assertFalse(f.state.switchingDisplay)
            f.controller.close()
        }
    }

    @Test fun fullFormatCommitsAfterRenderingOrNegotiatesPreviousFormatAgain() = runTest {
        val original = wide.copy(videoFormat = 1, videoFormats = 513, videoChroma = 420)
        val query = "operation=configure&id=7&width=1920&height=1080&fps=60&chroma=420&format="
        for (success in listOf(true, false)) {
            val f = Fixture(backgroundScope)
            f.formats = 513
            f.controller.start()
            advanceTimeBy(801)
            f.reply("operation=list", original)
            runCurrent()
            assertTrue(f.state.canConfigureHdr)
            f.controller.quality(f.state, true, null, true)
            assertFalse(f.state.metrics.hdrActive)
            assertTrue(f.state.switchingDisplay)
            assertEquals(listOf(512), f.preparedFormats)
            f.reply(query + 512, original.copy(settled = false, pendingId = "7", generation = 5, firstFrame = 40L))
            advanceTimeBy(351)
            assertTrue(f.savedFormats.isEmpty())
            f.rendered = success
            f.reply("operation=list", original.copy(videoFormat = 512))
            runCurrent()
            if (!success) {
                assertEquals(listOf(512, 1), f.preparedFormats)
                assertTrue(f.state.switchingDisplay)
                f.rendered = true
                f.reply(query + 1, original.copy(settled = false, pendingId = "7", generation = 6, firstFrame = 55L))
                advanceTimeBy(351)
                f.reply("operation=list", original)
                runCurrent()
            }
            assertFalse(f.state.switchingDisplay)
            assertEquals(success, f.state.metrics.hdrActive)
            assertEquals(if (success) listOf(512) else emptyList<Int>(), f.savedFormats)
            assertEquals(if (success) 512 else 1, f.state.videoFormat)
            assertEquals(1L, f.state.streamEpoch)
            assertNull(f.state.pendingChroma)
            assertNull(f.state.pendingHdr)
            f.controller.close()
        }
    }

    @Test fun missingMaskAndWatchOnlyNeverRequestAFormat() = runTest {
        for (watch in listOf(true, false)) {
            val f = Fixture(backgroundScope)
            f.state = f.state.copy(watchOnly = watch)
            f.formats = 513
            f.controller.start()
            advanceTimeBy(801)
            f.reply("operation=list", wide.copy(videoFormat = 1, videoFormats = if (watch) 513 else 0))
            runCurrent()
            assertFalse(f.state.canConfigureHdr)
            f.controller.quality(f.state, true, null, true)
            assertTrue(f.preparedFormats.isEmpty())
            assertEquals(listOf("operation=list"), f.writes)
            f.controller.close()
        }
    }

    @Test fun chromaRequiresRemoteSamplingAndRenderedFrameInBothDirections() = runTest {
        for (target in listOf(444, 420)) {
            val original = if (target == 444) 420 else 444
            for ((rendered, reported) in listOf(true to target, false to target, true to original, true to null)) {
                val f = Fixture(backgroundScope)
                f.rendered = rendered
                val current = wide.copy(videoChroma = original, canConfigureChroma = true)
                f.controller.start()
                advanceTimeBy(801)
                f.reply("operation=list", current)
                runCurrent()
                f.controller.chroma(f.state, target)
                assertEquals(original, f.state.videoChroma)
                assertEquals(target, f.state.pendingChroma)
                f.reply("operation=configure&id=7&width=1920&height=1080&fps=60&chroma=$target",
                    current.copy(settled = false, pendingId = "7", generation = 5, firstFrame = 40L))
                advanceTimeBy(351)
                assertTrue(f.sampling.isEmpty())
                assertEquals(1, f.armed.size)
                f.reply("operation=list", current.copy(videoChroma = reported))
                runCurrent()
                val success = rendered && reported == target
                assertEquals(if (success) listOf(target) else emptyList<Int>(), f.sampling)
                assertEquals(if (success) target else original, f.state.videoChroma)
                assertNull(f.state.pendingChroma)
                assertTrue(f.modes.isEmpty())
                f.reply("operation=list", current.copy(videoChroma = reported))
                runCurrent()
                assertEquals(if (success) target else original, f.state.videoChroma)
                f.controller.close()
            }
        }
    }

    @Test fun preferredSamplingAppliesOnceAndDoesNotRetryRejection() = runTest {
        val f = Fixture(backgroundScope, initial = 444)
        val current = wide.copy(videoChroma = 420, canConfigureChroma = true)
        f.controller.start()
        advanceTimeBy(801)
        f.reply("operation=list", current)
        f.next("operation=configure&id=7&width=1920&height=1080&fps=60&chroma=444")
            .completeExceptionally(ResizeRejected())
        f.reply("operation=list", current)
        runCurrent()
        assertEquals(420, f.state.videoChroma)
        assertNull(f.state.pendingChroma)
        assertTrue(f.sampling.isEmpty())
        assertEquals(1, f.writes.count { it.startsWith("operation=configure") })
        f.controller.close()
    }

    @Test fun missingOrUnsupportedChromaCannotSendConfigure() = runTest {
        val f = Fixture(backgroundScope)
        f.supports444 = false
        f.controller.start()
        advanceTimeBy(801)
        f.reply("operation=list", wide.copy(videoChroma = 420, canConfigureChroma = true))
        runCurrent()
        assertFalse(f.state.canConfigureChroma)
        f.controller.chroma(f.state, 444)
        assertTrue(f.prepared.isEmpty())
        assertNull(DisplayQuery.build("configure", "7", wide, 60, chroma = 422))
        assertNull(DisplayQuery.build("cadence", "7", wide, 60, chroma = 444))
        assertNull(first.videoChroma)
        assertFalse(first.canConfigureChroma)
        f.controller.close()
    }

    @Test fun resizeUsesActiveAspectAndOnlyCommitsAfterPresentation() = runTest {
        val f = Fixture(backgroundScope)
        val list = "operation=list"
        f.controller.start()
        advanceTimeBy(801)
        f.reply(list, wide)
        f.controller.resize(f.state, HostResolutionMode.P720, 2400, 1080)
        assertEquals(listOf(Triple(1152, 720, 60)), f.prepared)
        assertTrue(f.state.switchingDisplay)
        assertEquals(HostResolutionMode.P720, f.state.pendingResolution)
        f.controller.request(f.state, "select", "9")
        f.controller.request(f.state, "cadence", fps = 120)
        f.controller.resize(f.state, HostResolutionMode.P1080, 2400, 1080)
        f.reply(configure, null)
        val pending = wide.copy(settled = false, pendingId = "7", generation = -1, firstFrame = 4294967295L)
        repeat(2) {
            advanceTimeBy(351)
            f.reply(list, pending)
        }
        assertEquals(listOf(listOf(-1L, 4294967295L, 1152L, 720L, 60L)), f.armed)
        assertTrue(f.barriers.isEmpty() && f.modes.isEmpty() && f.finished.isEmpty())
        advanceTimeBy(351)
        f.reply(list, wide.copy(videoWidth = 1152, videoHeight = 720))
        assertEquals(listOf(true), f.finished)
        assertEquals(listOf(HostResolutionMode.P720), f.modes)
        assertEquals(1152 to 720, f.state.metrics.width to f.state.metrics.height)
        assertFalse(f.state.switchingDisplay)
        assertNull(f.state.pendingResolution)
        assertEquals(1, f.writes.count { it != list })
        f.controller.close()
    }

    @Test fun equalSizeSavesWithoutPreparingAndUnsupportedDecoderNeverWrites() = runTest {
        val f = Fixture(backgroundScope)
        f.controller.start()
        advanceTimeBy(801)
        f.reply("operation=list", wide.copy(videoWidth = 2560, videoHeight = 1600))
        f.controller.resize(f.state, HostResolutionMode.FollowHost, 2400, 1080)
        assertTrue(f.prepared.isEmpty())
        f.supported = false
        f.controller.resize(f.state, HostResolutionMode.P720, 2400, 1080)
        assertEquals(listOf(HostResolutionMode.FollowHost), f.modes)
        assertEquals(listOf("operation=list"), f.writes)
        assertNull(f.state.pendingResolution)
        f.controller.close()
    }

    @Test fun rejectedLostAndClosedResizeReleasePlayerWithoutSavingOrReplay() = runTest {
        for (case in listOf("failed", "rejected", "lost", "closed")) {
            val f = Fixture(backgroundScope)
            f.controller.start()
            advanceTimeBy(801)
            f.reply("operation=list", wide)
            val metrics = f.state.metrics
            f.controller.resize(f.state, HostResolutionMode.P720, 2400, 1080)
            val write = f.next(configure)
            when (case) {
                "failed" -> write.complete(wide.copy(failedId = "7"))
                "rejected" -> write.completeExceptionally(ResizeRejected())
                "closed" -> { f.controller.close(); write.complete(wide) }
                else -> {
                    write.complete(null)
                    repeat(52) {
                        advanceTimeBy(351)
                        f.reply("operation=list", null)
                    }
                }
            }
            yield()
            f.controller.close()
            assertEquals(case, listOf(false), f.finished)
            assertEquals(metrics, f.state.metrics)
            assertTrue(f.modes.isEmpty())
            if (case != "closed") assertNull(f.state.pendingResolution)
            assertEquals(1, f.writes.count { it != "operation=list" })
        }
    }

    @Test fun stalledConfigureReleasesInputAndLateReplyCannotArmTheNextSession() = runTest {
        val f = Fixture(backgroundScope, timeout = 60_000)
        f.controller.start()
        advanceTimeBy(801)
        f.reply("operation=list", wide)
        f.controller.resize(f.state, HostResolutionMode.P720, 2400, 1080)
        val blocked = f.next(configure)
        advanceTimeBy(25_001)
        assertFalse(f.state.switchingDisplay)
        assertNull(f.state.pendingResolution)
        f.reply("operation=list", wide)
        f.state = f.state.copy(streamEpoch = 2)
        blocked.complete(wide.copy(settled = false, pendingId = "7", generation = 9, firstFrame = 1))
        runCurrent()
        f.controller.close()
        assertTrue(f.armed.isEmpty() && f.modes.isEmpty())
        assertEquals(listOf(false), f.finished)
    }

    @Test fun failedDisplayAndUnsignedFrameAreParsedFromWire() {
        val result = requireNotNull(DisplayInventory.parse("""
            {"status":"pending","activeDisplayId":7,"pendingDisplayId":7,"switchGeneration":4294967295,
             "firstFrame":4294967295,"failedDisplayId":9,"canConfigure":true,
             "videoWidth":1920,"videoHeight":1080,"videoFps":60,
             "displays":[{"id":7,"kind":"physical","ready":true,"width":2560,"height":1600}]}
        """))
        assertEquals("9", result.failedId)
        assertEquals(-1, result.generation)
        assertEquals(4294967295L, result.firstFrame)
        assertFalse(result.canResize)
    }

    private fun exercise(block: suspend Fixture.() -> Unit) = runBlocking {
        withTimeout(6000) {
            val f = Fixture(this)
            try {
                f.controller.start()
                f.reply("operation=list", first)
                f.block()
            } finally {
                f.controller.close()
            }
        }
    }

    @OptIn(ExperimentalCoroutinesApi::class)
    @Test fun latePreOffReplyCannotReplaceRestoredPhysicalInventory() = runTest {
        val f = Fixture(this)
        val list = "operation=list"
        val borrowed = first.copy(activeId = "8", displays = listOf(first.displays.first().copy(id = "8")))
        val physical = requireNotNull(DisplayInventory.parse("""
            {"status":"ok","canSelect":true,"canConfigure":true,"canSetFps":true,
             "displays":[{"id":11,"ready":true,"kind":"physical","selectable":true},
                         {"id":12,"ready":false,"kind":"physical"}]}
        """))
        try {
            f.controller.start()
            f.reply(list, first)
            val stale = f.next(list)
            f.controller.privacyChanged(PrivacyProtectionMode.DisplayOff)
            f.reply(list, borrowed)
            assertTrue(f.state.sessionDisplays.single().isVirtual)
            val off = f.next(list)
            f.controller.privacyChanged(PrivacyProtectionMode.Screensaver)
            f.reply(list, physical)
            assertEquals(listOf("11", "12"), f.state.sessionDisplays.map { it.id })
            assertFalse(f.state.canSetFps)
            assertNull(f.state.activeDisplayId)
            val restored = physical.copy(activeId = "11")
            f.reply(list, restored)
            f.reply(list, restored)
            stale.complete(first)
            off.complete(borrowed)
            runCurrent()
            assertEquals("11", f.state.activeDisplay.id)
            assertEquals(physical.displays, f.state.sessionDisplays)
            val count = f.writes.size
            advanceTimeBy(3999)
            runCurrent()
            assertEquals(count, f.writes.size)
            advanceTimeBy(1)
            runCurrent()
            assertEquals(count + 1, f.writes.size)
            f.reply(list, restored)
        } finally {
            f.controller.close()
        }
    }

    @Test fun privacyRefreshKeepsSelectionBarrierAndCadenceWithoutChangingBitrate() = exercise {
        state = state.copy(metrics = state.metrics.copy(bitrateKbps = 17_125))
        controller.request(state, "cadence", fps = 90)
        assertNull(state.pendingFps)
        controller.request(state, "cadence", fps = 120)
        reply(original, first)
        controller.request(state, "select", "9")
        reply("operation=list", first.copy(pendingId = "7", generation = 13, settled = false))
        assertTrue(state.switchingDisplay)
        assertTrue(saved.isEmpty())
        reply("operation=list", first)
        val old = next("operation=select&id=9")
        controller.privacyChanged(PrivacyProtectionMode.DisplayOff)
        old.complete(first)
        val switching = first.copy(pendingId = "9", generation = 14, firstFrame = 420L, settled = false)
        reply("operation=list", switching)
        assertTrue(state.switchingDisplay)
        assertTrue(saved.isEmpty())
        reply("operation=list", switching)
        assertEquals(listOf(14 to 420L), barriers)
        reply("operation=list", second)
        reply(followup, second.copy(videoFps = 120))
        assertEquals(listOf(120), saved)
        assertEquals(17_125, state.metrics.bitrateKbps)
    }

    @Test fun userSwitchCancelsObservationAndUsesNewVideoSizeOnce() = exercise {
        controller.request(state, "cadence", fps = 120)
        reply(original, first)
        assertFalse(state.switchingDisplay)
        assertEquals(120, state.pendingFps)
        assertTrue(saved.isEmpty())
        val stale = next("operation=list")
        controller.request(state, "create")
        controller.request(state, "remove", "9")
        controller.request(state, "select", "9")
        reply("operation=list", first)
        assertTrue(state.switchingDisplay)
        val switch = next("operation=select&id=9")
        stale.complete(first.copy(videoFps = 120))
        yield()
        assertTrue(saved.isEmpty())
        assertTrue(state.switchingDisplay)
        switch.complete(second)
        reply(followup, second)
        assertEquals("9", state.activeDisplay.id)
        assertFalse(state.switchingDisplay)
        assertEquals(60, state.metrics.fps)
        reply("operation=list", second.copy(videoFps = 120))
        assertEquals(listOf(120), saved)
        assertEquals(120, state.metrics.fps)
        assertNull(state.pendingFps)
        assertEquals(1, writes.count { it == followup })
    }

    @Test fun switchingAgainDuringFollowupDoesNotReplayTheSameIntent() = exercise {
        controller.request(state, "cadence", fps = 120)
        reply(original, first)
        controller.request(state, "select", "9")
        reply("operation=list", first)
        reply("operation=select&id=9", second)
        val late = next(followup)
        controller.request(state, "select", "7")
        reply("operation=list", second)
        reply("operation=select&id=7", first)
        late.complete(second.copy(videoFps = 120))
        yield()
        assertEquals("7", state.activeDisplay.id)
        assertNull(state.pendingFps)
        assertTrue(saved.isEmpty())
        assertEquals(2, writes.count { it.startsWith("operation=cadence") })
    }

    @Test fun alreadySatisfiedOnNewDisplayConfirmsWithoutWrite() = exercise {
        controller.request(state, "cadence", fps = 120)
        reply(original, null)
        controller.request(state, "select", "9")
        reply("operation=list", first)
        reply("operation=select&id=9", second.copy(videoFps = 120, canSetFps = false))
        assertEquals(listOf(120), saved)
        assertNull(state.pendingFps)
        assertEquals(4, writes.size)
    }

    @Test fun unsupportedAndRejectedSwitchDiscardIntent() = exercise {
        controller.request(state, "cadence", fps = 120)
        reply(original, first)
        controller.request(state, "select", "9")
        reply("operation=list", first)
        reply("operation=select&id=9", first.copy(videoFps = 120))
        assertNull(state.pendingFps)
        assertTrue(saved.isEmpty())
        assertEquals(1, notices.size)
        controller.request(state, "cadence", fps = 60)
        reply("operation=cadence&id=7&width=1920&height=1080&fps=60", first.copy(videoFps = 120))
        controller.request(state, "select", "9")
        reply("operation=list", first)
        reply("operation=select&id=9", second.copy(videoFps = 30, canSetFps = false))
        assertNull(state.pendingFps)
        assertTrue(saved.isEmpty())
        assertEquals(7, writes.size)
    }

    @Test fun externalSwitchAndSameHostRelaunchCannotCommit() = exercise {
        val previous = state
        controller.request(state, "cadence", fps = 120)
        reply(original, second.copy(videoFps = 120))
        assertEquals(1, notices.size)
        assertTrue(saved.isEmpty())
        assertNull(state.pendingFps)
        controller.request(previous, "cadence", fps = 30)
        controller.request(state, "cadence", fps = 60)
        val pending = next("operation=cadence&id=9&width=1280&height=720&fps=60")
        state = previous.copy(streamEpoch = 2)
        pending.complete(second)
        yield()
        assertTrue(saved.isEmpty())
        assertEquals("7", state.activeDisplay.id)
        assertEquals(3, writes.size)
    }

    @Test fun nativeTimeoutAndRetirementUseSharedFlow() {
        assertNull(DisplayQuery.build("cadence", "7", first.copy(videoWidth = 1919), 120))
        assertNull(DisplayQuery.build("cadence", "7", first, 241))
        val cadence = DisplayInventory.Flow("cadence", "7", null, 120)
        repeat(14) {
            cadence.advance(first.copy(settled = false, videoFps = 120))
            assertTrue(cadence.busy)
        }
        cadence.advance(first)
        assertTrue(cadence.failed)
        val retire = DisplayInventory.Flow("select", "7", "9")
        retire.advance(first)
        assertEquals("9", retire.removeId)
        retire.advance(first.copy(displays = first.displays.take(1)))
        assertFalse(retire.busy)
        assertFalse(retire.failed)
        assertNull(retire.removeId)
    }
}
