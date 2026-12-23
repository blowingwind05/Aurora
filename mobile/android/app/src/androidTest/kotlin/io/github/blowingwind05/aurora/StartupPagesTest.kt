// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.graphics.toPixelMap
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.ui.components.AuroraAvatar
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import io.github.blowingwind05.aurora.model.*
import io.github.blowingwind05.aurora.ui.screens.DevicesPage
import io.github.blowingwind05.aurora.ui.screens.TailscaleAccountPage
import org.junit.Rule
import org.junit.Test

class StartupPagesTest {
    @get:Rule val ui = createComposeRule()
    private val cold = StartupDisplay(HomePhase.Checking)
    private val account = AccountProfile("id", "Alex", "alex@example.org", "work", "")
    private val host = AuroraDevice("host", "工作站", online = true)

    @Test fun avatarInkIsCentered() {
        val letter = mutableStateOf("C")
        ui.setContent { AuroraAvatar(letter.value, 26.dp, 13.sp) }
        for (value in listOf("C", "林", "g")) {
            ui.runOnIdle { letter.value = value }
            val pixels = ui.onNodeWithContentDescription(value).captureToImage().toPixelMap()
            val rows = (0 until pixels.height).filter { y ->
                (0 until pixels.width).any { x ->
                    val c = pixels[x, y]
                    c.alpha > 0.9f && c.blue - c.red > 0.3f
                }
            }
            check(kotlin.math.abs(rows.first() + rows.last() + 1 - pixels.height) <= 3)
        }
    }

    @Test fun upgradeWithoutSnapshotNeverShowsLoginOrEmptyStateWhileRestoring() {
        val state = mutableStateOf(AuroraUiState(startup = cold))
        val accountTab = mutableStateOf(false)
        ui.setContent {
            if (accountTab.value) TailscaleAccountPage(state.value, {}, {}, {}, {}, {})
            else DevicesPage(state.value, {}, {}, { _, _ -> }, {}, {})
        }
        for (backend in listOf("NoState", "Starting", null, "Running")) {
            ui.runOnIdle {
                state.value = state.value.copy(startup = state.value.startup.observe(backend, account, "owner"),
                    signedIn = backend == "Running", activeAccount = account)
            }
            for (tab in listOf(false, true)) {
                ui.runOnIdle { accountTab.value = tab }
                ui.onAllNodesWithText("登录 Tailscale").assertCountEquals(0)
                ui.onNodeWithText("登录后连接设备").assertDoesNotExist()
                ui.onNodeWithText("还没有发现其他 Aurora 设备").assertDoesNotExist()
            }
        }
        ui.runOnIdle {
            accountTab.value = false
            state.value = AuroraUiState(startup = cold.observe("NeedsLogin"))
        }
        ui.onNodeWithText("登录 Tailscale").assertIsEnabled()
    }

    @Test fun localReplyMakesOnlyThePairedCardClickableWhileStarting() {
        val live = host.copy(serverUuid = "known", lanAddress = "192.168.0.10", certSha256Hex = "pin")
        val offline = host.copy(id = "other", name = "笔记本", serverUuid = "offline")
        val cache = cold.observe("Running", account, "owner").discovered(listOf(live, offline), false)
        val starting = cold.copy(preview = cache.preview, earlyLanIds = setOf(live.id))
        var tapped: AuroraDevice? = null
        val state = AuroraUiState(startup = starting, devices = listOf(live), activeAccount = account)
        ui.setContent { DevicesPage(state, {}, { tapped = it }, { _, _ -> }, {}, {}) }
        ui.onNodeWithText("工作站").assertIsEnabled().performClick()
        ui.onNodeWithText("笔记本").assertIsNotEnabled()
        ui.runOnIdle { check(tapped == live) }
    }

    @Test fun cachedCardsAreInertUntilTheLiveListArrives() {
        val confirmed = cold.observe("Running", account, "owner").discovered(listOf(host), false)
        val state = mutableStateOf(AuroraUiState(startup = cold.copy(preview = confirmed.preview)))
        ui.setContent { DevicesPage(state.value, {}, {}, { _, _ -> }, {}, {}) }
        repeat(2) {
            ui.onNodeWithText("工作站").assertIsNotEnabled()
            ui.onNodeWithContentDescription("工作站 更多工具").assertIsNotEnabled()
            ui.onNodeWithText("在线").assertDoesNotExist()
            ui.onNodeWithText("离线").assertExists()
            ui.onNodeWithText("待确认").assertDoesNotExist()
            ui.onNodeWithText("正在确认账户…").assertDoesNotExist()
            ui.onNodeWithText("正在查找设备…").assertDoesNotExist()
            ui.runOnIdle {
                state.value = state.value.copy(startup = state.value.startup.observe("Running", account, "owner"),
                    signedIn = true, activeAccount = account)
            }
        }
        ui.runOnIdle { state.value = state.value.copy(startup = confirmed, devices = listOf(host)) }
        ui.onNodeWithText("工作站").assertIsEnabled()
        ui.onNodeWithText("在线").assertExists()
    }
}
