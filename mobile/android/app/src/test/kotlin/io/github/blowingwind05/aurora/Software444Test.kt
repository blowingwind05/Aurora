// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.media.*
import org.junit.Assert.*
import org.junit.Test

class Software444Test {
    private val bit = AuroraNative.VF_H265_REXT8_444
    private val unknown = DecoderCandidate("unknown", true, false, true, true)
    private val hardware = DecoderCandidate("hardware", true, true, true, true)
    private val size = VideoSize(2560, 1440, 30)

    @Test fun softwareOnlyCoversSdrHevc444AndDoesNotClaimRealtimeThroughput() {
        for (format in VideoFormat.all) {
            val names = orderedDecoders(format.bit, emptyList())
            if (format.bit != bit) {
                assertTrue(names.isEmpty())
                continue
            }
            val software = names.single()
            assertEquals(SOFTWARE_444, software.name)
            assertTrue(software.known)
            assertFalse(software.hardware || software.rate || software.adaptive)
        }
        val formats = DecoderFormats(bit or 4096 or 16384, bit or 4096, 4096)
        assertEquals(bit, formats.pick(formats.possible, 4096, false, 444, false)?.bit)
    }

    @Test fun adaptiveHevc420RequiresConfirmedTargetHardwareAheadOfSoftware() {
        val platform = hardware.copy(name = "platform", hardware = false)
        val fixed = hardware.copy(name = "fixed", adaptive = false)
        val names = orderedDecoders(bit, listOf(unknown, platform, fixed, hardware))
        assertTrue(canAdaptDecoder(bit, names, "hardware"))
        assertFalse(canAdaptDecoder(bit, names, "unknown"))
        assertFalse(canAdaptDecoder(bit, names, "platform"))
        assertFalse(canAdaptDecoder(bit, names, "fixed"))
        assertFalse(canAdaptDecoder(bit, names, "absent"))
        assertFalse(canAdaptDecoder(bit, names.reversed(), "hardware"))
        assertTrue(canAdaptDecoder(AuroraNative.VF_H265_MAIN, listOf(unknown), "unknown"))

        val hevc420 = requireNotNull(VideoFormat.of(AuroraNative.VF_H265_MAIN))
        val av1 = requireNotNull(VideoFormat.of(AuroraNative.VF_AV1_MAIN8))
        val target = requireNotNull(VideoFormat.of(bit))
        val order = names.map { it.name }
        val rebuild = decoderOrderForSwitch(hevc420, target, order)
        assertEquals(SOFTWARE_444, rebuild.first())
        assertEquals(SOFTWARE_444, decoderOrderForSwitch(
            VideoFormat.of(AuroraNative.VF_H265_MAIN10), target, order).first())
        assertEquals(order.filterNot { it == SOFTWARE_444 }, rebuild.drop(1))
        assertEquals(order, decoderOrderForSwitch(av1, target, order))
    }

    @Test fun unconfirmedHardwareComesAfterSoftwareButRemainsAvailable() {
        val platformSoftware = hardware.copy(name = "platform", hardware = false)
        val names = orderedDecoders(bit, listOf(unknown, platformSoftware, unknown)).map { it.name }
        assertEquals(listOf(SOFTWARE_444, "platform", "unknown"), names)
        val barrier = ResizeBarrier()
        barrier.startFailed(SOFTWARE_444)
        assertEquals(listOf("platform", "unknown"), barrier.remaining(names))
    }

    @Test fun confirmedHardwareCanFallBackToSoftwareAtAnIdrAndAcknowledgeDelayedOutput() {
        val names = orderedDecoders(bit, listOf(unknown, hardware)).map { it.name }
        assertEquals(listOf("hardware", SOFTWARE_444, "unknown"), names)
        val barrier = ResizeBarrier()
        assertTrue(barrier.prepare(size, VideoFormat.of(bit)))
        assertTrue(barrier.arm(4, 10, size))
        assertEquals(ResizeBarrier.Input.RESTART, barrier.input(10, true, bit))
        barrier.decoderFailed("hardware", false, names)
        assertFalse(barrier.rejected)
        assertEquals(SOFTWARE_444, barrier.remaining(names).first())
        assertEquals(ResizeBarrier.Input.NEED_IDR, barrier.input(11, false, bit))
        assertEquals(ResizeBarrier.Input.RESTART, barrier.input(12, true, bit))
        val frames = SoftwareFrames()
        frames.queue(12, 1.5f)
        assertFalse(frames.consume(-1L))
        assertEquals(ResizeBarrier.Input.ACCEPT, barrier.input(13, false, bit))
        frames.queue(13, 2.5f)
        assertTrue(frames.consume(12L))
        assertEquals(1.5f, frames.hostMs, 0f)
        barrier.presented(12) { generation, number -> generation == 4 && number == 12 }
        assertEquals(setOf("hardware"), barrier.failedNames())
        assertEquals(size, barrier.finish(true))
        assertTrue(barrier.failedNames().isEmpty())
    }

    @Test fun unsignedOutputIsDistinctFromWaitErrorAndStaleFrames() {
        val frames = SoftwareFrames()
        frames.queue(-1, 0f)
        assertFalse(frames.consume(-1L))
        assertFalse(frames.consume(-2L))
        assertTrue(frames.consume(0xffffffffL))
        assertFalse(frames.consume(0xffffffffL))
        frames.queue(0, 0f)
        assertTrue(frames.consume(0L))
        frames.queue(1, 0f)
        frames.clear()
        assertFalse(frames.consume(1L))
    }
}
