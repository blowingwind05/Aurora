// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import android.view.KeyEvent
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import androidx.compose.foundation.layout.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.HostStreamProfile
import io.github.blowingwind05.aurora.ui.screens.StreamKeyboard
import io.github.blowingwind05.aurora.ui.screens.StreamTextEntry
import io.github.blowingwind05.aurora.ui.screens.StreamControlsLayer
import io.github.blowingwind05.aurora.ui.screens.StreamImeView
import io.github.blowingwind05.aurora.ui.screens.streamControlInsets
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test

class StreamImeUiTest {
    @get:Rule val ui = createComposeRule()

    @Test fun landscapeInsetMovesOnlyTheOverlay() {
        var bottom by mutableIntStateOf(0)
        ui.setContent {
            Box(Modifier.size(300.dp, 160.dp)) {
                Box(Modifier.fillMaxSize().testTag("stage"))
                StreamControlsLayer(streamControlInsets(WindowInsets(bottom = 12), WindowInsets(), WindowInsets(bottom = bottom))) {
                    Box(Modifier.fillMaxWidth().height(46.dp).align(Alignment.BottomCenter).testTag("bar"))
                }
            }
        }
        val stage = ui.onNodeWithTag("stage").fetchSemanticsNode().boundsInRoot
        for (height in listOf(30, 80, 120, 48, 0)) {
            ui.runOnIdle { bottom = height }
            assertEquals(stage, ui.onNodeWithTag("stage").fetchSemanticsNode().boundsInRoot)
            val bar = ui.onNodeWithTag("bar").fetchSemanticsNode().boundsInRoot
            assertEquals(stage.bottom - maxOf(12, height), bar.bottom, 1f)
        }
    }

    @Test fun onlyTheStandaloneEditorHasAVisibleTextFieldAndSendButton() {
        val session = ActiveStreamSession(AuroraDevice("pc", "PC", online = true), HostStreamProfile("pc"),
            "host", 48984, extendedKeyboardVisible = true)
        var standalone by mutableStateOf(false)
        ui.setContent {
            if (standalone) {
                StreamTextEntry {}
            } else {
                StreamKeyboard(Modifier, session, onDockKey = { true }, onRelease = {}, imeAllowed = true,
                    onImeCommit = { true }, onCollapse = {})
            }
        }
        ui.onNodeWithText("系统输入法").assertIsSelected()
        ui.onNodeWithText("发送").assertDoesNotExist()
        ui.onNodeWithContentDescription("发送文字到电脑").assertDoesNotExist()
        ui.onNodeWithText("快捷键").performClick().assertIsSelected()
        ui.onNodeWithText("编辑").assertExists()
        ui.onNodeWithText("电脑键盘").performClick().assertIsSelected()
        ui.onNodeWithText("Backspace").assertExists()
        ui.runOnIdle { standalone = true }
        ui.onNodeWithContentDescription("发送文字到电脑").assertExists()
        ui.onNodeWithText("发送").assertExists()
    }

    @Test fun nativeConnectionIgnoresPreeditAndInvalidatesOldCallbacks() {
        val received = mutableListOf<String>()
        lateinit var editor: StreamImeView
        lateinit var first: InputConnection
        ui.setContent {
            AndroidView(factory = { context -> StreamImeView(context) { received.add(it) }.also { editor = it } },
                modifier = Modifier.size(1.dp))
        }
        ui.runOnIdle {
            assertTrue(editor.requestFocus())
            val attrs = EditorInfo()
            first = requireNotNull(editor.onCreateInputConnection(attrs))
            assertTrue(attrs.imeOptions and EditorInfo.IME_FLAG_NO_EXTRACT_UI != 0)
            first.setComposingText("zhong", 1)
            first.deleteSurroundingText(1, 0)
            assertTrue(received.isEmpty())
            first.commitText("中", 1)
            first.sendKeyEvent(KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_SPACE))
            first.sendKeyEvent(KeyEvent(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_SPACE))
            first.performEditorAction(EditorInfo.IME_ACTION_DONE)
            first.deleteSurroundingTextInCodePoints(1, 0)
            val next = requireNotNull(editor.onCreateInputConnection(EditorInfo()))
            assertFalse(first.commitText("stale", 1))
            next.setComposingText("cancel", 1)
            editor.dispose()
            assertFalse(next.commitText("late", 1))
            assertEquals(listOf("中", " ", "\n", "\b"), received)
        }
        ui.onNodeWithText("发送").assertDoesNotExist()
        ui.onNodeWithContentDescription("发送文字到电脑").assertDoesNotExist()
    }
}
