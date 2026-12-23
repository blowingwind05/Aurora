package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.media.StreamPointerInput
import io.github.blowingwind05.aurora.model.TouchInputMode
import org.junit.Assert.*
import org.junit.Test

class StreamPointerInputTest {
    private val events = mutableListOf<String>()
    private val input = StreamPointerInput(
        mouse = { x, y -> events += "move $x $y" },
        left = { events += "left $it" },
        touch = { t, id, _, _, _ -> events += "touch $t $id" },
        pen = { t, tool, _, _, _, _, _ -> events += "pen $t $tool" },
    )

    @Test fun fallbackPreservesPreferenceAndOrder() {
        val preferred = TouchInputMode.fromLabel("原生触控")
        assertEquals(TouchInputMode.NativeTouch, preferred)
        assertEquals(TouchInputMode.DirectTouch, preferred.effective(false))
        assertEquals(preferred, preferred.effective(true))
        val base = listOf(TouchInputMode.Touchpad, TouchInputMode.DirectTouch)
        assertEquals(base + preferred, TouchInputMode.defaultModes)
        assertEquals(base + preferred, TouchInputMode.sessionModes(true))
        assertEquals(base, TouchInputMode.sessionModes(false))
        for (old in listOf("游戏键位", "虚拟手柄", "游戏", "手柄", "GamingVkPlan", "VirtualGamepad")) {
            assertEquals(TouchInputMode.Touchpad, TouchInputMode.fromLabel(old))
        }
        assertEquals(TouchInputMode.DirectTouch, TouchInputMode.fromLabel("触屏直连"))
    }

    @Test fun trackpadTargetsTheDrawnTipWithoutAccumulatingHostMotion() {
        input.bind(5)
        assertFalse(input.trackpad(5, .5f, .5f))
        input.confirm(false)
        assertTrue(input.trackpad(5, .5f, .5f))
        assertTrue(input.trackpad(5, .8f, 0f))
        assertTrue(input.trackpad(5, 1.1f, -.1f))
        assertTrue(input.trackpad(5, .8f, 0f))
        input.bind(6)
        assertFalse(input.trackpad(5, .4f, .7f))
        assertFalse(input.trackpad(6, Float.NaN, 0f))
        assertTrue(input.trackpad(6, 0f, 1f))
        assertEquals(listOf("move 16383 16383", "move 26213 0", "move 32766 0",
            "move 26213 0", "move 0 32766"), events)
    }

    @Test fun directDragIgnoresOtherFingersAndReleasesOnce() {
        input.bind(5)
        input.confirm(true)
        input.direct(5, AuroraNative.TOUCH_EVENT_DOWN, 3, 0f, 1f)
        input.direct(5, AuroraNative.TOUCH_EVENT_DOWN, 4, 1f, 1f)
        input.direct(5, AuroraNative.TOUCH_EVENT_UP, 4, 1f, 1f)
        input.direct(5, AuroraNative.TOUCH_EVENT_MOVE, 3, .5f, .5f)
        input.cancel()
        input.cancel()
        input.direct(5, AuroraNative.TOUCH_EVENT_UP, 3, 0f, 1f)
        assertEquals(listOf("move 0 32766", "left true", "move 16383 16383", "left false"), events)
    }

    @Test fun handoffCancelsBothChannelsAndRequiresFreshConfirmation() {
        input.confirm(true)
        assertNull(input.ready.value)
        input.bind(5)
        fun down(epoch: Long, id: Int, tool: Int = 0) =
            input.nativeContact(epoch, AuroraNative.TOUCH_EVENT_DOWN, id, .4f, .3f, .8f, tool)
        down(5, 1)
        down(5, 2)
        down(5, 3, AuroraNative.PEN_TOOL_PEN)
        input.reset()
        input.bind(6)
        assertNull(input.ready.value)
        down(6, 1)
        input.confirm(false)
        down(6, 1)
        input.reset()
        input.confirm(true)
        input.bind(7)
        down(5, 1)
        input.bind(null)
        down(7, 1)
        assertEquals(listOf("touch 1 1", "touch 1 2", "pen 1 1", "touch 7 0", "pen 7 1"), events)
    }
}
