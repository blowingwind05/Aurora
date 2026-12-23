// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.media.*
import io.github.blowingwind05.aurora.model.HostPlatform
import io.github.blowingwind05.aurora.ui.screens.ShortcutHost
import org.junit.Assert.*
import org.junit.Test

class DockKeysTest {
    private val events = mutableListOf<Int>()
    private var fail = -1
    private val keys = DesktopKeyboard(8, { wire, down, _ ->
        assertTrue(wire in 0x8001..0x80FF)
        val vk = wire and 0xff
        events += if (down) vk else -vk
        if (events.size == fail) -1 else 0
    }, { _, _ -> })
    private fun board(mac: Boolean = false) = ComputerKeyState(mac, {
        keys.dispatchDock(it, if (mac) HostPlatform.Mac else HostPlatform.Windows) == DockResult.Sent
    }, { keys.releaseAll() })
    private fun ComputerKeyState.tap(key: String) {
        down(key, 100)
        up(key, 180)
    }

    @Test fun modifiersTapIndependentlyAndOneShotSelectionsDoNotLatchForever() {
        val pc = board()
        pc.tap("Win")
        assertEquals(listOf(91, -91), events)
        events.clear()
        pc.switchCombine()
        pc.tap("Ctrl")
        pc.tap("Ctrl")
        assertTrue(pc.selected.isEmpty())
        pc.tap("Ctrl")
        pc.tap("Shift")
        assertTrue(events.isEmpty())
        pc.tap("Esc")
        assertEquals(listOf(162, 160, 27, -27, -160, -162), events)
        assertTrue(pc.selected.isEmpty())
        assertTrue(pc.combining)
        pc.tap("C")
        assertEquals(listOf(67, -67), events.takeLast(2))
        pc.tap("Alt")
        pc.switchCombine()
        assertFalse(pc.combining)
        assertTrue(pc.selected.isEmpty())
    }

    @Test fun fingersReleaseIndependentlyInBothModes() {
        for (combining in listOf(false, true)) {
            val pc = board()
            events.clear()
            if (combining) pc.switchCombine()
            pc.down("Ctrl", 1)
            pc.down("A", 2)
            pc.down("S", 3)
            pc.up("A", 4)
            pc.up("Ctrl", 5)
            assertEquals(setOf("S"), pc.held)
            pc.down("A", 6)
            pc.up("S", 7)
            pc.up("A", 8)
            assertEquals(listOf(162, 65, 83, -65, -162, 65, -83, -65), events)
            assertTrue(pc.selected.isEmpty())
        }
    }

    @Test fun switchingAndCancellationReleaseHeldKeysAndDiscardOldUps() {
        val pc = board()
        pc.down("Shift", 1)
        pc.down("A", 2)
        pc.down("S", 3)
        pc.reset()
        pc.up("A", 10)
        pc.up("S", 11)
        assertEquals(listOf(160, 65, 83, -83, -65, -160), events)
        pc.switchCombine()
        pc.down("Ctrl", 1)
        pc.up("Ctrl", 2, cancelled = true)
        assertTrue(pc.selected.isEmpty())
        pc.down("S", 3)
        pc.switchCombine()
        assertEquals(listOf(83, -83), events.takeLast(2))
    }

    @Test fun fnIsLocalAndReleasingItFirstDoesNotChangeTheKeyUp() {
        val pc = board(mac = true)
        pc.tap("Fn")
        pc.tap("Backspace")
        pc.tap("Backspace")
        pc.down("Fn", 1)
        pc.down("←", 2)
        pc.up("Fn", 3)
        pc.up("←", 4)
        pc.tap("←")
        assertEquals(listOf(46, -46, 8, -8, 36, -36, 37, -37), events)
        assertEquals(listOf("Home", "End", "PgUp", "PgDn", "Del"),
            listOf("←", "→", "↑", "↓", "Backspace").map(::fnCode))
    }

    @Test fun customChordsPressAllRegularKeysBeforeAnyReleaseAndUnwindFailure() {
        val shortcut = DockKey.Shortcut(listOf("Ctrl", "K", "C"))
        assertEquals(DockResult.Sent, keys.dispatchDock(shortcut, HostPlatform.Windows))
        assertEquals(listOf(162, 75, 67, -67, -75, -162), events)
        events.clear()
        assertEquals(DockResult.Sent, keys.dispatchDock(DockKey.Shortcut(listOf("A", "S")), HostPlatform.Mac))
        assertEquals(listOf(65, 83, -83, -65), events)
        events.clear()
        fail = 3
        assertEquals(DockResult.Failed, keys.dispatchDock(shortcut, HostPlatform.Windows))
        assertEquals(listOf(162, 75, 67, -75, -162), events)
        assertFalse(keys.hasMainKeys)
        assertEquals(0, keys.activeMask)
    }

    @Test fun shortcutDefaultsHaveWireMappingsAndDedicatedActionsNeverInjectKeys() {
        for ((host, slots) in listOf(HostPlatform.Windows to ShortcutHost.Windows, HostPlatform.Mac to ShortcutHost.Mac)) {
            assertEquals(15, slots.defaults().size)
            for (slot in slots.defaults()) {
                events.clear()
                val expected = when (slot.name) {
                    "安全选项" -> DockResult.Security
                    "锁屏" -> DockResult.Lock
                    else -> DockResult.Sent
                }
                assertEquals(slot.name, expected, keys.dispatchDock(DockKey.Shortcut(slot.keys), host))
                assertEquals(expected == DockResult.Sent, events.isNotEmpty())
                if (slot.name == "粘贴") {
                    val mod = if (host == HostPlatform.Mac) 91 else 162
                    assertEquals(listOf(mod, 86, -86, -mod), events)
                }
            }
        }
        events.clear()
        for (combo in listOf(listOf("Ctrl", "Alt", "Del", "X"), listOf("Win", "L", "C"),
                listOf("A", "A"), listOf("bad-key"), emptyList())) {
            assertEquals(DockResult.Invalid, keys.dispatchDock(DockKey.Shortcut(combo), HostPlatform.Windows))
        }
        assertTrue(events.isEmpty())
    }
}
