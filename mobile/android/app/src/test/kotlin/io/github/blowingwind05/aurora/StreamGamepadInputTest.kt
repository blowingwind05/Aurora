// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.media

import android.view.KeyEvent
import org.junit.Assert.*
import org.junit.Test

class StreamGamepadInputTest {
    private var ready = true
    private val sent = mutableListOf<PadState>()
    private val pad = StreamGamepadInput({ ready }, { sent.add(it) }).apply {
        bind(1)
        show(1)
        focus(true)
    }

    @Test fun flagsAndRanges() {
        val codes = listOf(19, 20, 21, 22, 108, 109, 106, 107, 102, 103, 110, 96, 97, 99, 100)
        assertEquals(listOf(1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 4096, 8192, 16384, 32768),
            codes.map(::padButton))
        assertEquals(9, hat(1f, -1f))
        assertEquals(6, hat(-1f, 1f))
        assertEquals(0, stick(.12f, .14f))
        assertEquals(-32767, stick(-1.2f, 0f))
        assertEquals(128, pressure(0f, .5f))
        assertEquals(255, pressure(1f, 0f))
        assertFalse(pad.key(1, KeyEvent.KEYCODE_BACK, true))
    }

    @Test fun noNeutralHandshakeAndNoRepeat() {
        pad.motion(2, PadState(lt = 14, lx = 12000))
        pad.key(2, KeyEvent.KEYCODE_BUTTON_A, true)
        pad.key(2, KeyEvent.KEYCODE_BUTTON_A, true, 1)
        assertEquals(2, sent.size)
        assertEquals(PadState(4096, 14, lx = 12000), sent.last())
        pad.key(2, KeyEvent.KEYCODE_BUTTON_R2, true)
        assertEquals(255, sent.last().rt)
        pad.motion(2, PadState(rt = 75))
        assertEquals(PadState(4096, rt = 75), sent.last())
    }

    @Test fun unplugPreservesVirtualAndAcceptsNewDevice() {
        pad.touch(1, PadState(4096, rx = 32000))
        pad.key(2, KeyEvent.KEYCODE_BUTTON_A, true)
        pad.key(2, KeyEvent.KEYCODE_BUTTON_A, false)
        pad.motion(2, PadState(1, lx = 15000))
        assertEquals(PadState(4097, lx = 15000, rx = 32000), sent.last())
        pad.onInputDeviceRemoved(2)
        assertEquals(PadState(4096, rx = 32000), sent.last())
        pad.key(4, KeyEvent.KEYCODE_BUTTON_B, true)
        pad.touch(1, PadState())
        assertEquals(PadState(8192), sent.last())
    }

    @Test fun focusAndSessionBoundaries() {
        pad.key(3, KeyEvent.KEYCODE_BUTTON_B, true)
        pad.focus(false)
        assertEquals(PadState(), sent.last())
        assertFalse(pad.key(3, KeyEvent.KEYCODE_BUTTON_B, true))
        pad.focus(true)
        pad.key(3, KeyEvent.KEYCODE_BUTTON_A, true)
        assertEquals(PadState(4096), sent.last())
        pad.bind(null)
        assertEquals(PadState(), sent.last())
        assertFalse(pad.motion(3, PadState(1)))
        pad.bind(2)
        assertFalse(pad.motion(3, PadState(1)))
        pad.show(2)
        pad.touch(1, PadState(2))
        ready = false
        assertFalse(pad.key(3, KeyEvent.KEYCODE_BUTTON_A, true))
        assertEquals(4, sent.size)
        ready = true
        pad.motion(3, PadState(rt = 10))
        pad.show(null)
        assertEquals(PadState(), sent.last())
    }
}
