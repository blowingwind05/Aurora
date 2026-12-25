// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import android.content.Context
import android.graphics.BitmapFactory
import io.github.blowingwind05.aurora.model.WallpaperChoice
import io.github.blowingwind05.aurora.viewmodel.encodeFrame
import io.github.blowingwind05.aurora.model.WallpaperCrop
import io.github.blowingwind05.aurora.ui.screens.StreamWallpaperEditor
import io.github.blowingwind05.aurora.viewmodel.PrivacyPictures
import io.github.blowingwind05.aurora.protocol.PrivacyStyle
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.height
import java.util.UUID
import androidx.test.platform.app.InstrumentationRegistry
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.HostStreamProfile
import io.github.blowingwind05.aurora.ui.screens.VideoSettings
import io.github.blowingwind05.aurora.model.HostResolutionMode
import io.github.blowingwind05.aurora.model.RemoteDisplay
import io.github.blowingwind05.aurora.ui.screens.InputSettings
import io.github.blowingwind05.aurora.viewmodel.readHostPicture
import io.github.blowingwind05.aurora.viewmodel.writeHostPicture
import io.github.blowingwind05.aurora.viewmodel.savedChroma
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.toPixelMap
import androidx.compose.ui.graphics.toArgb
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.unit.dp
import io.github.blowingwind05.aurora.model.AccountProfile
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.HomePreview
import io.github.blowingwind05.aurora.model.StartupDisplay
import io.github.blowingwind05.aurora.model.displayHash
import io.github.blowingwind05.aurora.viewmodel.DeviceRemoval
import io.github.blowingwind05.aurora.viewmodel.accountBinding
import io.github.blowingwind05.aurora.model.PortForwardRuleItem
import io.github.blowingwind05.aurora.ui.screens.MorePage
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
    fun screensaverKeepsUhdPreviewsAndSendsOnlyOpaqueCustomFrames() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        for (preset in WallpaperChoice.Screensavers) {
            val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
            context.assets.open(requireNotNull(preset.assetPath)).use { BitmapFactory.decodeStream(it, null, bounds) }
            assertEquals(preset.id, 3840, bounds.outWidth)
            assertEquals(preset.id, 2160, bounds.outHeight)
        }
        val bitmap = android.graphics.Bitmap.createBitmap(640, 480, android.graphics.Bitmap.Config.ARGB_8888)
        val bytes = encodeFrame(bitmap, WallpaperCrop(2f), 2560).png
        assertEquals(2, bytes[25].toInt())
        val frame = BitmapFactory.decodeByteArray(bytes, 0, bytes.size)
        assertEquals(320, frame.width)
        assertEquals(180, frame.height)
        assertEquals(android.graphics.Color.BLACK, frame.getPixel(0, 0))
    }

    @Test
    fun screensaverScrollAndRemovalAreIndependentOfSaving() {
        val photo = WallpaperChoice("custom-test", "测试图", customUri = "file:///missing.png")
        var state by mutableStateOf(AuroraUiState(pictures = listOf(photo)))
        val paired = host.copy(certSha256Hex = "ab".repeat(32), supportsCustomScreensaver = true)
        var removed = 0
        ui.setContent {
            Box(Modifier.height(272.dp)) {
                StreamWallpaperEditor(paired, state, { state = state.copy(draftWallpaper = it) },
                    {}, { removed++ }, { state = state.copy(savingWallpaper = true) })
            }
        }
        val save = ui.onNodeWithText("保存并应用").assertIsDisplayed().assertIsNotEnabled()
        val before = save.fetchSemanticsNode().boundsInRoot
        ui.onNodeWithText("蓝屏蓝").performScrollTo().performClick()
        save.assertIsEnabled()
        assertEquals(before, save.fetchSemanticsNode().boundsInRoot)
        ui.onNodeWithContentDescription("移除 测试图").assertDoesNotExist()
        ui.onNodeWithText("管理").performScrollTo().performClick()
        ui.onNodeWithContentDescription("测试图").performScrollTo().performClick()
        ui.onNodeWithText("还原取景").assertExists()
        assertEquals(0, removed)
        ui.onNodeWithContentDescription("移除 测试图").performScrollTo().performClick()
        assertEquals(1, removed)
        ui.onNodeWithText("完成").performScrollTo().performClick()
        ui.onNodeWithContentDescription("移除 测试图").assertDoesNotExist()
        save.performClick()
        ui.onNodeWithText("保存中…").assertIsDisplayed()
        ui.runOnIdle { state = state.copy(savingWallpaper = false, wallpaperApplied = false) }
        ui.onNodeWithText("重试").assertIsDisplayed()
        ui.runOnIdle { state = state.copy(wallpaperApplied = true) }
        ui.onNodeWithText("已应用").assertIsDisplayed()
    }

    @Test
    fun privateFramesAreScopedToDeviceAndCacheHintsToCertificate() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val id = "custom-" + UUID.randomUUID()
        val prefs = context.getSharedPreferences(id, Context.MODE_PRIVATE)
        val library = PrivacyPictures(context, prefs)
        val file = java.io.File(context.filesDir, "privacy-pictures/$id.png")
        try {
            file.parentFile!!.mkdirs()
            val bmp = android.graphics.Bitmap.createBitmap(320, 180, android.graphics.Bitmap.Config.ARGB_8888)
            file.outputStream().use { check(bmp.compress(android.graphics.Bitmap.CompressFormat.PNG, 100, it)) }
            prefs.edit().putString("picture_ids", id).putInt("$id.w", 320).putInt("$id.h", 180).apply()
            val picture = library.list().single().copy(crop = WallpaperCrop(2f, .2f, -.3f))
            val image = library.prepare(picture) as PrivacyStyle.Image
            val first = WallpaperChoice.Screensavers.first()
            assertEquals(first, library.selection("pc", library.list()))
            library.applied("pc", "AA", picture, image)
            val reopened = PrivacyPictures(context, prefs)
            assertEquals(picture, reopened.selection("pc", reopened.list()))
            assertEquals(first, reopened.selection("other", reopened.list()))
            assertNull(reopened.digest("other", "aa"))
            assertNull(reopened.digest("pc", "bb"))
            assertEquals(image.digest, reopened.digest("pc", "aa"))
            reopened.applied("pc", "AA", first, reopened.prepare(first))
            assertEquals(image.digest, reopened.digest("pc", "aa"))
            assertEquals(picture, reopened.framed("pc", reopened.list().single()))
            // A valid local hit needs no source decode.
            file.delete()
            assertEquals(image.digest, (reopened.prepare(picture) as PrivacyStyle.Image).digest)
            reopened.remove(id)
            assertEquals(0, reopened.list().size)
        } finally {
            library.remove(id)
            context.deleteSharedPreferences(id)
        }
    }

    @Test
    fun deviceActionsUseTargetAndAvailability() {
        val offline = host.copy(id = "offline", name = "备用机", online = false, macAddress = "02:00:00:00:00:01")
        val actions = mutableListOf<String>()
        ui.setContent {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                DevicesPage(
                    state = AuroraUiState(devices = listOf(host, offline)), onRefresh = {},
                    onConnectDevice = { actions += it.id },
                    onDeviceTool = { device, tool -> actions += "${device.id} $tool" },
                    onOpenDeviceMore = { actions += "${it.id} 更多工具" },
                )
            }
        }
        ui.onNodeWithText("远程开机").assertDoesNotExist()
        ui.onNodeWithContentDescription("添加电脑").assertDoesNotExist()
        ui.onNodeWithText(host.lanAddress!!).assertDoesNotExist()
        ui.onNodeWithText(host.name).performClick()
        for (tool in listOf("文件传输", "终端", "端口映射")) {
            ui.onNodeWithContentDescription("工作站 $tool").performScrollTo().assertIsNotEnabled()
            ui.onNodeWithContentDescription("备用机 $tool").assertIsNotEnabled()
        }
        ui.onNodeWithContentDescription("备用机 更多工具").performScrollTo().performClick()
        ui.runOnIdle {
            assertEquals(listOf("host", "offline 更多工具"), actions)
        }
    }

    @Test
    fun inputKeepsClipboardWithoutDuplicateKeyboardOrTextActions() {
        val session = io.github.blowingwind05.aurora.model.ActiveStreamSession(
            host, io.github.blowingwind05.aurora.model.HostStreamProfile(host.id), "192.168.1.10", 48984,
            clipboardPaired = true,
        )
        var toggled = false
        ui.setContent {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                InputSettings(
                    session, onMode = {},
                    clipboardReady = true, onClipboardSync = { toggled = it },
                )
            }
        }
        ui.onAllNodes(hasText("剪贴板", substring = true)).assertCountEquals(1)
        ui.onNodeWithText("同步剪贴板").performScrollTo().assertIsOff().performClick()
        ui.onNodeWithText("发送文字").assertDoesNotExist()
        ui.onNodeWithText("快捷扩展键盘").assertDoesNotExist()
        ui.runOnIdle { assertEquals(true, toggled) }
    }

    @Test
    fun performanceRouteAndSecondColumnShareTheSameLeadingEdge() {
        val session = ActiveStreamSession(host, HostStreamProfile(host.id), "192.168.1.10", 48984)
        ui.setContent {
            io.github.blowingwind05.aurora.ui.screens.PerformanceDetails(
                "Tailscale · Peer Relay", session,
                io.github.blowingwind05.aurora.core.AuroraNative.ReceiveStats(5994, 19200, 8, 0, 2100), "HEVC")
        }
        fun left(text: String) = ui.onNodeWithText(text, useUnmergedTree = true).fetchSemanticsNode().boundsInRoot.left
        val start = left("Tailscale · Peer Relay")
        for (label in listOf("网络丢帧", "接收帧率", "平均解码耗时")) assertEquals(start, left(label), 1f)
        check(left("连接路径") < start)
    }

    @Test
    fun filePageHasNoClipboardActionsOrPreview() {
        ui.setContent {
            io.github.blowingwind05.aurora.ui.screens.AuroraFileScreen(AuroraUiState(), host, {}, {}, {})
        }
        ui.onAllNodes(hasText("剪贴板", substring = true) or hasContentDescription("剪贴板", substring = true)).assertCountEquals(0)
    }

    @Test
    fun activeRuleDoesNotEnablePortMappingInMore() {
        val rule = PortForwardRuleItem("id", "test", host.id, host.name, "127.0.0.1", 80, 8080, true)
        ui.setContent {
            MorePage(AuroraUiState(portForwards = listOf(rule)), { error("disabled") }, {}, {}, {}, {}, {})
        }
        ui.onNodeWithText("端口映射").assertIsNotEnabled()
        ui.onNodeWithText("导出日志").assertIsEnabled()
    }

    @Test
    fun addressesStayInDialogAndCopyOnlyOnSelection() {
        var copied: String? = null
        showTools(host.copy(online = false, macAddress = "02:00:00:00:00:01")) { copied = it }
        ui.onNodeWithText("远程开机").assertDoesNotExist()
        ui.onAllNodes(hasText("剪贴板", substring = true) or hasContentDescription("剪贴板", substring = true)).assertCountEquals(0)
        ui.onNodeWithText("重启").assertIsNotEnabled()
        ui.onNodeWithText("关机").assertIsNotEnabled()
        ui.onNodeWithText("自动解锁").assertIsEnabled()
        ui.onNodeWithText("未设置").assertIsDisplayed()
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
    fun onlyOfflineToolsOfferLocalRemovalAndBrowserLinkIsIndependent() {
        val account = AccountProfile("a", "甲", "one", "network", "")
        val owner = displayHash(accountBinding(account)!!)
        val device = host.copy(presenceUuid = "presence", tailnetPeerId = host.id)
        val state = mutableStateOf(AuroraUiState(
            signedIn = true, activeAccount = account, selectedDeviceId = device.id, devices = listOf(device),
            startup = StartupDisplay(preview = HomePreview(owner, account.name, account.login, "", emptyList())),
            activeSheet = SheetKind.DeviceMore,
        ))
        var url: String? = null
        var removed: DeviceRemoval? = null
        showTools(device, model = state, openUrl = { url = it }, remove = { removed = it }) {}
        ui.onNodeWithText("移除设备").assertDoesNotExist()
        ui.runOnIdle {
            state.value = state.value.copy(devices = listOf(device.copy(online = false, canStream = false)))
        }
        val entry = ui.onNodeWithText("移除设备").performScrollTo()
        val shutdown = ui.onNodeWithText("关机").assertIsNotEnabled()
        assertEquals(true, entry.fetchSemanticsNode().boundsInRoot.top > shutdown.fetchSemanticsNode().boundsInRoot.bottom)
        entry.performClick()
        ui.onNodeWithText("要移除「工作站」吗？").assertIsDisplayed()
        ui.onNodeWithText("这台电脑再次上线时，会自动回到设备列表。").assertIsDisplayed()
        ui.onNodeWithText("前往 Tailscale 管理设备").performClick()
        ui.runOnIdle {
            assertEquals("https://login.tailscale.com/admin/machines", url)
            assertNull(removed)
        }
        ui.onNodeWithText("取消").performClick()
        ui.onNodeWithText("移除").assertDoesNotExist()
        ui.runOnIdle {
            assertNull(removed)
            state.value = state.value.copy(activeSheet = SheetKind.DeviceMore)
        }
        ui.onNodeWithText("移除设备").performScrollTo().performClick()
        ui.onNodeWithText("移除").performClick()
        ui.runOnIdle {
            assertEquals(device.id, removed?.id)
            assertEquals(owner, removed?.owner)
        }
    }

    @Test
    fun removalDoesNotFollowADeviceBackOnline() {
        val account = AccountProfile("a", "甲", "one", "network", "")
        val owner = displayHash(accountBinding(account)!!)
        val offline = host.copy(online = false, canStream = false, presenceUuid = "presence")
        val state = mutableStateOf(AuroraUiState(
            signedIn = true, activeAccount = account, selectedDeviceId = offline.id, devices = listOf(offline),
            startup = StartupDisplay(preview = HomePreview(owner, account.name, account.login, "", emptyList())),
            activeSheet = SheetKind.DeviceMore,
        ))
        showTools(offline, model = state) {}
        ui.onNodeWithText("移除设备").performScrollTo().performClick()
        ui.onNodeWithText("移除").assertExists()
        ui.runOnIdle { state.value = state.value.copy(devices = listOf(host)) }
        ui.onNodeWithText("移除").assertDoesNotExist()
    }

    @Test
    fun unlockPasswordSheetOpensFromDeviceTools() {
        showTools(host) {}
        ui.onNodeWithText("自动解锁").performClick()
        ui.onNodeWithText("自动解锁").assertIsDisplayed()
        ui.onNodeWithText("锁屏时自动解锁").assertIsDisplayed()
        ui.onNodeWithText("输入锁屏密码或 PIN").assertIsDisplayed()
        ui.onNodeWithText("保存").assertIsNotEnabled()
        ui.onNodeWithContentDescription("显示密码").assertIsDisplayed()
        ui.onNodeWithText("清除密码").assertDoesNotExist()
        ui.onNodeWithText("取消").assertDoesNotExist()
        ui.onNodeWithText(host.name).assertDoesNotExist()
        ui.onNodeWithContentDescription("关闭菜单").performClick()
        ui.onNodeWithText("保存").assertDoesNotExist()
    }

    @Test
    fun streamPasswordSheetKeepsSavedActionsAndOmitsAutomaticSwitch() {
        val session = ActiveStreamSession(
            host, HostStreamProfile(host.id, hasSavedPassword = true), "192.168.1.10", 48984,
        )
        showTools(host, model = mutableStateOf(AuroraUiState(
            devices = listOf(host), selectedDeviceId = host.id,
            activeSession = session, activeSheet = SheetKind.UnlockPassword,
        ))) {}
        ui.onNodeWithText("更新解锁密码").assertIsDisplayed()
        ui.onNodeWithText("输入新密码").assertIsDisplayed()
        ui.onNode(isToggleable()).assertDoesNotExist()
        ui.onNodeWithText("取消").assertDoesNotExist()
        val clear = ui.onNodeWithText("清除密码").performScrollTo().assertHasClickAction()
        val save = ui.onNodeWithText("保存").performScrollTo().assertIsEnabled()
        val left = clear.fetchSemanticsNode().boundsInRoot
        val right = save.fetchSemanticsNode().boundsInRoot
        assertEquals(true, left.right <= right.left)
        assertEquals(left.center.y, right.center.y, 1f)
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
    fun inputChoicesShareOneRowAndHideNativeOnMac() {
        var session by mutableStateOf(ActiveStreamSession(host,
            HostStreamProfile(host.id, inputMode = TouchInputMode.NativeTouch), "host", 48984))
        var advertised by mutableStateOf(true)
        ui.setContent {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                InputSettings(session, onMode = {},
                    clipboardReady = false, onClipboardSync = {}, nativeAvailable = advertised)
            }
        }
        fun bounds(label: String) = ui.onNodeWithText(label).getUnclippedBoundsInRoot()
        val first = bounds("触控板")
        val firstWidth = first.right - first.left
        for (title in listOf("直接触控", "原生触控")) {
            val item = bounds(title)
            check(item.top == first.top && item.left > first.left)
            check(kotlin.math.abs((item.right - item.left - firstWidth).value) <= 1f)
            check(kotlin.math.abs((item.bottom - item.top).value - 60f) <= 1f)
        }
        ui.onNodeWithText("原生触控").assertIsSelected()
        ui.onNodeWithText("关闭").assertIsSelected().assertIsNotEnabled()
        for (title in listOf("游戏键位", "虚拟手柄")) ui.onNodeWithText(title).assertIsNotEnabled()
        check(bounds("暂不可用").top >= bounds("关闭").bottom)
        ui.runOnIdle { session = session.copy(device = host.copy(platform = "macOS")) }
        ui.onNodeWithText("原生触控").assertDoesNotExist()
        ui.onNodeWithText("直接触控").assertIsSelected()
        check(bounds("触控板").let { it.right - it.left } > firstWidth)
        ui.runOnIdle { session = session.copy(device = host); advertised = false }
        ui.onNodeWithText("原生触控").assertDoesNotExist()
    }

    @Test
    fun displayNamesKeepSeparateActionsAndResolutionGridIsTwoByTwo() {
        val primary = RemoteDisplay("7", "内置显示器")
        val virtual = RemoteDisplay("8", "Aurora Virtual Display ".repeat(4), isVirtual = true, removable = true)
        val session = ActiveStreamSession(host, HostStreamProfile(host.id), "host", 48984,
            activeDisplay = primary, sessionDisplays = listOf(primary, virtual), canResize = true)
        var selected: String? = null
        var removed: String? = null
        ui.setContent {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                VideoSettings(session, { selected = it.id }, {}, { removed = it.id }, { _, _, _, _ -> }, {}, {})
            }
        }
        fun bounds(label: String) = ui.onNodeWithText(label).getUnclippedBoundsInRoot()
        check(bounds(primary.name).bottom <= bounds(virtual.name).top)
        assertEquals(bounds(primary.name).left, bounds(virtual.name).left)
        ui.onNodeWithContentDescription("关闭" + virtual.name).performScrollTo().performClick()
        ui.runOnIdle { assertEquals("8", removed); assertNull(selected) }
        ui.onNodeWithText(virtual.name).performClick()
        ui.runOnIdle { assertEquals("8", selected) }
        check(bounds("跟随主机").top == bounds("720p").top)
        check(bounds("1080p").top == bounds("2K").top)
        check(bounds("720p").bottom <= bounds("2K").top)
        ui.onNodeWithText("4K").assertDoesNotExist()
        ui.onNodeWithText("铺满全屏").assertDoesNotExist()
    }

    @Test
    fun resolutionChipsKeepTheirFillAcrossRefreshAndSelectionChanges() {
        var active by mutableStateOf(ActiveStreamSession(host, HostStreamProfile(host.id),
            "127.0.0.1", 55000, canResize = true))
        ui.setContent {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                VideoSettings(active, {}, {}, {}, { _, _, _, _ -> }, {}, {})
            }
        }
        fun checkFill(title: String, selected: Boolean) {
            val node = ui.onNodeWithText(title).performScrollTo()
            if (selected) node.assertIsSelected() else node.assertIsNotSelected()
            val pixels = node.captureToImage().toPixelMap()
            val expected = if (selected) AuroraColors.Selected else AuroraColors.Paper
            assertEquals(expected.toArgb(), pixels[pixels.width / 2, pixels.height / 8].toArgb())
        }
        for (mode in listOf(null, HostResolutionMode.P720, null)) {
            ui.runOnIdle { active = active.copy(pendingResolution = mode, switchingDisplay = mode != null) }
            checkFill("跟随主机", mode == null)
            checkFill("720p", mode != null)
        }
    }

    @Test
    fun qualityPanelOrdersPictureControlsAndTogglesSessionHdr() {
        var active by mutableStateOf(ActiveStreamSession(host, HostStreamProfile(host.id),
            "127.0.0.1", 55000, safetySessionId = "test", canConfigureHdr = true))
        ui.setContent {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                VideoSettings(active, {}, {}, {}, { mode, fps, chroma, hdr ->
                    assertNull(mode)
                    assertNull(fps)
                    assertNull(chroma)
                    active = active.copy(choices = active.choices.copy(hdr = hdr))
                }, {}, {})
            }
        }
        val order = listOf("色度采样", "视频码率", "自适应码率", "HDR")
        val positions = order.map { ui.onNodeWithText(it).getUnclippedBoundsInRoot().top }
        positions.zipWithNext().forEach { (above, below) -> check(above < below) }
        ui.onNodeWithText("HDR 10-bit").assertDoesNotExist()
        val hdr = ui.onNodeWithText("HDR").performScrollTo().assertIsOff()
        hdr.performClick().assertIsOn()
        hdr.performClick().assertIsOff()
        ui.runOnIdle { active = active.copy(watchOnly = true) }
        hdr.assertIsNotEnabled()
    }

    @Test
    fun streamControlsShowLatestChoiceAndAllowReversalWhileWaiting() {
        var active by mutableStateOf(ActiveStreamSession(host, HostStreamProfile(host.id),
            "127.0.0.1", 55000, safetySessionId = "test", videoChroma = 420))
        var requested: Boolean? = null
        ui.setContent {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                VideoSettings(active, {}, {}, {}, { _, _, chroma, _ ->
                    active = active.copy(choices = active.choices.copy(chroma = chroma))
                }, {}, {
                    requested = it
                    active = if (active.changingAdaptive) active.copy(choices = active.choices.copy(adaptive = it))
                        else active.copy(changingAdaptive = true)
                })
            }
        }
        val toggle = ui.onNodeWithText("自适应码率")
        toggle.performScrollTo().assertIsOn().performClick()
        toggle.assertIsOff().assertIsEnabled()
        ui.runOnIdle { assertEquals(false, requested) }
        toggle.performClick().assertIsOn()
        ui.runOnIdle {
            assertEquals(true, requested)
            active = active.copy(changingAdaptive = false, hostProfile = active.hostProfile.copy(adaptiveBitrate = false))
        }
        toggle.assertIsOn().assertIsEnabled()
        ui.onNodeWithText("4:4:4").assertIsNotEnabled()
        ui.runOnIdle {
            active = active.copy(canConfigureChroma = true, pendingChroma = 444, switchingDisplay = true)
        }
        toggle.assertIsEnabled()
        ui.onNodeWithText("4:4:4").assertIsSelected()
        ui.onNodeWithText("4:2:0").performScrollTo().assertIsEnabled().performClick()
        ui.runOnIdle {
            active = active.copy(pendingChroma = null, switchingDisplay = false, videoChroma = 444)
        }
        ui.onNodeWithText("4:2:0").assertIsSelected()
        ui.onNodeWithText("4:4:4").assertIsNotSelected()
    }

    @Test
    fun pictureSettingsAreIsolatedByHostAndOnlyConfirmedChromaIsRemembered() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val name = "picture-test-${java.util.UUID.randomUUID()}"
        val prefs = context.getSharedPreferences(name, Context.MODE_PRIVATE)
        try {
            val first = prefs.readHostPicture("first")
            assertEquals(HostResolutionMode.FollowHost, first.resolutionMode)
            assertEquals(60, first.fps)
            assertNull(first.bitrateOverrideKbps)
            assertNull(prefs.savedChroma("first"))
            assertEquals(true, first.adaptiveBitrate)
            val saved = first.copy(resolutionMode = HostResolutionMode.P1080, fps = 120,
                bitrateOverrideKbps = 18000, yuv444Enabled = true, adaptiveBitrate = false)
            prefs.edit().writeHostPicture(saved, 444).apply()
            assertEquals(saved, prefs.readHostPicture("first"))
            assertEquals(first.copy(hostKey = "second"), prefs.readHostPicture("second"))
            prefs.edit().writeHostPicture(first, null).apply()
            assertEquals(444, prefs.savedChroma("first"))
            prefs.edit().writeHostPicture(first, 420).apply()
            assertEquals(420, prefs.savedChroma("first"))
            assertEquals(first, prefs.readHostPicture("first"))
        } finally {
            context.deleteSharedPreferences(name)
        }
    }

    @Test
    fun preferencesUseTheSelectedValuesAndDismiss() {
        var state by mutableStateOf(AuroraUiState())
        ui.setContent {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                SettingsPage(
                    state, onBack = {},
                    onVideo = { state = state.copy(defaultVideo = it) },
                    onInput = { state = state.copy(defaultInputMode = it) },
                    onToggleHwLowLatency = { state = state.copy(lowLatencyHwDecode = it) },
                )
            }
        }
        listOf("默认分辨率", "默认帧率", "默认码率", "色度采样", "自适应码率").forEach {
            ui.onNodeWithText(it).assertDoesNotExist()
        }
        ui.onNodeWithText("编码格式").assertDoesNotExist()
        ui.onNodeWithText("默认输入方式").performScrollTo().performClick()
        ui.onNodeWithText("游戏键位").assertDoesNotExist()
        ui.onNodeWithText("虚拟手柄").assertDoesNotExist()
        ui.onNodeWithText("直接触控").assertExists()
        ui.onNodeWithText("原生触控").performScrollTo().performClick()
        ui.onNodeWithContentDescription("关闭菜单").assertDoesNotExist()
        ui.onNodeWithText("显示性能统计").assertDoesNotExist()
        ui.runOnIdle {
            assertEquals(TouchInputMode.NativeTouch, state.defaultInputMode)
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
        openUrl: (String) -> Unit = {},
        remove: (DeviceRemoval) -> Unit = { error("unexpected device removal") },
        onCopy: (String) -> Unit,
    ) {
        var state by model
        ui.setContent {
            AuroraSheetHost(
                state, onDismiss = { state = state.copy(activeSheet = null) },
                onOpenSheet = { kind, id -> state = state.copy(activeSheet = kind,
                    selectedDeviceId = id ?: state.selectedDeviceId) },
                onNavigateTool = { _, _ -> }, onCopyAddress = onCopy,
                onRequestPower = { state = state.copy(activeSheet = SheetKind.DevicePower, pendingPowerAction = it) },
                onConfirmPower = {}, onConfirmRemoval = remove, onSelectDraftWallpaper = {},
                onImportWallpaper = {}, onRemovePicture = {}, onSaveWallpaper = {},
                onConfirmDisconnect = {}, onConfirmAddAccount = {}, onConfirmLogout = {}, onOpenExternalUrl = openUrl,
            )
        }
    }
}
