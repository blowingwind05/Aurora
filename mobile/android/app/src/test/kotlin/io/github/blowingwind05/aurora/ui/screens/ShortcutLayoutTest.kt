// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import org.junit.Assert.*
import org.junit.Test

class ShortcutLayoutTest {
    private val win = ShortcutHost.Windows
    private val mac = ShortcutHost.Mac

    @Test fun defaultsMatchEachComputer() {
        assertEquals(listOf("Ctrl+C", "Ctrl+V", "Ctrl+X", "Ctrl+Z", "Ctrl+Y", "Ctrl+A", "Ctrl+S", "Ctrl+F",
            "Alt+Tab", "PrtSc", "Win+Shift+S", "Win+Tab", "Win+D", "Ctrl+Alt+Del", "Win+L"),
            win.defaults().map { it.chord })
        assertEquals(listOf("Cmd+C", "Cmd+V", "Cmd+X", "Cmd+Z", "Cmd+Shift+Z", "Cmd+A", "Cmd+S", "Cmd+F",
            "Cmd+Tab", "Cmd+Shift+3", "Cmd+Shift+4", "Cmd+Space", "Cmd+Opt+Esc", "Ctrl+Cmd+Q", "Cmd+H"),
            mac.defaults().map { it.chord })
        assertEquals(listOf("安全选项", "锁屏"), win.defaults().takeLast(2).map { it.name })
        assertFalse(ShortcutHost.Other.defaults().any { "Win" in it.keys || "Del" in it.keys })
        assertFalse(ShortcutHost.Other.accepts(listOf("Alt", "Ctrl", "Del")))
    }

    @Test fun oneChordWithSeveralMainKeysAndReversibleSelection() {
        val layout = ShortcutDraft(win.defaults())
        val adding = layout.edit(15).toggle("K").toggle("Ctrl").toggle("C")
        assertEquals(listOf("Ctrl", "K", "C"), win.ordered(adding.keys))
        assertEquals(listOf("K", "C"), adding.toggle("Ctrl").keys)
        assertTrue(adding.clear().keys.isEmpty())
        assertSame(layout, layout.accept(adding.clear(), win))
        val added = layout.accept(adding.copy(name = " 组合 "), win)
        assertEquals(16, added.slots.size)
        assertEquals("组合", added.slots.last().name)
        assertEquals(listOf("Ctrl", "K", "C"), added.slots.last().keys)
        val ordinary = layout.edit(15).toggle("A").toggle("S")
        assertEquals("A+S", layout.accept(ordinary, win).slots.last().title)
        assertEquals(15, layout.slots.size)
        assertEquals("甲乙丙丁戊😀", shortcutName("甲乙丙丁戊😀庚"))
    }

    @Test fun cancelAndResetKeepPersistedBoardsIndependent() {
        val saved = ShortcutHost.entries.associate { it.storageKey to it.encode(it.defaults()) }.toMutableMap()
        assertEquals(3, saved.size)
        for (host in ShortcutHost.entries) assertEquals(host.defaults(), host.decode(saved[host.storageKey]))
        val original = ShortcutDraft(win.decode(saved[win.storageKey]))
        val draft = original.swap(2, 11).remove(5)
        assertEquals(original.slots[11], draft.slots[2])
        assertEquals(original.slots[6], draft.slots[5])
        assertEquals(original.slots[2], draft.slots[10])
        draft.edit(0).toggle("A")
        assertEquals("Ctrl+C", draft.slots[0].chord)
        assertEquals(original.slots, win.decode(saved[win.storageKey]))
        saved[win.storageKey] = win.encode(draft.slots)
        assertEquals(draft.slots.map { it.keys }, win.decode(saved[win.storageKey]).map { it.keys })
        assertEquals(mac.defaults(), mac.decode(saved[mac.storageKey]))
        assertEquals(15, win.defaults().size)
        assertEquals(14, win.decode(saved[win.storageKey]).size)
        assertEquals(emptyList<ShortcutSlot>(), mac.decode(mac.encode(emptyList())))
    }

    @Test fun malformedOrForeignLayoutsNeverBecomeCommands() {
        assertEquals(mac.defaults(), mac.decode(win.encode(win.defaults())))
        for (malformed in listOf("{}", "[", """[["x", ["Fn"]]]""", """[["x", ["X", "X"]]]""",
            """[["x", ["Ctrl+C"]]]""", """[["x", []]]""", """[["x", [1]]]""")) {
            assertEquals(win.defaults(), win.decode(malformed))
        }
        val symbols = listOf(ShortcutSlot(0, "符号+", listOf("Shift", "=", "\\", "/", "←")))
        assertEquals(symbols, win.decode(win.encode(symbols)))
        assertTrue(mac.accepts(listOf("Return", "Home", "End", "PgUp", "PgDn", "Backspace", "Del")))
    }

    @Test fun onlyFastVerticalSwipeOfOverflowScrolls() {
        assertEquals(ShortcutGesture.Tap, shortcutGesture(6f, 0f, 300, true, 1f))
        assertEquals(ShortcutGesture.Tap, shortcutGesture(0f, 13f, 40, true, 2f))
        assertEquals(ShortcutGesture.Scroll, shortcutGesture(0f, 14f, 179, true, 2f))
        assertEquals(ShortcutGesture.Drag, shortcutGesture(0f, 14f, 180, true, 2f))
        assertEquals(ShortcutGesture.Drag, shortcutGesture(0f, 14f, 80, false, 2f))
        assertEquals(ShortcutGesture.Drag, shortcutGesture(14f, 4f, 40, true, 2f))
    }

    @Test fun previewOnlySwapsWithCurrentTargetAndOutsideReleaseCancels() {
        val original = ShortcutDraft(win.defaults())
        val area = ShortcutGeometry(600f, 95f, 44f, 103f, 40f, 276f, 6f, 1f)
        fun drag(x: Float, y: Float, to: Int = 4) = area.position(1, to, x, y, 33f, 22f, 66)
        assertEquals(original.swap(1, 4), drag(320f, 20f).drop(original))
        assertEquals(original.swap(1, 12), drag(320f, 77f, 12).drop(original))
        for (outside in listOf(drag(-1f, 50f), drag(601f, 90f), drag(300f, -10f), drag(300f, 144f))) {
            assertSame(original, outside.drop(original))
            assertFalse(outside.armed)
            assertTrue(outside.left in 6f..528f && outside.top in 0f..99f)
        }
        assertEquals(99f, drag(301f, 143f).top, 0f)
        assertFalse(drag(161f, 115f).armed)
        assertTrue(drag(162f, 115f).armed)
        assertEquals(original.remove(1), drag(200f, 112f).drop(original))
        assertSame(original, drag(100f, 112f).drop(original))
    }

    @Test fun liftedKeyArmsOnlyAfterQuarterHeightAndDeletesOriginal() {
        val area = ShortcutGeometry(600f, 95f, 44f, 103f, 40f, 276f, 6f, 1f)
        // Lift tapers near the bin. The bottom reaches 114px at pointer y=84.833…
        fun at(y: Float) = area.position(4, 7, 300f, y, 33f, 10f, 66)
        assertFalse(at(84.8f).armed)
        assertTrue(at(84.9f).armed)
        val draft = ShortcutDraft(win.defaults())
        assertEquals(draft.remove(4), at(86f).drop(draft))
        assertEquals(draft.swap(4, 7), at(80f).drop(draft))
    }
}
