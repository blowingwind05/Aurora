// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.unit.dp
import io.github.blowingwind05.aurora.model.AccountProfile
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.HostResolutionMode
import io.github.blowingwind05.aurora.model.SheetKind
import io.github.blowingwind05.aurora.model.TouchInputMode
import io.github.blowingwind05.aurora.ui.screens.AuroraSheetHost
import io.github.blowingwind05.aurora.ui.screens.DevicesPage
import io.github.blowingwind05.aurora.ui.screens.SettingsPage
import io.github.blowingwind05.aurora.ui.screens.SwitchAccountPage
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Rule
import org.junit.Test

class AuroraMainPagesTest {
    @get:Rule val ui = createComposeRule()
    private val host = AuroraDevice(
        id = "host", name = "工作站", online = true, supportsPower = true,
        supportsFiles = true, supportsClipboard = true, supportsTerminal = true,
        lanAddress = "192.168.1.10", tailscaleAddress = "100.64.0.10",
    )

    @Test
    fun deviceActionsUseTargetAndAvailability() {
        val offline = host.copy(id = "offline", name = "备用机", online = false)
        val actions = mutableListOf<String>()
        ui.setContent {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                DevicesPage(
                    state = AuroraUiState(devices = listOf(host, offline)), onRefresh = {}, onAddHost = {},
                    onConnectDevice = { actions += it.id }, onOpenDeviceApps = {}, onWakeDevice = {},
                    onDeviceTool = { device, tool -> actions += "${device.id} $tool" },
                    onOpenDeviceMore = { actions += "${it.id} 更多工具" },
                )
            }
        }
        ui.onNodeWithText(host.lanAddress!!).assertDoesNotExist()
        ui.onNodeWithText(host.name).performClick()
        for (tool in listOf("文件传输", "终端", "端口映射")) {
            ui.onNodeWithContentDescription("工作站 $tool").performScrollTo().performClick()
            ui.onNodeWithContentDescription("备用机 $tool").assertIsNotEnabled()
        }
        ui.onNodeWithContentDescription("备用机 更多工具").performScrollTo().performClick()
        ui.runOnIdle {
            assertEquals(listOf("host", "host 文件传输", "host 终端", "host 端口映射", "offline 更多工具"), actions)
        }
    }

    @Test
    fun addressesStayInDialogAndCopyOnlyOnSelection() {
        var copied: String? = null
        showTools(host.copy(online = false)) { copied = it }
        ui.onNodeWithText("重启").assertIsNotEnabled()
        ui.onNodeWithText("关机").assertIsNotEnabled()
        ui.onNodeWithText("自动解锁").assertIsNotEnabled()
        ui.onNodeWithText("复制 IP 地址").performClick()
        ui.onNodeWithText(host.lanAddress!!).assertIsDisplayed()
        ui.onNodeWithContentDescription("返回设备工具").performClick()
        ui.runOnIdle { assertNull(copied) }
        ui.onNodeWithText("复制 IP 地址").performClick()
        ui.onNodeWithText(host.tailscaleAddress!!).performClick()
        ui.onNodeWithContentDescription("关闭菜单").assertDoesNotExist()
        ui.runOnIdle { assertEquals(host.tailscaleAddress, copied) }
    }

    @Test
    fun missingDeviceNeverTargetsAnotherHost() {
        showTools(host, selectedId = "removed") {}
        ui.onNodeWithText("设备已不在列表中，请关闭后刷新。").assertIsDisplayed()
        ui.onNodeWithText("关机").assertDoesNotExist()
    }

    @Test
    fun powerConfirmationCannotFollowAChangedSelection() {
        val state = mutableStateOf(AuroraUiState(
            devices = listOf(host), selectedDeviceId = host.id, activeSheet = SheetKind.DeviceMore,
        ))
        showTools(host, model = state) {}
        ui.onNodeWithText("重启").performClick()
        ui.onNodeWithText("确认重启").assertIsDisplayed()
        ui.runOnIdle {
            val other = host.copy(id = "other", name = "另一台电脑")
            state.value = state.value.copy(devices = listOf(other), selectedDeviceId = other.id)
        }
        ui.onNodeWithText("确认重启").assertDoesNotExist()
        ui.onNodeWithText("设备当前无法执行这项操作。").assertIsDisplayed()
    }

    @Test
    fun dragFromContentTopSnapsBackOrCloses() {
        showTools(host) {}
        val item = ui.onNodeWithText("复制 IP 地址")
        val short = with(ui.density) { 20.dp.toPx() }
        val long = with(ui.density) { 105.dp.toPx() }
        item.performTouchInput { swipe(center, center + Offset(0f, short), 350L) }
        item.assertIsDisplayed()
        item.performTouchInput { swipe(center, center + Offset(0f, long), 350L) }
        ui.onNodeWithContentDescription("关闭菜单").assertDoesNotExist()
    }

    @Test
    fun preferencesUseTheSelectedValuesAndDismiss() {
        var state by mutableStateOf(AuroraUiState())
        ui.setContent {
            SettingsPage(
                state, onBack = {},
                onResolution = { state = state.copy(defaultResolution = it) },
                onInput = { state = state.copy(defaultInputMode = it) },
                onToggleHwLowLatency = { state = state.copy(lowLatencyHwDecode = it) },
                onToggleStats = { state = state.copy(defaultShowStats = it) },
            )
        }
        ui.onNodeWithText("默认分辨率").performClick()
        ui.onNodeWithText("720p").performScrollTo().performClick()
        ui.onNodeWithText("默认输入方式").performClick()
        ui.onNodeWithText("游戏键位").performScrollTo().performClick()
        ui.onNodeWithContentDescription("关闭菜单").assertDoesNotExist()
        ui.onNodeWithText("显示性能统计").performClick().assertIsOn()
        ui.runOnIdle {
            assertEquals(HostResolutionMode.P720, state.defaultResolution)
            assertEquals(TouchInputMode.GamingVkPlan, state.defaultInputMode)
        }
    }

    @Test
    fun accountSwitchWaitsForConfirmedIdentity() {
        val first = AccountProfile("a", "甲", "one", "network", "")
        val second = AccountProfile("b", "乙", "two", "network", "", connected = false)
        var state by mutableStateOf(AuroraUiState(signedIn = true, accounts = listOf(first, second), activeAccount = first))
        ui.setContent {
            SwitchAccountPage(state, onBack = {}, onSelectAccount = {
                state = state.copy(switchingAccountId = it.id)
            }, onOpenAddAccount = {})
        }
        ui.onNodeWithText("甲").assertIsSelected()
        ui.onNodeWithText("乙").performClick().assertIsNotEnabled()
        ui.onNodeWithText("甲").assertIsSelected()
        ui.onNodeWithText("添加账户").assertIsNotEnabled()
        ui.runOnIdle { assertEquals(second.id, state.switchingAccountId) }
    }

    private fun showTools(
        device: AuroraDevice,
        selectedId: String = device.id,
        model: androidx.compose.runtime.MutableState<AuroraUiState> = mutableStateOf(AuroraUiState(
            devices = listOf(device), selectedDeviceId = selectedId, activeSheet = SheetKind.DeviceMore,
        )),
        onCopy: (String) -> Unit,
    ) {
        var state by model
        ui.setContent {
            AuroraSheetHost(
                state, onDismiss = { state = state.copy(activeSheet = null) },
                onOpenSheet = { _, _ -> }, onNavigateTool = { _, _ -> }, onCopyAddress = onCopy,
                onWakeDevice = {}, onRemoveDevice = {}, onLaunchApp = { _, _ -> },
                onRequestPower = { state = state.copy(activeSheet = SheetKind.DevicePower, pendingPowerAction = it) },
                onConfirmPower = {}, onAddDirectHost = {}, onSelectDraftWallpaper = {},
                onImportWallpaperClick = {}, onRestoreWallpaper = {}, onSaveWallpaper = {},
                onConfirmDisconnect = {}, onConfirmAddAccount = {}, onConfirmLogout = {}, onOpenExternalUrl = {},
            )
        }
    }
}
