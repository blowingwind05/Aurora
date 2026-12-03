// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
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
import io.github.blowingwind05.aurora.ui.theme.AuroraColors

/**
 * Clean, Restrained Modal Sheet Host for Home/Device Management Only:
 * All per-host stream settings (resolution, FPS, bitrate, codec, audio, input mode)
 * now live inside the stream screen's edge-peeking floating ball 2-level menu.
 */
@Composable
fun AuroraSheetHost(
    state: AuroraUiState,
    onDismiss: () -> Unit,
    onOpenSheet: (SheetKind, String?) -> Unit,
    onNavigateTool: (AuroraDevice, MobileView) -> Unit,
    onCopyAddress: (String) -> Unit,
    onWakeDevice: (AuroraDevice) -> Unit,
    onRemoveDevice: (AuroraDevice) -> Unit,
    onLaunchApp: (AuroraDevice, SunshineAppEntry) -> Unit,
    onRequestPower: (PowerActionKind) -> Unit,
    onConfirmPower: () -> Unit,
    onAddDirectHost: (String) -> Unit,
    onSelectDraftWallpaper: (WallpaperChoice) -> Unit,
    onImportWallpaperClick: () -> Unit,
    onRestoreWallpaper: () -> Unit,
    onSaveWallpaper: () -> Unit,
    onConfirmDisconnect: () -> Unit,
    onConfirmAddAccount: () -> Unit,
    onConfirmLogout: () -> Unit,
    onOpenExternalUrl: (String) -> Unit,
) {
    val activeSheet = state.activeSheet ?: return
    val targetDevice = state.activeSession?.device ?: state.selectedDevice

    val title = when (activeSheet) {
        SheetKind.DeviceMore -> targetDevice?.name ?: "电脑选项"
        SheetKind.DevicePower -> state.pendingPowerAction?.label ?: "电源操作"
        else -> activeSheet.defaultTitle
    }

    AuroraModalSheet(
        title = title,
        onDismiss = onDismiss,
    ) {
        when (activeSheet) {
            SheetKind.AddHost -> {
                var hostDraft by rememberSaveable { mutableStateOf("") }
                Column(
                    verticalArrangement = Arrangement.spacedBy(12.dp),
                    modifier = Modifier.padding(horizontal = 8.dp, vertical = 6.dp),
                ) {
                    Text(
                        text = "输入被控电脑在同一 Wi-Fi 下的局域网 IP 或 Tailscale 地址：",
                        color = AuroraColors.Muted,
                        fontSize = 12.sp,
                    )
                    BasicTextField(
                        value = hostDraft,
                        onValueChange = { hostDraft = it },
                        textStyle = TextStyle(color = AuroraColors.Ink, fontSize = 14.sp, fontFamily = FontFamily.Monospace),
                        decorationBox = { inner ->
                            Box(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .clip(RoundedCornerShape(8.dp))
                                    .border(1.dp, AuroraColors.InputBorder, RoundedCornerShape(8.dp))
                                    .padding(horizontal = 12.dp, vertical = 12.dp),
                            ) {
                                if (hostDraft.isEmpty()) {
                                    Text(text = "例如 192.168.31.204", color = AuroraColors.Muted, fontSize = 13.sp)
                                }
                                inner()
                            }
                        },
                    )
                    AuroraPrimaryButton(
                        text = "连接并添加",
                        enabled = hostDraft.isNotBlank(),
                        onClick = { onAddDirectHost(hostDraft) },
                        modifier = Modifier.fillMaxWidth(),
                    )
                }
            }

            SheetKind.PinPairing -> {
                val pin = state.activePairingPin ?: "0000"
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
                                    .size(width = 56.dp, height = 64.dp)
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
                if (targetDevice != null) {
                    Column(modifier = Modifier.padding(horizontal = 4.dp)) {
                        targetDevice.lanAddress?.let { lan ->
                            AuroraSettingRow(
                                label = "局域网地址",
                                valueText = lan,
                                onClick = { onCopyAddress(lan) },
                            )
                        }
                        targetDevice.tailscaleAddress?.let { ts ->
                            AuroraSettingRow(
                                label = "Tailscale 地址",
                                valueText = ts,
                                onClick = { onCopyAddress(ts) },
                            )
                        }
                        if (targetDevice.online) {
                            HorizontalDivider(color = AuroraColors.Line, modifier = Modifier.padding(vertical = 4.dp))
                            AuroraSettingRow(
                                label = "远程终端",
                                showChevron = true,
                                onClick = { onNavigateTool(targetDevice, MobileView.Terminal) },
                            )
                            AuroraSettingRow(
                                label = "文件与剪贴板",
                                showChevron = true,
                                onClick = { onNavigateTool(targetDevice, MobileView.FileHub) },
                            )
                            if (targetDevice.supportsPrivacy) {
                                AuroraSettingRow(
                                    label = "隐私屏保壁纸",
                                    showChevron = true,
                                    onClick = { onOpenSheet(SheetKind.Screensaver, targetDevice.id) },
                                )
                            }
                            if (targetDevice.supportsPower) {
                                HorizontalDivider(color = AuroraColors.Line, modifier = Modifier.padding(vertical = 4.dp))
                                PowerActionKind.entries.forEach { action ->
                                    AuroraSettingRow(
                                        label = action.label,
                                        onClick = { onRequestPower(action) },
                                    )
                                }
                            }
                        } else if (!targetDevice.macAddress.isNullOrBlank()) {
                            AuroraSettingRow(
                                label = "发送远程开机唤醒包 (WOL)",
                                onClick = {
                                    onDismiss()
                                    onWakeDevice(targetDevice)
                                },
                            )
                        }
                        HorizontalDivider(color = AuroraColors.Line, modifier = Modifier.padding(vertical = 4.dp))
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            modifier = Modifier
                                .fillMaxWidth()
                                .heightIn(min = 44.dp)
                                .clip(RoundedCornerShape(7.dp))
                                .clickable(role = Role.Button) { onRemoveDevice(targetDevice) }
                                .padding(horizontal = 8.dp),
                        ) {
                            Text(text = "从列表移除", color = AuroraColors.DestructiveRowText, fontSize = 14.sp)
                        }
                    }
                }
            }

            SheetKind.DeviceApps -> {
                if (targetDevice != null) {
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
                                    .clickable { onLaunchApp(targetDevice, app) }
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
                if (action != null && targetDevice != null) {
                    Text(
                        text = "确定要对「${targetDevice.name}」执行「${action.label}」吗？",
                        color = AuroraColors.Muted,
                        fontSize = 13.sp,
                        modifier = Modifier.padding(horizontal = 8.dp, vertical = 8.dp),
                    )
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(horizontal = 8.dp, vertical = 6.dp),
                    ) {
                        AuroraSecondaryButton(text = "取消", onClick = onDismiss, modifier = Modifier.weight(1f))
                        AuroraDangerButton(text = "确认${action.label}", onClick = onConfirmPower, modifier = Modifier.weight(1f))
                    }
                }
            }

            SheetKind.Screensaver -> {
                Column(
                    verticalArrangement = Arrangement.spacedBy(10.dp),
                    modifier = Modifier.padding(horizontal = 8.dp, vertical = 6.dp),
                ) {
                    AuroraWallpaperImage(
                        wallpaperIdOrAsset = state.draftWallpaper.assetPath ?: state.draftWallpaper.id,
                        contentDescription = state.draftWallpaper.title,
                        modifier = Modifier
                            .fillMaxWidth()
                            .aspectRatio(16f / 9f)
                            .clip(RoundedCornerShape(10.dp)),
                    )
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                        AuroraSecondaryButton(text = "恢复默认", onClick = onRestoreWallpaper, modifier = Modifier.weight(1f))
                        AuroraSecondaryButton(text = "从相册选择", onClick = onImportWallpaperClick, modifier = Modifier.weight(1f))
                    }
                    AuroraPrimaryButton(
                        text = if (state.savingWallpaper) "正在同步…" else "保存并同步到电脑",
                        enabled = !state.savingWallpaper,
                        onClick = onSaveWallpaper,
                        modifier = Modifier.fillMaxWidth(),
                    )
                }
            }

            SheetKind.Feedback -> {
                Column(
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                    modifier = Modifier.padding(horizontal = 8.dp, vertical = 6.dp),
                ) {
                    Text(
                        text = "如有连接体验或机型适配问题，欢迎在 GitHub Issues 反馈。",
                        color = AuroraColors.Muted,
                        fontSize = 13.sp,
                    )
                    AuroraPrimaryButton(
                        text = "打开 GitHub Issues",
                        onClick = {
                            onDismiss()
                            onOpenExternalUrl("https://github.com/blowingwind05/Aurora/issues")
                        },
                        modifier = Modifier.fillMaxWidth(),
                    )
                }
            }

            SheetKind.Disconnect -> {
                Text(
                    text = "退出当前远控画面？电脑端运行中的程序不会关闭。",
                    color = AuroraColors.Muted,
                    fontSize = 13.sp,
                    modifier = Modifier.padding(horizontal = 8.dp, vertical = 8.dp),
                )
                Row(
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 8.dp, vertical = 6.dp),
                ) {
                    AuroraSecondaryButton(text = "继续远控", onClick = onDismiss, modifier = Modifier.weight(1f))
                    AuroraDangerButton(text = "退出远控", onClick = onConfirmDisconnect, modifier = Modifier.weight(1f))
                }
            }

            SheetKind.AddAccount -> {
                Text(
                    text = "将在浏览器打开 Tailscale 授权页以绑定新账户。",
                    color = AuroraColors.Muted,
                    fontSize = 13.sp,
                    modifier = Modifier.padding(horizontal = 8.dp, vertical = 8.dp),
                )
                Row(
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 8.dp, vertical = 6.dp),
                ) {
                    AuroraSecondaryButton(text = "取消", onClick = onDismiss, modifier = Modifier.weight(1f))
                    AuroraPrimaryButton(text = "继续授权", onClick = onConfirmAddAccount, modifier = Modifier.weight(1f))
                }
            }

            SheetKind.Logout -> {
                Text(
                    text = "退出后异地组网将断开，同一 Wi-Fi 下的局域网远控不受影响。",
                    color = AuroraColors.Muted,
                    fontSize = 13.sp,
                    modifier = Modifier.padding(horizontal = 8.dp, vertical = 8.dp),
                )
                Row(
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 8.dp, vertical = 6.dp),
                ) {
                    AuroraSecondaryButton(text = "取消", onClick = onDismiss, modifier = Modifier.weight(1f))
                    AuroraDangerButton(text = "退出登录", onClick = onConfirmLogout, modifier = Modifier.weight(1f))
                }
            }
        }
    }
}
