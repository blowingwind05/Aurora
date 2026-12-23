// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import android.view.KeyEvent
import io.github.blowingwind05.aurora.media.DesktopKeyboard
import io.github.blowingwind05.aurora.media.PhysicalKeyboard
import io.github.blowingwind05.aurora.media.desktopVk
import io.github.blowingwind05.aurora.media.isSecurityShortcut
import io.github.blowingwind05.aurora.media.canType
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.HostStreamProfile
import io.github.blowingwind05.aurora.media.modifierBit
import org.junit.Assert.*
import org.junit.Test

class DesktopKeyboardTest {
    private data class Packet(val wire: Int, val down: Boolean, val mask: Int)
    private val packets = mutableListOf<Packet>()
    private val errors = mutableListOf<Pair<String, Int>>()
    private val fail = mutableSetOf<Int>()
    private val keys = DesktopKeyboard(17, { vk, down, mask ->
        packets += Packet(vk, down, mask)
        if (packets.size in fail) 2 else 0
    }, { stage, code -> errors += stage to code })

    @Test fun commonShortcutsSendOneOrderedPressAndReleaseSequence() {
        for ((vk, mod) in listOf(67 to 2, 86 to 2, 90 to 2, 9 to 4, 9 to 8, 68 to 8)) {
            packets.clear()
            val modifier = mapOf(2 to 0x80A2, 4 to 0x80A4, 8 to 0x805B).getValue(mod)
            assertTrue(keys.tap(vk, mod))
            assertEquals(listOf(Packet(modifier, true, mod), Packet(0x8000 or vk, true, mod),
                Packet(0x8000 or vk, false, mod), Packet(modifier, false, 0)), packets)
        }
        assertTrue(errors.isEmpty())
    }

    @Test fun nestedModifiersUnwindInReverseWithoutTouchingStickyKeys() {
        assertTrue(keys.holdModifier(2, true))
        assertTrue(keys.tap(67, 7))
        assertEquals(listOf(Packet(0x80A2, true, 2), Packet(0x80A0, true, 3), Packet(0x80A4, true, 7),
            Packet(0x8043, true, 7), Packet(0x8043, false, 7), Packet(0x80A4, false, 3),
            Packet(0x80A0, false, 2)), packets)
        assertEquals(2, keys.stickyMask)
        packets.clear()
        assertTrue(keys.tap(86, 0))
        assertEquals(listOf(Packet(0x8056, true, 2), Packet(0x8056, false, 2)), packets)
        assertTrue(keys.holdModifier(2, false))
        assertEquals(Packet(0x80A2, false, 0), packets.last())
        assertEquals(0, keys.stickyMask)
    }

    @Test fun closingReleasesOnlyHeldKeysInReverseAndIsIdempotent() {
        assertTrue(keys.holdModifier(8, true))
        assertTrue(keys.holdModifier(1, true))
        packets.clear()
        assertTrue(keys.releaseAll())
        assertTrue(keys.releaseAll())
        assertEquals(listOf(Packet(0x80A0, false, 8), Packet(0x805B, false, 0)), packets)
        assertEquals(0, keys.stickyMask)
    }

    @Test fun modifierFailureStopsMainKeyAndUnwindsAcceptedPrefix() {
        fail += 2
        assertFalse(keys.tap(67, 3))
        assertEquals(listOf(Packet(0x80A2, true, 2), Packet(0x80A0, true, 3), Packet(0x80A2, false, 0)), packets)
        assertEquals(listOf("modifier_down" to 2), errors)
        assertFalse(keys.pending)
    }

    @Test fun failedMainDownNeverReplaysTheShortcut() {
        fail += 2
        assertFalse(keys.tap(9, 4))
        assertTrue(keys.drain())
        assertEquals(listOf(Packet(0x80A4, true, 4), Packet(0x8009, true, 4), Packet(0x80A4, false, 0)), packets)
        assertEquals(listOf("main_down" to 2), errors)
    }

    @Test fun droppedReleasesAreTheOnlyPacketsRetriedAndBlockNewPresses() {
        fail.addAll(listOf(3, 4, 5))
        assertFalse(keys.tap(68, 8))
        assertTrue(keys.pending)
        assertFalse(keys.tap(90, 2))
        assertTrue(keys.drain())
        assertFalse(keys.pending)
        assertEquals(listOf(Packet(0x805B, true, 8), Packet(0x8044, true, 8),
            Packet(0x8044, false, 8), Packet(0x805B, false, 0),
            Packet(0x8044, false, 8), Packet(0x805B, false, 0), Packet(0x8044, false, 0)), packets)
        assertEquals(listOf("main_up" to 2, "modifier_up" to 2, "main_up" to 2), errors)
    }

    @Test fun stickyMaskFollowsAcceptedEventsEvenWhenCloseFails() {
        fail.addAll(listOf(1, 3))
        assertFalse(keys.holdModifier(2, true))
        assertEquals(0, keys.stickyMask)
        assertTrue(keys.holdModifier(2, true))
        assertFalse(keys.releaseAll())
        assertEquals(2, keys.stickyMask)
        assertTrue(keys.drain())
        assertEquals(0, keys.stickyMask)
        assertEquals(listOf("modifier_down" to 2, "modifier_up" to 2), errors)
    }

    @Test fun senderExceptionNeverAppearsInDiagnostics() {
        val keyboard = DesktopKeyboard(1, { _, _, _ -> error("private payload") },
            { stage, code -> errors += stage to code })
        assertFalse(keyboard.tap(65, 0))
        assertEquals(listOf("main_down" to -3), errors)
    }

    @Test fun manualWinAndMacCmdRemainHeldUntilTheUserReleasesThem() {
        for ((label, letter) in listOf("Win" to 68, "Cmd" to 67)) {
            val bit = modifierBit(label)
            assertEquals(8, bit)
            packets.clear()
            assertTrue(keys.holdModifier(bit, true))
            assertTrue(keys.tap(letter, 0))
            assertTrue(keys.tap(letter, bit))
            assertTrue(keys.holdModifier(bit, false))
            val main = 0x8000 or letter
            assertEquals(listOf(Packet(0x805B, true, 8), Packet(main, true, 8), Packet(main, false, 8),
                Packet(main, true, 8), Packet(main, false, 8), Packet(0x805B, false, 0)), packets)
        }
    }

    @Test fun physicalChordsTrackDownUpAndReleaseOnFocusLoss() {
        val hardware = PhysicalKeyboard(keys::physicalKey)
        assertTrue(hardware.handle(9, KeyEvent.KEYCODE_C, 2, true, 0))
        assertTrue(hardware.handle(9, KeyEvent.KEYCODE_C, 2, true, 1))
        assertFalse(hardware.handle(3, KeyEvent.KEYCODE_C, 0, false, 0))
        assertTrue(hardware.handle(9, KeyEvent.KEYCODE_V, 2, true, 0))
        assertTrue(hardware.handle(9, KeyEvent.KEYCODE_C, 0, false, 0))
        hardware.reset()
        hardware.reset()
        assertFalse(hardware.handle(9, KeyEvent.KEYCODE_V, 0, false, 0))
        assertEquals(listOf(Packet(0x80A2, true, 2), Packet(0x8043, true, 2), Packet(0x8056, true, 2),
            Packet(0x8043, false, 2), Packet(0x8056, false, 2), Packet(0x80A2, false, 0)), packets)
    }

    @Test fun unplugOnlyReleasesTheDepartingKeyboardAndIgnoresItsLateUp() {
        val hardware = PhysicalKeyboard(keys::physicalKey)
        assertTrue(hardware.handle(1, KeyEvent.KEYCODE_C, 2, true, 0))
        assertTrue(hardware.handle(2, KeyEvent.KEYCODE_V, 2, true, 0))
        packets.clear()
        hardware.reset(1)
        assertEquals(listOf(Packet(0x8043, false, 2)), packets)
        assertFalse(hardware.handle(1, KeyEvent.KEYCODE_C, 0, false, 0))
        hardware.reset(2)
        assertEquals(Packet(0x80A2, false, 0), packets.last())
    }

    @Test fun physicalMetaKeysUseWinOrCommandWithoutCapturingReservedActions() {
        val hardware = PhysicalKeyboard(keys::physicalKey)
        for ((code, flags) in listOf(KeyEvent.KEYCODE_BACK to 0, KeyEvent.KEYCODE_HOME to 0,
            KeyEvent.KEYCODE_BUTTON_A to 0, KeyEvent.KEYCODE_VOLUME_UP to 0,
            KeyEvent.KEYCODE_TAB to 4, KeyEvent.KEYCODE_SPACE to 2, KeyEvent.KEYCODE_H to 8,
            KeyEvent.KEYCODE_L to 8, KeyEvent.KEYCODE_FORWARD_DEL to 6))
            assertFalse(hardware.handle(7, code, flags, true, 0))
        assertTrue(packets.isEmpty())
        for (code in listOf(KeyEvent.KEYCODE_D, KeyEvent.KEYCODE_C)) {
            packets.clear()
            assertTrue(hardware.handle(7, code, 8, true, 0))
            assertTrue(hardware.handle(7, code, 0, false, 0))
            assertEquals(Packet(0x805B, true, 8), packets.first())
            assertEquals(Packet(0x805B, false, 0), packets.last())
        }
    }

    @Test fun plainDeleteIsDistinctFromTheUnsupportedSecurityAction() {
        assertEquals(8, desktopVk(KeyEvent.KEYCODE_DEL))
        assertEquals(46, desktopVk(KeyEvent.KEYCODE_FORWARD_DEL))
        assertFalse(isSecurityShortcut(46, 0))
        assertTrue(isSecurityShortcut(46, 6))
        assertTrue(keys.tap(46, 0))
        assertEquals(listOf(Packet(0x802E, true, 0), Packet(0x802E, false, 0)), packets)
        assertTrue(keys.holdModifier(2, true))
        assertTrue(keys.holdModifier(4, true))
        packets.clear()
        assertFalse(keys.tap(46, 0))
        assertTrue(packets.isEmpty())
        assertEquals(6, keys.stickyMask)
    }

    @Test fun onlyOrdinaryKeysWithinTheCurrentControllableSession() {
        val session = ActiveStreamSession(AuroraDevice("host", "Host", online = true),
            HostStreamProfile("host"), "host", 48984, streamEpoch = 17, extendedKeyboardVisible = true)
        assertTrue(session.canType(17))
        assertFalse(session.canType(17, hardware = true))
        val stage = session.copy(extendedKeyboardVisible = false)
        assertTrue(stage.canType(17, hardware = true))
        assertFalse(stage.copy(watchOnly = true).canType(17, hardware = true))
        assertFalse(stage.copy(remoteLocked = true).canType(17, hardware = true))
        assertFalse(session.canType(18))
        assertFalse(session.copy(watchOnly = true).canType(17))
        assertFalse(session.copy(extendedKeyboardVisible = false).canType(17))
        assertFalse(session.copy(remoteLocked = true).canType(17))
        assertFalse(session.copy(unlockBusy = true).canType(17))
        assertFalse(session.copy(connectionError = "offline").canType(17))
        assertFalse(keys.holdModifier(3, true))
        assertFalse(keys.tap(0x8041, 0))
        assertFalse(keys.tap(46, 6))
        assertFalse(keys.tap(65, 16))
        assertTrue(packets.isEmpty())
    }
}
