// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.media.*
import io.github.blowingwind05.aurora.protocol.DisplayInventory
import io.github.blowingwind05.aurora.protocol.DisplayQuery
import org.junit.Assert.*
import org.junit.Test

class VideoFormatTest {
    @Test fun allFullFormatsMapToFiveBaseOffers() {
        assertEquals(10, VideoFormat.all.size)
        assertEquals(0xff05, VideoFormat.mask)
        assertNull(VideoFormat.of(0))
        assertNull(AuroraNative.formatDetails(0x300))
        for (format in VideoFormat.all) {
            assertTrue(format.plan.formats in setOf(1, 256, 512, 4096, 8192))
            assertEquals(format, VideoFormat.fromBase(format.plan.formats, format.chroma))
            assertEquals(format.chroma == 444, format.plan.yuv444)
            assertEquals(format.hdr, format.plan.hdr)
        }
    }

    @Test fun complete444SetupAndFrameUseTheSameBaseDecoderWithoutLosingTheWireBit() {
        val map = mapOf(4 to 1, 1024 to 256, 2048 to 512, 16384 to 4096, 32768 to 8192)
        for ((wire, base) in map) {
            val setup = requireNotNull(VideoFormat.of(wire))
            val frame = requireNotNull(VideoFormat.of(wire))
            assertEquals(444, setup.chroma)
            assertEquals(base, setup.base)
            assertEquals(VideoFormat.of(base)!!.mime, frame.mime)
            assertEquals(setup, frame)
            assertNotEquals(setup, VideoFormat.of(base))
            assertEquals(wire, frame.bit)
        }
    }

    @Test fun automaticSelectionExhaustsExactCombinationsBeforeRelaxingOnlyTheOlderChoice() {
        val all = DecoderFormats(VideoFormat.mask)
        assertEquals(0x800, all.pick(0x2800 or 4, 0x2000, true, 444, true)?.bit)
        assertEquals(0x2000, all.pick(0x2004, 4, true, 444, true)?.bit)
        assertEquals(4, all.pick(0x2004, 0x2000, true, 444, false)?.bit)
        assertNull(all.pick(4, 4, true, 444, true))
        assertNull(DecoderFormats(1).pick(0x201, 1, true, 420, true))
        assertEquals(0x8000, DecoderFormats(0x8200, 0x200).pick(0x8200, 0x200, true, 444, true)?.bit)
        assertEquals(0x200, DecoderFormats(0x2200, 0x200).launch(0x30301, true, 420, true)?.bit)
        assertEquals(1, all.launch(1, true, 444, true)?.bit)
        assertEquals(1, all.launch(0, true, 444, false)?.bit)
        assertNull(DecoderFormats(0).launch(1, false, 420, false))
    }

    @Test fun unverified444IsDeferredUntilAReversibleSwitch() {
        val server = 0x210001
        val mask = 0x5001
        for (catalog in listOf(DecoderFormats(mask, 0x1001), DecoderFormats(mask, mask, 0x1001))) {
            assertEquals(4096, catalog.launch(server, false, 444, false)?.bit)
            assertEquals(16384, catalog.pick(mask, 4096, false, 444, false)?.bit)
        }
        assertEquals(16384, DecoderFormats(mask).launch(server, false, 444, false)?.bit)
        assertEquals(4096, DecoderFormats(mask).launch(0x10001, false, 444, false)?.bit)
        // An unadvertised frame rate de-prioritizes the decoder but cannot disable it.
        val highRate = DecoderFormats(0x1100, 0x1100, 0x100)
        assertEquals(256, highRate.launch(0x10100, false, 420, false)?.bit)
        assertEquals(4096, highRate.launch(0x10000, false, 420, false)?.bit)
    }

    @Test fun displaySupportIsIndependentOfDecoderProfiles() {
        val codecs = DecoderFormats(VideoFormat.mask, 0x0301)
        assertEquals(codecs, codecs.forDisplay(null))
        assertEquals(codecs, codecs.forDisplay(true))
        val sdr = codecs.forDisplay(false)
        assertEquals(0x101, sdr.confirmed)
        for (format in VideoFormat.all)
            assertEquals(!format.hdr, sdr.possible and format.bit != 0)
        assertNull(sdr.pick(VideoFormat.mask, 1, true, 420, true))
    }

    @Test fun onlyExplicitModeRejectionCarriesAnUnchangedSnapshot() {
        fun error(reason: String) = DisplayInventory.parse("""
            {"status":"$reason","activeDisplayId":7,"canConfigure":true,"videoWidth":1920,"videoHeight":1080,
             "videoFps":144,"videoFormat":4096,"videoFormats":21504,
             "displays":[{"id":7,"ready":true,"kind":"physical","width":1920,"height":1080}]}
        """, modeRejection = true)
        assertTrue(requireNotNull(error("mode-unavailable")).available)
        for (reason in listOf("denied", "busy", "invalid-request", "not-ready", "pending", "ok"))
            assertNull(error(reason))
    }

    @Test fun onlyTypedFormatMetadataAndMatchingConfigureAreAccepted() {
        fun parse(current: String, mask: String) = requireNotNull(DisplayInventory.parse("""
            {"status":"ok","activeDisplayId":7,"canConfigure":true,"videoWidth":1920,"videoHeight":1080,
             "videoFps":60,"videoFormat":$current,"videoFormats":$mask,
             "displays":[{"id":7,"ready":true,"kind":"physical","width":1920,"height":1080}]}
        """))
        assertEquals(512, parse("512", "513").videoFormat)
        assertEquals(513, parse("512", "513").videoFormats)
        for (bad in listOf("null", "-1", "0", "3.0", "true", "\"512\"", "4294967296")) {
            val invalid = parse(bad, bad)
            assertEquals(0, invalid.videoFormat)
            assertEquals(0, invalid.videoFormats)
        }
        assertEquals(0, parse("513", "513").videoFormat)
        fun command(bit: Int, chroma: Int) = DisplayQuery.build("configure", "7", fps = 60,
            width = 1920, height = 1080, chroma = chroma, format = bit)
        assertTrue(command(512, 420)!!.query.endsWith("&chroma=420&format=512"))
        assertNull(command(512, 444))
        assertNull(command(513, 420))
        assertNull(DisplayQuery.build("list", format = 512))
    }

    @Test fun silentAdaptiveFailureRetriesOnlyVideoThenFallsBackWithoutAcknowledging() {
        val size = VideoSize(1920, 1080, 60)
        val barrier = ResizeBarrier()
        assertTrue(barrier.prepare(size, VideoFormat.of(512)))
        assertTrue(barrier.arm(9, 20, size))
        assertEquals(ResizeBarrier.Input.RESTART, barrier.input(20, true, 512))
        assertFalse(barrier.stalled(79))
        assertTrue(barrier.stalled(80))
        barrier.decoderFailed("a", true, listOf("a"))
        assertFalse(barrier.rejected)
        assertEquals(ResizeBarrier.Input.NEED_IDR, barrier.input(81, false, 512))
        assertEquals(ResizeBarrier.Input.RESTART, barrier.input(82, true, 512))
        assertTrue(barrier.stalled(142))
        barrier.decoderFailed("a", false, listOf("a"))
        assertTrue(barrier.rejected)
        assertEquals(ResizeBarrier.Input.DROP, barrier.input(143, true, 512))
        assertNull(barrier.finish(true))
    }

    @Test fun adaptiveFailurePrefersAnotherComponentAndExhaustionIsScopedToOneSwitch() {
        val barrier = ResizeBarrier()
        val size = VideoSize(2560, 1440, 30)
        val names = listOf("a", "b")
        val bit = AuroraNative.VF_H265_REXT8_444
        assertTrue(barrier.prepare(size, VideoFormat.of(bit)))
        assertTrue(barrier.arm(1, 10, size))
        for ((index, name) in listOf("a", "b", "a").withIndex()) {
            assertEquals(name, barrier.remaining(names).first())
            assertEquals(ResizeBarrier.Input.RESTART, barrier.input(10 + index, true, bit))
            barrier.decoderFailed(name, index == 0, names)
            assertEquals(index == 2, barrier.rejected)
        }
        assertEquals(ResizeBarrier.Input.DROP, barrier.input(13, true, bit))
        assertNull(barrier.finish(false))
        assertFalse(barrier.rejected)
        assertEquals(names, barrier.remaining(names))
    }

    @Test fun realFrameFailureMovesToAnotherDecoderAtTheNextTaggedIdr() {
        val size = VideoSize(2560, 1440, 30)
        val barrier = ResizeBarrier()
        val names = listOf("brokenStart", "hardware", "software")
        val bit = AuroraNative.VF_H265_REXT8_444
        assertTrue(barrier.prepare(size, VideoFormat.of(bit)))
        assertTrue(barrier.arm(7, 10, size))
        assertEquals(ResizeBarrier.Input.RESTART, barrier.input(10, true, bit))
        barrier.startFailed(names.first())
        barrier.decoderFailed("hardware", false, names)
        assertFalse(barrier.rejected)
        assertEquals(listOf("software"), barrier.remaining(names))
        barrier.presented(10) { _, _ -> error("failed decoder acknowledged") }
        assertEquals(ResizeBarrier.Input.NEED_IDR, barrier.input(11, false, bit))
        assertEquals(ResizeBarrier.Input.RESTART, barrier.input(12, true, bit))
        barrier.presented(12) { generation, frame -> generation == 7 && frame == 12 }
        assertEquals(size, barrier.finish(true))
        assertEquals(names, barrier.remaining(names))
    }

    @Test fun formatBarrierRequiresMatchingTaggedIdrAndSurfacePresentation() {
        val barrier = ResizeBarrier()
        val size = VideoSize(1920, 1080, 60)
        val next = requireNotNull(VideoFormat.of(512))
        assertTrue(barrier.prepare(size, next))
        assertEquals(ResizeBarrier.Input.ACCEPT, barrier.input(39, false, 1, current = true))
        assertEquals(ResizeBarrier.Input.DROP, barrier.input(40, true, 512))
        assertTrue(barrier.arm(1, 41, size))
        assertEquals(ResizeBarrier.Input.DROP, barrier.input(42, true, 1))
        assertEquals(ResizeBarrier.Input.NEED_IDR, barrier.input(43, false, 512))
        assertEquals(ResizeBarrier.Input.RESTART, barrier.input(44, true, 512))
        barrier.presented(43) { _, _ -> error("stale frame") }
        assertNull(barrier.finish(true))
        assertTrue(barrier.prepare(size, VideoFormat.of(1)))
        assertFalse(barrier.arm(1, 45, size))
        assertTrue(barrier.arm(2, 45, size))
        assertEquals(ResizeBarrier.Input.DROP, barrier.input(46, true, 512))
        assertEquals(ResizeBarrier.Input.RESTART, barrier.input(47, true, 1))
        barrier.presented(47) { generation, frame -> generation == 2 && frame == 47 }
        assertEquals(size, barrier.finish(true))
    }
}
