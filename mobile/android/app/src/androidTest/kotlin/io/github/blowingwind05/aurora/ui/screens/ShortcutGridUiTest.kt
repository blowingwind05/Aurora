// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test

class ShortcutGridUiTest {
    @get:Rule val ui = createComposeRule()

    @Test fun editSelectionNeverDispatchesAndCancelDiscardsDraft() {
        val sent = mutableListOf<List<String>>()
        var editing = false
        ui.setContent {
            ShortcutPanel(mac = false, windows = true, onShortcut = { sent.add(it) }, onEditing = { editing = it })
        }
        ui.onNodeWithText("编辑").performClick()
        ui.onNodeWithText("恢复默认").performClick()
        ui.onNodeWithText("添加").performClick()
        for (key in listOf("Ctrl", "k", "c")) ui.onNodeWithText(key).performClick()
        ui.onNodeWithText("Ctrl+K+C").assertExists()
        ui.onNodeWithText("清空").performClick()
        ui.onNodeWithText("确定").assertIsNotEnabled()
        for (key in listOf("a", "s")) ui.onNodeWithText(key).performClick()
        ui.onNodeWithText("确定").performClick()
        ui.onNodeWithText("A+S").assertIsDisplayed()
        ui.runOnIdle { assertTrue(editing); assertTrue(sent.isEmpty()) }
        ui.onNodeWithText("取消").performClick()
        ui.runOnIdle { assertFalse(editing); assertTrue(sent.isEmpty()) }
    }

    @Test fun dragSwapAndCancelOverBin() {
        val initial = ShortcutDraft(ShortcutHost.Windows.defaults())
        var board by mutableStateOf(initial)
        val taps = mutableListOf<Int>()
        ui.setContent {
            Box(Modifier.fillMaxWidth().testTag("board")) {
                ShortcutGrid(board, rememberLazyGridState(), true, null,
                    onManage = {}, onTap = { taps.add(it) }, onDragChange = {}, onDrop = { board = it })
            }
        }
        val surface = ui.onNodeWithTag("board")
        val origin = surface.fetchSemanticsNode().boundsInRoot.topLeft
        fun centerOf(title: String) = ui.onNodeWithText(title).fetchSemanticsNode().boundsInRoot.center - origin
        val first = centerOf("复制")
        val second = centerOf("粘贴")
        val trash = centerOf("拖到此处移除")
        surface.performTouchInput { down(first); moveTo(second); up() }
        ui.runOnIdle { assertEquals(initial.swap(0, 1), board) }
        surface.performTouchInput { down(second); moveTo(trash); cancel() }
        ui.runOnIdle { assertEquals(initial.swap(0, 1), board) }
        surface.performTouchInput { down(second); moveTo(trash); up() }
        ui.runOnIdle {
            assertEquals(initial.swap(0, 1).remove(1), board)
            assertTrue(taps.isEmpty())
        }
    }
}
