// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.IconButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.MobileView
import io.github.blowingwind05.aurora.model.PowerActionKind
import io.github.blowingwind05.aurora.model.SheetKind
import io.github.blowingwind05.aurora.model.SunshineAppEntry
import io.github.blowingwind05.aurora.model.WallpaperChoice
import io.github.blowingwind05.aurora.ui.components.AuroraDangerButton
import io.github.blowingwind05.aurora.ui.components.AuroraModalSheet
import io.github.blowingwind05.aurora.ui.components.AuroraPrimaryButton
import io.github.blowingwind05.aurora.ui.components.AuroraSecondaryButton
import io.github.blowingwind05.aurora.ui.components.AuroraSettingRow
import io.github.blowingwind05.aurora.ui.components.AuroraWallpaperImage
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors

// Device tools are also accessible directly from the four-action card.
@Suppress("UNUSED_PARAMETER")
@Composable
fun AuroraSheetHost(
    state: AuroraUiState,
    onDismiss: () -> Unit,
    onOpenSheet: (SheetKind, String?) -> Unit,
    onNavigateTool: (AuroraDevice, MobileView) -> Unit,
    onCopyAddress: (String) -> Unit,
    onLaunchApp: (AuroraDevice, SunshineAppEntry) -> Unit,
    onRequestPower: (PowerActionKind) -> Unit,
    onConfirmPower: () -> Unit,
    onSelectDraftWallpaper: (WallpaperChoice) -> Unit,
    onImportWallpaperClick: () -> Unit,
    onRestoreWallpaper: () -> Unit,
    onSaveWallpaper: () -> Unit,
    onConfirmDisconnect: () -> Unit,
    onConfirmAddAccount: () -> Unit,
    onConfirmLogout: () -> Unit,
    onOpenExternalUrl: (String) -> Unit,
    onSaveUnlock: (AuroraDevice, String, Boolean) -> Boolean = { _, _, _ -> false },
    onClearUnlock: (AuroraDevice) -> Boolean = { false },
) {
    val activeSheet = state.activeSheet ?: return
    // Discovery can select the first remaining host. Keep the original identity through confirmation.
    val deviceId = rememberSaveable { state.activeSession?.device?.id ?: state.selectedDeviceId }
    val targetDevice = (state.activeSession?.device ?: state.selectedDevice)?.takeIf { it.id == deviceId }
    var addressesOpen by rememberSaveable(activeSheet, deviceId) { mutableStateOf(false) }
    val showAddresses = activeSheet == SheetKind.DeviceMore && addressesOpen
    val title = when (activeSheet) {
        SheetKind.DeviceMore -> if (showAddresses) "复制 IP 地址" else targetDevice?.name ?: "设备工具"
        SheetKind.DevicePower -> {
            val action = state.pendingPowerAction
            if (targetDevice != null && action != null) "要${action.label}「${targetDevice.name}」吗？" else "电源操作"
        }
        SheetKind.Feedback -> "反馈"
        SheetKind.UnlockPassword -> if (targetDevice?.let { state.profileFor(it).hasSavedPassword } == true)
            "更新解锁密码" else "设置解锁密码"
        SheetKind.AddAccount -> "添加 Tailscale 账户"
        else -> activeSheet.defaultTitle
    }

    AuroraModalSheet(
        title = title,
        onDismiss = onDismiss,
        onBack = if (showAddresses) ({ addressesOpen = false }) else null,
        message = state.toastMessage,
        secureContent = activeSheet == SheetKind.UnlockPassword,
    ) {
        when (activeSheet) {
            SheetKind.PinPairing -> {
                val pin = state.activePairingPin
                if (pin.isNullOrBlank()) {
                    SheetNote("正在等待配对码…")
                    return@AuroraModalSheet
                }
                val hostName = state.activePairingHostName ?: "被控电脑"
                Column(
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(12.dp),
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 10.dp, vertical = 8.dp),
                ) {
                    Text(
                        text = "请打开电脑「$hostName」上的 Aurora 窗口 → 左侧「本机被控」→ Moonlight 配对请求，输入以下 4 位 PIN 并点击「确认配对」：",
                        color = AuroraColors.Muted,
                        fontSize = 13.sp,
                        lineHeight = 19.sp,
                    )
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        pin.toCharArray().forEach { ch ->
                            Box(
                                contentAlignment = Alignment.Center,
                                modifier = Modifier
                                    .weight(1f).heightIn(min = 64.dp)
                                    .clip(RoundedCornerShape(12.dp))
                                    .background(AuroraColors.PresetSelectedFill)
                                    .border(1.dp, AuroraColors.Blue, RoundedCornerShape(12.dp)),
                            ) {
                                Text(
                                    text = ch.toString(),
                                    color = AuroraColors.Blue,
                                    fontSize = 28.sp,
                                    fontWeight = FontWeight.Bold,
                                    fontFamily = FontFamily.Monospace,
                                )
                            }
                        }
                    }
                    Text(
                        text = "电脑端确认后将自动进入桌面远控…",
                        color = AuroraColors.Muted,
                        fontSize = 12.sp,
                    )
                    AuroraSecondaryButton(
                        text = "取消",
                        onClick = onDismiss,
                        modifier = Modifier.fillMaxWidth(),
                    )
                }
            }

            SheetKind.DeviceMore -> {
                if (targetDevice == null) {
                    SheetNote("设备已不在列表中，请关闭后刷新。")
                } else {
                    val addresses = buildList {
                        targetDevice.lanAddress?.trim()?.takeIf { it.isNotEmpty() }?.let { add("局域网" to it) }
                        targetDevice.tailscaleAddress?.trim()?.takeIf { it.isNotEmpty() }?.let { add("Tailscale" to it) }
                        targetDevice.publicIpv6?.takeIf { it.isNotBlank() }?.let { add("公网 IPv6" to it) }
                    }
                    if (addressesOpen) {
                        if (addresses.isEmpty()) SheetNote("暂无可复制的地址")
                        addresses.forEach { (kind, address) ->
                            Row(
                                Modifier.fillMaxWidth().heightIn(min = 52.dp).clip(RoundedCornerShape(6.dp))
                                    .clickable(role = Role.Button, onClickLabel = "复制$kind 地址") {
                                        onDismiss()
                                        onCopyAddress(address)
                                    }.padding(horizontal = 8.dp, vertical = 6.dp),
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(9.dp),
                            ) {
                                Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(2.dp)) {
                                    Text(kind, color = AuroraColors.Ink, fontSize = 14.sp, lineHeight = 19.sp, fontWeight = FontWeight.SemiBold)
                                    Text(address, color = AuroraColors.Muted, fontFamily = FontFamily.Monospace, fontSize = 12.sp, lineHeight = 17.sp)
                                }
                                AuroraIcon(AuroraIconKind.Copy, AuroraColors.Muted, size = 18.dp)
                            }
                        }
                    } else {
                        AuroraSettingRow(
                            "复制 IP 地址", leadingIcon = AuroraIconKind.Copy, enabled = addresses.isNotEmpty(),
                            valueText = if (addresses.isEmpty()) "暂无地址" else "${addresses.size} 个", showChevron = true,
                        ) { addressesOpen = true }
                        val unlock = state.profileFor(targetDevice)
                        AuroraSettingRow(
                            "自动解锁", leadingIcon = AuroraIconKind.KeyRound,
                            valueText = when {
                                unlock.autoUnlockEnabled -> "已开启"
                                unlock.hasSavedPassword -> "已保存"
                                else -> "未设置"
                            }, showChevron = true,
                        ) { onOpenSheet(SheetKind.UnlockPassword, targetDevice.id) }
                        val powerEnabled = targetDevice.online && targetDevice.supportsPower
                        AuroraSettingRow("重启", leadingIcon = AuroraIconKind.RotateCcw, enabled = powerEnabled) {
                            onRequestPower(PowerActionKind.Restart)
                        }
                        AuroraSettingRow("关机", leadingIcon = AuroraIconKind.Power, enabled = powerEnabled) {
                            onRequestPower(PowerActionKind.Shutdown)
                        }
                        if (targetDevice.online && !targetDevice.supportsPower) SheetNote("被控端未提供远程电源控制。")
                        if (targetDevice.online && targetDevice.supportsPower) {
                            listOf(PowerActionKind.Lock, PowerActionKind.Sleep).forEach { action ->
                                AuroraSettingRow(action.label) { onRequestPower(action) }
                            }
                        }
                        if (targetDevice.online && targetDevice.supportsPrivacy) {
                            AuroraSettingRow("隐私屏保壁纸", showChevron = true) {
                                onOpenSheet(SheetKind.Screensaver, targetDevice.id)
                            }
                        }
                        val details = buildList {
                            if (!targetDevice.certSha256Hex.isNullOrBlank()) add("已配对")
                            targetDevice.rttMs?.takeIf { targetDevice.online }?.let { add("延迟 ${it} ms") }
                        }
                        if (details.isNotEmpty()) {
                            HorizontalDivider(color = AuroraColors.Line, modifier = Modifier.padding(vertical = 4.dp))
                            SheetNote(details.joinToString(" · "))
                        }
                    }
                }
            }

            SheetKind.UnlockPassword -> {
                if (targetDevice == null || state.activeSession?.watchOnly == true) {
                    SheetNote("设备已不在列表中，请关闭后刷新。")
                } else {
                    val profile = state.activeSession?.hostProfile ?: state.profileFor(targetDevice)
                    val saved = profile.hasSavedPassword
                    var password by remember(targetDevice.id) { mutableStateOf("") }
                    var visible by remember(targetDevice.id) { mutableStateOf(false) }
                    var automatic by remember(targetDevice.id) {
                        mutableStateOf(state.unlockEnableAfterSave || profile.autoUnlockEnabled)
                    }
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                        Text("连接时自动解锁", Modifier.weight(1f), color = AuroraColors.Ink, fontSize = 14.sp)
                        Switch(checked = automatic, onCheckedChange = { automatic = it })
                    }
                    OutlinedTextField(
                        value = password,
                        onValueChange = { password = it },
                        modifier = Modifier.fillMaxWidth(),
                        singleLine = true,
                        placeholder = { Text(if (saved) "留空以保留已保存密码" else "输入锁屏密码或 PIN", fontSize = 13.sp) },
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Password),
                        visualTransformation = if (visible) VisualTransformation.None else PasswordVisualTransformation(),
                        trailingIcon = {
                            IconButton(onClick = { visible = !visible }) {
                                AuroraIcon(if (visible) AuroraIconKind.EyeOff else AuroraIconKind.Eye,
                                    AuroraColors.Muted, Modifier.semantics {
                                        contentDescription = if (visible) "隐藏密码" else "显示密码"
                                    })
                            }
                        },
                    )
                    AuroraPrimaryButton("保存", onClick = {
                        if (onSaveUnlock(targetDevice, password, automatic)) {
                            password = ""
                            onDismiss()
                        }
                    }, modifier = Modifier.fillMaxWidth(), enabled = saved || password.isNotEmpty())
                    AuroraSecondaryButton("取消", onClick = {
                        password = ""
                        onDismiss()
                    }, modifier = Modifier.fillMaxWidth())
                    if (saved) AuroraDangerButton("清除已保存密码", onClick = {
                        if (onClearUnlock(targetDevice)) {
                            password = ""
                            onDismiss()
                        }
                    }, modifier = Modifier.fillMaxWidth())
                }
            }

            SheetKind.DeviceApps -> {
                if (targetDevice == null || !targetDevice.online || !targetDevice.canStream) {
                    SheetNote("设备当前无法串流。")
                } else {
                    Column(
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                        modifier = Modifier.padding(horizontal = 6.dp, vertical = 4.dp),
                    ) {
                        targetDevice.apps.forEach { app ->
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .clip(RoundedCornerShape(10.dp))
                                    .border(1.dp, AuroraColors.Line, RoundedCornerShape(10.dp))
                                    .clickable(role = Role.Button) { onLaunchApp(targetDevice, app) }
                                    .padding(horizontal = 12.dp, vertical = 11.dp),
                            ) {
                                Column(modifier = Modifier.weight(1f)) {
                                    Text(text = app.title, color = AuroraColors.Ink, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
                                    if (app.subtitle.isNotBlank()) {
                                        Text(text = app.subtitle, color = AuroraColors.Muted, fontSize = 11.sp)
                                    }
                                }
                                Text(text = "连接", color = AuroraColors.Blue, fontSize = 13.sp, fontWeight = FontWeight.SemiBold)
                            }
                        }
                    }
                }
            }

            SheetKind.DevicePower -> {
                val action = state.pendingPowerAction
                if (action == null || targetDevice == null || !targetDevice.online ||
                    (state.activeSession == null && !targetDevice.supportsPower)
                ) {
                    SheetNote("设备当前无法执行这项操作。")
                } else {
                    val note = when (action) {
                        PowerActionKind.Shutdown -> "关机将断开当前连接。重新开机后才能再次连接，请先保存远端工作。"
                        PowerActionKind.Restart -> "重启将断开当前连接，请先保存远端工作。"
                        PowerActionKind.Lock -> "远端设备将进入锁屏状态。"
                        PowerActionKind.Sleep -> "睡眠将断开当前连接，请先保存远端工作。"
                    }
                    ConfirmAction(note, "确认${action.label}", onDismiss, onConfirmPower)
                }
            }

            SheetKind.Screensaver -> {
                if (targetDevice == null || !targetDevice.online) {
                    SheetNote("设备当前不可用。")
                    return@AuroraModalSheet
                }
                val canSync = targetDevice.supportsCustomScreensaver && !targetDevice.certSha256Hex.isNullOrBlank()
                Column(
                    verticalArrangement = Arrangement.spacedBy(10.dp),
                    modifier = Modifier.padding(horizontal = 8.dp, vertical = 6.dp),
                ) {
                    AuroraWallpaperImage(
                        wallpaperIdOrAsset = state.draftWallpaper.assetPath ?: state.draftWallpaper.id,
                        customUri = state.draftWallpaper.customUri,
                        contentDescription = state.draftWallpaper.title,
                        modifier = Modifier
                            .fillMaxWidth()
                            .aspectRatio(16f / 9f)
                            .clip(RoundedCornerShape(10.dp)),
                    )
                    WallpaperChoice.BuiltInPresets.chunked(4).forEach { choices ->
                        Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                            choices.forEach { choice ->
                                val selected = choice.id == state.draftWallpaper.id
                                AuroraWallpaperImage(
                                    choice.assetPath ?: choice.id, contentDescription = choice.title,
                                    modifier = Modifier.weight(1f).aspectRatio(1.4f).clip(RoundedCornerShape(6.dp))
                                        .border(if (selected) 2.dp else 1.dp, if (selected) AuroraColors.Blue else AuroraColors.Line, RoundedCornerShape(6.dp))
                                        .clickable(enabled = !state.savingWallpaper, role = Role.Button) { onSelectDraftWallpaper(choice) },
                                )
                            }
                        }
                    }
                    if (!canSync) SheetNote("请先配对，并确认被控端支持自定义屏保。")
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                        AuroraSecondaryButton(text = "恢复默认", onClick = onRestoreWallpaper, modifier = Modifier.weight(1f), enabled = !state.savingWallpaper)
                        AuroraSecondaryButton(text = "从相册选择", onClick = onImportWallpaperClick, modifier = Modifier.weight(1f), enabled = !state.savingWallpaper)
                    }
                    AuroraPrimaryButton(
                        text = if (state.savingWallpaper) "正在同步…" else "保存并同步到电脑",
                        enabled = canSync && !state.savingWallpaper,
                        onClick = onSaveWallpaper,
                        modifier = Modifier.fillMaxWidth(),
                    )
                }
            }

            SheetKind.Feedback -> {
                val address = "blowingwind05@mail.ustc.edu.cn"
                AuroraSettingRow(address, leadingIcon = AuroraIconKind.Mail) {
                    onDismiss()
                    onOpenExternalUrl("mailto:$address")
                }
                AuroraSettingRow("GitHub Issues", leadingIcon = AuroraIconKind.GitHub) {
                    onDismiss()
                    onOpenExternalUrl("$projectUrl/issues")
                }
            }

            SheetKind.Disconnect -> ConfirmAction(
                "退出当前远控画面？电脑端运行中的程序不会关闭。",
                "退出远控", onDismiss, onConfirmDisconnect, cancelLabel = "继续远控",
            )
            SheetKind.AddAccount -> ConfirmAction(
                "在浏览器登录 Tailscale 并完成授权后，返回 Aurora。",
                "前往登录", onDismiss, onConfirmAddAccount, destructive = false,
            )
            SheetKind.Logout -> ConfirmAction(
                "退出后需要重新登录才能跨网连接。局域网直连不受影响。",
                "退出登录", onDismiss, onConfirmLogout,
            )
        }
    }
}

@Composable
private fun SheetNote(text: String) {
    Text(
        text, Modifier.padding(start = 8.dp, end = 8.dp, top = 4.dp, bottom = 10.dp),
        color = AuroraColors.Muted, fontSize = 13.sp, lineHeight = 18.sp,
    )
}

@Composable
private fun ConfirmAction(
    note: String,
    label: String,
    onCancel: () -> Unit,
    onConfirm: () -> Unit,
    cancelLabel: String = "取消",
    destructive: Boolean = true,
) {
    SheetNote(note)
    Row(Modifier.fillMaxWidth().padding(8.dp), horizontalArrangement = Arrangement.spacedBy(8.dp, Alignment.End)) {
        AuroraSecondaryButton(cancelLabel, onCancel)
        if (destructive) AuroraDangerButton(label, onConfirm)
        else AuroraPrimaryButton(label, onConfirm)
    }
}
