// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.media.ResizeBarrier
import io.github.blowingwind05.aurora.media.ResizeBarrier.Input
import io.github.blowingwind05.aurora.media.VideoSize
import org.junit.Assert.*
import org.junit.Test

class ResizeBarrierTest {
    private val size = VideoSize(1920, 1080, 60)
    private val barrier = ResizeBarrier()
    private val sent = mutableListOf<Pair<Int, Int>>()
    private fun render(number: Int, success: Boolean = true) {
        barrier.presented(number) { generation, frame ->
            sent += generation to frame
            success
        }
    }

    @Test fun prepareKeepsPlayingAndOnlyMatchingArmStartsHandoff() {
        assertFalse(barrier.arm(1, 100, size))
        assertFalse(barrier.prepare(size.copy(width = 1921)))
        assertFalse(barrier.prepare(size.copy(fps = 0)))
        assertTrue(barrier.prepare(size))
        assertFalse(barrier.prepare(size))
        assertFalse(barrier.arm(0, 100, size))
        assertFalse(barrier.arm(1, -1, size))
        assertFalse(barrier.arm(1, 0x100000000L, size))
        assertFalse(barrier.arm(1, 100, size.copy(height = 720)))
        assertEquals(Input.ACCEPT, barrier.input(99, false))
        assertTrue(barrier.arm(1, 100, size))
        assertFalse(barrier.arm(2, 101, size))
        assertEquals(Input.DROP, barrier.input(99, true))
        assertEquals(Input.NEED_IDR, barrier.input(101, false))
        render(101)
        assertFalse(barrier.switched)
        assertTrue(sent.isEmpty())
    }

    @Test fun laterPresentedFrameCanCompleteAfterMissingIdrCallbackAndFailedSend() {
        barrier.prepare(size)
        barrier.arm(42, 100, size)
        assertEquals(Input.RESTART, barrier.input(105, true))
        render(100)
        render(106)
        assertEquals(Input.DROP, barrier.input(104, true))
        assertEquals(Input.ACCEPT, barrier.input(106, false))
        assertTrue(sent.isEmpty())
        render(106, success = false)
        assertEquals(Input.ACCEPT, barrier.input(107, false))
        render(107)
        render(105)
        assertEquals(listOf(42 to 106, 42 to 107), sent)
        assertEquals(size, barrier.finish(true))
    }

    @Test fun decoderLossDiscardsCallbacksAndRequiresFreshIdr() {
        barrier.prepare(size)
        barrier.arm(1, 10, size)
        barrier.input(10, true)
        barrier.decoderLost()
        render(10)
        assertEquals(Input.NEED_IDR, barrier.input(11, false))
        assertEquals(Input.RESTART, barrier.input(12, true))
        render(10)
        assertTrue(sent.isEmpty())
        assertNull(barrier.finish(true))
    }

    @Test fun failedRestartLeavesRecoveredStreamAloneUntilRetired() {
        barrier.prepare(size)
        barrier.arm(3, 10, size)
        assertEquals(Input.RESTART, barrier.input(10, true))
        barrier.restartFailed()
        assertFalse(barrier.switched)
        assertFalse(barrier.arm(3, 10, size))
        assertFalse(barrier.prepare(size))
        assertEquals(Input.ACCEPT, barrier.input(11, true))
        render(11)
        assertTrue(sent.isEmpty())
        assertNull(barrier.finish(false))
        assertTrue(barrier.prepare(size))
        assertTrue(barrier.arm(4, 12, size))
    }

    @Test fun timeoutRetiresGenerationEvenAfterLocalSend() {
        barrier.prepare(size)
        barrier.arm(9, 10, size)
        barrier.input(10, true)
        render(10)
        assertNull(barrier.finish(false))
        assertEquals(Input.ACCEPT, barrier.input(11, false))
        assertTrue(barrier.prepare(size))
        assertFalse(barrier.arm(9, 10, size))
        assertFalse(barrier.arm(8, 10, size))
        assertTrue(barrier.arm(10, 11, size))
        render(10)
        assertEquals(listOf(9 to 10), sent)
    }

    @Test fun serialsWrapAndHalfRangeIsAmbiguous() {
        barrier.prepare(size)
        assertTrue(barrier.arm(-1, 0xffffffffL, size))
        assertEquals(Input.RESTART, barrier.input(-1, true))
        assertEquals(Input.ACCEPT, barrier.input(0, false))
        assertEquals(Input.DROP, barrier.input(-1, false))
        render(0)
        assertEquals(listOf(-1 to 0), sent)
        barrier.finish(true)
        barrier.prepare(size)
        assertFalse(barrier.arm(Int.MAX_VALUE, 0, size))
        assertTrue(barrier.arm(1, 0, size))
        assertEquals(Input.DROP, barrier.input(Int.MIN_VALUE, true))
    }

    @Test fun comparesVisibleDimensionsIncludingInclusiveCrop() {
        assertTrue(size.matches(1920, 1080))
        assertTrue(size.matches(1920, 1088, bottom = 1079))
        assertTrue(size.matches(1928, 1088, 4, 4, 1923, 1083))
        assertFalse(size.matches(1920, 1088))
        assertFalse(size.matches(1280, 720))
        assertFalse(size.matches(1280, 720, right = 1919, bottom = 1079))
    }
}
