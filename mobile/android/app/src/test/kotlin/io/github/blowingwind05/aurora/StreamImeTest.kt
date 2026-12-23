// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.LayoutDirection
import io.github.blowingwind05.aurora.media.DesktopKeyboard
import io.github.blowingwind05.aurora.media.StreamIme
import io.github.blowingwind05.aurora.ui.screens.streamControlInsets
import org.junit.Assert.*
import org.junit.Test

class StreamImeTest {
    private val events = mutableListOf<String>()
    private val keyboard = DesktopKeyboard(9, send = { vk, down, mask ->
        assertEquals(if (vk == 0x80A2 && down) 2 else 0, mask)
        events += (if (down) "+" else "-") + (vk - 0x8000)
        0
    }, failure = { stage, code -> error("$stage $code") }, sendText = { events += it; 0 })
    private val input = StreamIme(keyboard::commitIme)

    @Test fun chineseCandidatesStayLocalAndOnlyTheFinalCommitIsSent() {
        for (text in listOf("n", "ni", "niha", "nihao")) assertTrue(input.compose(text))
        assertTrue(input.delete(1, 0, false))
        assertEquals("niha", input.composing)
        input.action(" ")
        input.action("\n")
        assertTrue(events.isEmpty())
        input.commit("你好")
        input.finish()
        input.commit("")
        assertEquals(listOf("你好"), events)
        assertEquals("", input.composing)
    }

    @Test fun cancellingClearingOrClosingNeverFlushesPreeditOrAcceptsLateCommits() {
        input.compose("pinyin")
        input.finish()
        input.compose("english")
        input.commit("")
        input.compose("stale")
        input.close()
        assertFalse(input.commit("迟到"))
        assertFalse(input.delete(1, 0, true))
        assertFalse(input.action(" "))
        assertTrue(events.isEmpty())
    }

    @Test fun codePointAndUtf16BackspaceNeverSplitAnEmoji() {
        for (points in listOf(true, false)) {
            input.compose("中😀")
            assertTrue(input.delete(1, 0, points))
            assertEquals("中", input.composing)
            assertTrue(input.delete(12, 0, points))
            assertEquals("", input.composing)
        }
        assertTrue(events.isEmpty())
        input.commit("𠮷😀")
        assertEquals(listOf("𠮷😀"), events)
    }

    @Test fun whitespaceBackspaceAndReturnRetainWireOrder() {
        input.commit(" 左  右 ")
        input.action(" ")
        input.commit("一\r\n二\n")
        input.delete(2, 0, true)
        assertEquals(listOf(" 左  右 ", "+32", "-32", "一", "+13", "-13", "二", "+13", "-13",
            "+8", "-8", "+8", "-8"), events)
        assertFalse(input.delete(Int.MAX_VALUE, 0, false))
    }

    @Test fun failedOrStickyInputCannotReplayTextOrSendFollowingKeys() {
        val errors = mutableListOf<Pair<String, Int>>()
        val rejecting = DesktopKeyboard(7, { _, _, _ -> error("unexpected key") },
            { stage, code -> errors += stage to code }, sendText = { -2 })
        assertFalse(rejecting.commitIme("未发送\n后续"))
        assertEquals(listOf("ime_commit" to -2), errors)
        keyboard.holdModifier(2, true)
        assertFalse(input.commit("blocked"))
        keyboard.releaseAll()
        assertEquals(listOf("+162", "-162"), events)
    }

    @Test fun landscapeOverlayUsesOneAnimatedBottomInset() {
        val density = Density(2f)
        for (height in listOf(720, 1080)) {
            for (bottom in listOf(0, 48, 200, 348, 440, 120, 0)) {
                val insets = streamControlInsets(WindowInsets(bottom = 48), WindowInsets(left = 52), WindowInsets(bottom = bottom))
                assertEquals(height - maxOf(48, bottom), height - insets.getBottom(density))
                assertEquals(52, insets.getLeft(density, LayoutDirection.Ltr))
            }
        }
    }
}
