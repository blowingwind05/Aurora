// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.BuildConfig
import io.github.blowingwind05.aurora.model.AccountProfile
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.MobileView
import io.github.blowingwind05.aurora.model.TouchInputMode
import io.github.blowingwind05.aurora.ui.components.AuroraAvatar
import io.github.blowingwind05.aurora.ui.components.AuroraCard
import io.github.blowingwind05.aurora.ui.components.AuroraPrimaryButton
import io.github.blowingwind05.aurora.ui.components.AuroraSettingRow
import io.github.blowingwind05.aurora.ui.components.AuroraSwitch
import io.github.blowingwind05.aurora.ui.components.AuroraWallpaperImage
import io.github.blowingwind05.aurora.ui.components.InlineSpinner
import io.github.blowingwind05.aurora.ui.components.SpinningRefreshButton
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.icons.TailscaleDotMark
import io.github.blowingwind05.aurora.ui.theme.AuroraColors

@Composable
private fun PageHeader(
    title: String,
    onBack: (() -> Unit)? = null,
    backLabel: String = "返回",
    trailing: (@Composable () -> Unit)? = null,
) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween,
        modifier = Modifier
            .fillMaxWidth()
            .heightIn(min = 44.dp)
            .padding(bottom = 14.dp),
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(2.dp),
        ) {
            if (onBack != null) {
                Box(
                    contentAlignment = Alignment.Center,
                    modifier = Modifier
                        .size(40.dp)
                        .clip(RoundedCornerShape(8.dp))
                        .semantics { contentDescription = backLabel }
                        .clickable(role = Role.Button, onClick = onBack),
                ) {
                    AuroraIcon(kind = AuroraIconKind.ChevronLeft, tint = AuroraColors.Ink, size = 18.dp)
                }
            }
            Text(
                text = title,
                color = AuroraColors.Ink,
                fontSize = 24.sp,
                fontWeight = FontWeight.Bold,
                letterSpacing = (-0.4).sp,
            )
        }
        trailing?.invoke()
    }
}

@Composable
private fun GroupHeading(text: String) {
    Text(
        text = text,
        color = AuroraColors.Muted,
        fontSize = 12.sp,
        fontWeight = FontWeight.SemiBold,
        modifier = Modifier.padding(top = 14.dp, bottom = 6.dp, start = 2.dp),
    )
}

// ============================================================================
// 1. 设备页 (DevicesPage — Clean, Zero Mock Data, Works on LAN Without Login)
// ============================================================================

@Composable
fun DevicesPage(
    state: AuroraUiState,
    onRefresh: () -> Unit,
    onAddHost: () -> Unit,
    onConnectDevice: (AuroraDevice) -> Unit,
    onOpenDeviceApps: (AuroraDevice) -> Unit,
    onWakeDevice: (AuroraDevice) -> Unit,
    onDeviceTool: (AuroraDevice, String) -> Unit,
    onOpenDeviceMore: (AuroraDevice) -> Unit,
) {
    Column(modifier = Modifier.fillMaxWidth()) {
        PageHeader(
            title = "设备",
            trailing = {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                    Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier
                            .heightIn(min = 34.dp)
                            .clip(RoundedCornerShape(8.dp))
                            .background(AuroraColors.PresetSelectedFill)
                            .clickable(role = Role.Button, onClick = onAddHost)
                            .padding(horizontal = 12.dp, vertical = 6.dp),
                    ) {
                        Text(
                            text = "+ 添加电脑",
                            color = AuroraColors.Blue,
                            fontSize = 12.sp,
                            fontWeight = FontWeight.SemiBold,
                        )
                    }
                    SpinningRefreshButton(
                        refreshing = state.devicesRefreshing,
                        contentDescription = "刷新设备列表",
                        onClick = onRefresh,
                    )
                }
            },
        )

        if (state.devices.isEmpty()) {
            AuroraEmptyStateCard(
                icon = { AuroraIcon(kind = AuroraIconKind.Monitor, tint = AuroraColors.Muted, size = 34.dp) },
                title = "暂未发现在线电脑",
                subtitle = "请确认电脑已启动 Aurora 并与手机处于同一 Wi-Fi，或点击下方手动输入电脑 IP；跨网远控可在「组网」页登录 Tailscale。",
                actionText = "手动输入电脑 IP",
                onAction = onAddHost,
            )
        } else {
            Column(
                verticalArrangement = Arrangement.spacedBy(14.dp),
                modifier = Modifier.fillMaxWidth(),
            ) {
                state.devices.forEach { device ->
                    AuroraDeviceCard(
                        device = device,
                        onConnect = { onConnectDevice(device) },
                        onOpenApps = { onOpenDeviceApps(device) },
                        onWakeClick = { onWakeDevice(device) },
                        onToolClick = { tool -> onDeviceTool(device, tool) },
                        onMoreClick = { onOpenDeviceMore(device) },
                    )
                }
            }
        }
    }
}

@Composable
private fun AuroraDeviceCard(
    device: AuroraDevice,
    onConnect: () -> Unit,
    onOpenApps: () -> Unit,
    onWakeClick: () -> Unit,
    onToolClick: (String) -> Unit,
    onMoreClick: () -> Unit,
) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(14.dp))
            .background(AuroraColors.White)
            .border(1.dp, AuroraColors.Line, RoundedCornerShape(14.dp)),
    ) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .aspectRatio(1.95f)
                .clickable(
                    enabled = device.online && device.canStream,
                    role = Role.Button,
                    onClick = onConnect,
                ),
        ) {
            AuroraWallpaperImage(
                wallpaperIdOrAsset = device.wallpaperId,
                contentDescription = device.name,
                contentScale = ContentScale.Crop,
                modifier = Modifier.fillMaxSize(),
            )
            if (!device.online) {
                Box(modifier = Modifier.fillMaxSize().background(Color(0x55FFFFFF)))
            }
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .background(
                        Brush.verticalGradient(
                            0.30f to Color.Transparent,
                            0.72f to Color(0x660B1122),
                            1.00f to Color(0xCC0B1122),
                        )
                    ),
            )

            // Status badge (matches desktop DeviceCard.qml)
            val statusColor = if (device.online) AuroraColors.StatusOnline else AuroraColors.DisabledText
            val statusLabel = when {
                !device.online -> "离线"
                device.certSha256Hex != null -> "在线 · 已配对"
                else -> "在线"
            }
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(5.dp),
                modifier = Modifier
                    .align(Alignment.TopStart)
                    .padding(top = 11.dp, start = 11.dp)
                    .clip(RoundedCornerShape(6.dp))
                    .background(AuroraColors.OnlineBadgeBg)
                    .padding(horizontal = 8.dp, vertical = 3.dp),
            ) {
                Box(
                    modifier = Modifier
                        .size(6.dp)
                        .clip(CircleShape)
                        .then(
                            if (device.online) Modifier.background(statusColor)
                            else Modifier.border(1.dp, statusColor, CircleShape)
                        ),
                )
                Text(
                    text = statusLabel,
                    color = statusColor,
                    fontSize = 11.sp,
                    fontWeight = FontWeight.SemiBold,
                )
            }

            if (!device.online && !device.macAddress.isNullOrBlank()) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(4.dp),
                    modifier = Modifier
                        .align(Alignment.TopEnd)
                        .padding(top = 11.dp, end = 11.dp)
                        .clip(RoundedCornerShape(7.dp))
                        .background(AuroraColors.Blue)
                        .clickable(role = Role.Button, onClick = onWakeClick)
                        .padding(horizontal = 10.dp, vertical = 5.dp),
                ) {
                    AuroraIcon(kind = AuroraIconKind.Power, tint = Color.White, size = 12.dp)
                    Text(text = "远程开机", color = Color.White, fontSize = 11.sp, fontWeight = FontWeight.SemiBold)
                }
            } else if (device.online && device.apps.size > 1) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(4.dp),
                    modifier = Modifier
                        .align(Alignment.TopEnd)
                        .padding(top = 11.dp, end = 11.dp)
                        .clip(RoundedCornerShape(7.dp))
                        .background(Color(0xB80F172A))
                        .clickable(role = Role.Button, onClick = onOpenApps)
                        .padding(horizontal = 9.dp, vertical = 4.dp),
                ) {
                    AuroraIcon(kind = AuroraIconKind.AppsDiamond, tint = Color.White, size = 12.dp)
                    Text(text = "应用", color = Color.White, fontSize = 11.sp)
                }
            }

            // Bottom-left name + clean address line (matching desktop DeviceCard.qml)
            Column(
                modifier = Modifier
                    .align(Alignment.BottomStart)
                    .padding(horizontal = 14.dp, vertical = 11.dp),
            ) {
                Text(
                    text = device.name,
                    color = Color.White,
                    fontSize = 17.sp,
                    fontWeight = FontWeight.SemiBold,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
                val addressParts = buildList {
                    device.lanAddress?.let { add("局域网 $it") }
                    device.tailscaleAddress?.let { add("Tailscale $it") }
                    device.rttMs?.let { add("${it}ms") }
                }
                if (addressParts.isNotEmpty()) {
                    Text(
                        text = addressParts.joinToString(" · "),
                        color = Color(0xD9F3F6FF),
                        fontSize = 11.sp,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
            }
        }

        // Restrained 4-button action bar
        Row(
            horizontalArrangement = Arrangement.spacedBy(2.dp),
            modifier = Modifier
                .fillMaxWidth()
                .background(AuroraColors.White)
                .padding(horizontal = 4.dp, vertical = 3.dp),
        ) {
            val actions = listOf(
                Triple("远控桌面", AuroraIconKind.Monitor, device.online && device.canStream),
                Triple("终端", AuroraIconKind.SquareTerminal, device.online),
                Triple("文件", AuroraIconKind.FolderSync, device.online),
            )
            actions.forEach { (label, icon, enabled) ->
                DeviceBarActionButton(
                    label = label,
                    icon = icon,
                    enabled = enabled,
                    onClick = { onToolClick(label) },
                    modifier = Modifier.weight(1f),
                )
            }
            DeviceBarActionButton(
                label = "更多",
                icon = AuroraIconKind.AppsDiamond,
                enabled = true,
                onClick = onMoreClick,
                modifier = Modifier.weight(1f),
            )
        }
    }
}

@Composable
private fun DeviceBarActionButton(
    label: String,
    icon: AuroraIconKind,
    enabled: Boolean,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val fg = if (enabled) AuroraColors.Ink else AuroraColors.DisabledText
    Row(
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.Center,
        modifier = modifier
            .heightIn(min = 42.dp)
            .clip(RoundedCornerShape(8.dp))
            .clickable(enabled = enabled, role = Role.Button, onClick = onClick)
            .padding(horizontal = 6.dp, vertical = 6.dp),
    ) {
        AuroraIcon(kind = icon, tint = fg, size = 15.dp)
        Spacer(modifier = Modifier.width(5.dp))
        Text(
            text = label,
            color = fg,
            fontSize = 12.sp,
            fontWeight = FontWeight.Medium,
            maxLines = 1,
        )
    }
}

@Composable
private fun AuroraEmptyStateCard(
    icon: @Composable () -> Unit,
    title: String,
    subtitle: String,
    actionText: String? = null,
    actionEnabled: Boolean = true,
    onAction: (() -> Unit)? = null,
) {
    AuroraCard(
        cornerRadius = 12.dp,
        contentPadding = PaddingValues(horizontal = 22.dp, vertical = 28.dp),
    ) {
        Column(
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(10.dp),
            modifier = Modifier.fillMaxWidth(),
        ) {
            icon()
            Text(
                text = title,
                color = AuroraColors.Ink,
                fontSize = 16.sp,
                fontWeight = FontWeight.SemiBold,
                textAlign = TextAlign.Center,
            )
            Text(
                text = subtitle,
                color = AuroraColors.Muted,
                fontSize = 12.sp,
                lineHeight = 18.sp,
                textAlign = TextAlign.Center,
            )
            if (actionText != null && onAction != null) {
                Spacer(modifier = Modifier.height(2.dp))
                AuroraPrimaryButton(text = actionText, enabled = actionEnabled, onClick = onAction)
            }
        }
    }
}

// ============================================================================
// 2. 组网页 (TailscaleAccountPage & SwitchAccountPage — Optional Cross-WAN Mesh)
// ============================================================================

@Composable
fun TailscaleAccountPage(
    state: AuroraUiState,
    onRefresh: () -> Unit,
    onOpenAccounts: () -> Unit,
    onCopyAddress: (String) -> Unit,
    onOpenLogout: () -> Unit,
    onLoginTailscale: () -> Unit,
) {
    Column(modifier = Modifier.fillMaxWidth()) {
        PageHeader(
            title = "异地组网",
            trailing = {
                if (state.signedIn) {
                    SpinningRefreshButton(
                        refreshing = state.accountRefreshing,
                        contentDescription = "刷新组网状态",
                        onClick = onRefresh,
                    )
                }
            },
        )

        val acct = state.activeAccount
        if (!state.signedIn || acct == null) {
            val actionLabel = when {
                state.signingInTailscale -> "正在获取登录链接…"
                !state.authUrlPending.isNullOrBlank() -> "重新打开 Tailscale 登录页"
                else -> "登录 Tailscale"
            }
            val subText = if (!state.authUrlPending.isNullOrBlank() && !state.signingInTailscale) {
                "请在浏览器中完成 Tailscale 账号授权，授权完成后返回本页将自动同步在线状态。"
            } else {
                "同一 Wi-Fi 下无需登录即可在「设备」页直连电脑；如需在外网远控家中或办公室电脑，可登录同一 Tailscale 账户自动组网（免系统 VPN 权限）。"
            }
            AuroraEmptyStateCard(
                icon = { TailscaleDotMark(size = 34.dp) },
                title = "登录 Tailscale 跨网远控",
                subtitle = subText,
                actionText = actionLabel,
                actionEnabled = !state.signingInTailscale,
                onAction = onLoginTailscale,
            )
            if (state.accounts.size > 1) {
                AuroraPrimaryButton(text = "切换账户", onClick = onOpenAccounts, modifier = Modifier.fillMaxWidth())
            }
            return
        }

        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp),
            modifier = Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(11.dp))
                .background(AuroraColors.White)
                .border(1.dp, AuroraColors.Line, RoundedCornerShape(11.dp))
                .clickable(role = Role.Button, onClick = onOpenAccounts)
                .padding(horizontal = 15.dp, vertical = 14.dp),
        ) {
            AuroraAvatar(initial = acct.initial, size = 52.dp, fontSize = 20.sp)
            Column(
                verticalArrangement = Arrangement.spacedBy(3.dp),
                modifier = Modifier.weight(1f),
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(7.dp),
                ) {
                    Text(text = acct.name, color = AuroraColors.Ink, fontSize = 17.sp, fontWeight = FontWeight.Bold)
                    Text(text = "在线", color = AuroraColors.StatusOnline, fontSize = 11.sp, fontWeight = FontWeight.SemiBold)
                }
                if (acct.login.isNotBlank()) {
                    Text(text = acct.login, color = AuroraColors.Muted, fontSize = 12.sp)
                }
            }
            AuroraIcon(kind = AuroraIconKind.ChevronRight, tint = AuroraColors.Muted, size = 16.dp)
        }

        AuroraCard(
            cornerRadius = 11.dp,
            contentPadding = PaddingValues(14.dp),
            modifier = Modifier.padding(top = 12.dp),
        ) {
            Row(
                horizontalArrangement = Arrangement.spacedBy(12.dp),
                modifier = Modifier.fillMaxWidth(),
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(text = "网络名称", color = AuroraColors.Muted, fontSize = 11.sp)
                    Spacer(modifier = Modifier.height(4.dp))
                    Text(text = acct.network, color = AuroraColors.Ink, fontSize = 13.sp, fontWeight = FontWeight.SemiBold)
                }
                if (acct.address.isNotBlank()) {
                    Column(modifier = Modifier.weight(1.2f)) {
                        Text(text = "本机组网 IP", color = AuroraColors.Muted, fontSize = 11.sp)
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Text(
                                text = acct.address,
                                color = AuroraColors.Ink,
                                fontSize = 13.sp,
                                fontWeight = FontWeight.SemiBold,
                                fontFamily = FontFamily.Monospace,
                            )
                            Spacer(modifier = Modifier.width(6.dp))
                            Box(
                                contentAlignment = Alignment.Center,
                                modifier = Modifier
                                    .size(28.dp)
                                    .clip(RoundedCornerShape(6.dp))
                                    .clickable(role = Role.Button) { onCopyAddress(acct.address) },
                            ) {
                                AuroraIcon(kind = AuroraIconKind.Copy, tint = AuroraColors.Muted, size = 14.dp)
                            }
                        }
                    }
                }
            }
        }

        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.Center,
            modifier = Modifier
                .padding(top = 16.dp)
                .fillMaxWidth()
                .heightIn(min = 46.dp)
                .clip(RoundedCornerShape(11.dp))
                .background(AuroraColors.White)
                .border(1.dp, AuroraColors.Line, RoundedCornerShape(11.dp))
                .clickable(role = Role.Button, onClick = onOpenLogout),
        ) {
            AuroraIcon(kind = AuroraIconKind.Logout, tint = AuroraColors.DestructiveRowText, size = 16.dp)
            Spacer(modifier = Modifier.width(7.dp))
            Text(text = "退出登录", color = AuroraColors.DestructiveRowText, fontSize = 14.sp, fontWeight = FontWeight.Medium)
        }
    }
}

@Composable
fun SwitchAccountPage(
    state: AuroraUiState,
    onBack: () -> Unit,
    onSelectAccount: (AccountProfile) -> Unit,
    onOpenAddAccount: () -> Unit,
) {
    Column(modifier = Modifier.fillMaxWidth()) {
        PageHeader(title = "切换账户", onBack = onBack)

        if (state.accounts.isNotEmpty()) {
            AuroraCard(
                cornerRadius = 11.dp,
                contentPadding = PaddingValues(6.dp),
            ) {
                state.accounts.forEach { profile ->
                    val isCurrent = profile.id == state.activeAccount?.id
                    val isSwitching = profile.id == state.switchingAccountId
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                        modifier = Modifier
                            .fillMaxWidth()
                            .heightIn(min = 56.dp)
                            .clip(RoundedCornerShape(7.dp))
                            .background(if (isCurrent) AuroraColors.Selected else AuroraColors.White)
                            .clickable(enabled = !isCurrent && state.switchingAccountId == null) { onSelectAccount(profile) }
                            .padding(horizontal = 10.dp, vertical = 7.dp),
                    ) {
                        AuroraAvatar(initial = profile.initial, size = 36.dp, fontSize = 14.sp)
                        Column(modifier = Modifier.weight(1f)) {
                            Text(text = profile.name, color = AuroraColors.Ink, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
                            if (profile.login.isNotBlank()) {
                                Text(text = profile.login, color = AuroraColors.Muted, fontSize = 11.sp)
                            }
                        }
                        if (isSwitching) {
                            InlineSpinner(size = 16.dp)
                        } else if (isCurrent) {
                            AuroraIcon(kind = AuroraIconKind.Check, tint = AuroraColors.Blue, size = 16.dp)
                        }
                    }
                }
            }
        }

        Spacer(modifier = Modifier.height(14.dp))
        AuroraPrimaryButton(
            text = "添加其他组网账户",
            onClick = onOpenAddAccount,
            modifier = Modifier.fillMaxWidth(),
        )
    }
}

// ============================================================================
// 3. 更多页 (MorePage — Restrained, Practical, Zero Show-Off Clutter)
// ============================================================================

@Composable
fun MorePage(
    state: AuroraUiState,
    onNavigate: (MobileView) -> Unit,
    onCycleDefaultInput: () -> Unit,
    onToggleHwLowLatency: (Boolean) -> Unit,
    onCheckUpdate: () -> Unit,
    onOpenUrl: (String) -> Unit,
    onOpenFeedback: () -> Unit,
) {
    Column(modifier = Modifier.fillMaxWidth()) {
        PageHeader(title = "更多")

        GroupHeading("默认偏好")
        AuroraCard(
            cornerRadius = 11.dp,
            contentPadding = PaddingValues(horizontal = 10.dp, vertical = 4.dp),
        ) {
            AuroraSettingRow(
                label = "新电脑默认操作方式",
                valueText = state.defaultInputMode.label,
                showChevron = true,
                onClick = onCycleDefaultInput,
            )
            Row(
                verticalAlignment = Alignment.CenterVertically,
                modifier = Modifier
                    .fillMaxWidth()
                    .heightIn(min = 48.dp)
                    .clickable { onToggleHwLowLatency(!state.lowLatencyHwDecode) }
                    .padding(horizontal = 8.dp, vertical = 6.dp),
            ) {
                Text(
                    text = "硬件解码低延迟优先",
                    color = AuroraColors.Ink,
                    fontSize = 14.sp,
                    modifier = Modifier.weight(1f),
                )
                AuroraSwitch(
                    checked = state.lowLatencyHwDecode,
                    onCheckedChange = onToggleHwLowLatency,
                )
            }
        }
        Text(
            text = "提示：显示分辨率、帧率、码率、声音与键位等参数按每台电脑独立保存，连接电脑后点击屏幕边缘的半透明悬浮球即可调整。",
            color = AuroraColors.Muted,
            fontSize = 11.sp,
            lineHeight = 16.sp,
            modifier = Modifier.padding(horizontal = 4.dp, vertical = 6.dp),
        )

        GroupHeading("辅助工具")
        AuroraCard(
            cornerRadius = 11.dp,
            contentPadding = PaddingValues(horizontal = 10.dp, vertical = 4.dp),
        ) {
            AuroraSettingRow(
                label = "本地端口转发",
                leadingIcon = AuroraIconKind.PanelsTopLeft,
                leadingTint = AuroraColors.Muted,
                valueText = if (state.portForwards.isEmpty()) "" else "${state.portForwards.size} 条活跃",
                showChevron = true,
                onClick = { onNavigate(MobileView.PortForward) },
            )
        }

        GroupHeading("关于与支持")
        AuroraCard(
            cornerRadius = 11.dp,
            contentPadding = PaddingValues(horizontal = 10.dp, vertical = 4.dp),
        ) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                modifier = Modifier
                    .fillMaxWidth()
                    .heightIn(min = 48.dp)
                    .clip(RoundedCornerShape(6.dp))
                    .clickable(enabled = !state.checkingUpdate, role = Role.Button, onClick = onCheckUpdate)
                    .padding(horizontal = 8.dp, vertical = 6.dp),
            ) {
                if (state.checkingUpdate) {
                    InlineSpinner(size = 16.dp)
                } else {
                    AuroraIcon(kind = AuroraIconKind.RotateCcw, tint = AuroraColors.Muted, size = 16.dp)
                }
                Text(
                    text = if (state.checkingUpdate) "正在检查…" else "检查更新",
                    color = if (state.checkingUpdate) AuroraColors.DisabledText else AuroraColors.Ink,
                    fontSize = 14.sp,
                )
            }
            AuroraSettingRow(
                label = "问题反馈",
                leadingIcon = AuroraIconKind.MessageSquare,
                leadingTint = AuroraColors.Muted,
                showChevron = true,
                onClick = onOpenFeedback,
            )
            AuroraSettingRow(
                label = "开源仓库",
                leadingIcon = AuroraIconKind.GitHub,
                leadingTint = AuroraColors.Muted,
                onClick = { onOpenUrl("https://github.com/blowingwind05/Aurora") },
            )
            AuroraSettingRow(
                label = "关于 Aurora",
                leadingIcon = AuroraIconKind.Info,
                leadingTint = AuroraColors.Muted,
                showChevron = true,
                onClick = { onNavigate(MobileView.About) },
            )
        }
    }
}

@Composable
fun AboutPage(
    onBack: () -> Unit,
    onOpenUrl: (String) -> Unit,
) {
    Column(modifier = Modifier.fillMaxWidth()) {
        PageHeader(title = "关于", onBack = onBack, backLabel = "返回更多")

        AuroraCard(
            cornerRadius = 11.dp,
            contentPadding = PaddingValues(16.dp),
        ) {
            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(text = "Aurora 远程桌面", color = AuroraColors.Ink, fontSize = 18.sp, fontWeight = FontWeight.Bold)
                Text(text = "Android ${BuildConfig.VERSION_NAME} (Alpha) · GPL-3.0-only", color = AuroraColors.Muted, fontSize = 12.sp)
                Spacer(modifier = Modifier.height(4.dp))
                Text(
                    text = "开源跨平台低延迟远程桌面应用，基于 Moonlight / Sunshine 超低延迟串流协议与用户态 Tailscale 组网，支持局域网与异地电脑远程控制。",
                    color = AuroraColors.Muted,
                    fontSize = 13.sp,
                    lineHeight = 19.sp,
                )
            }
        }

        GroupHeading("核心开源组件")
        AuroraCard(
            cornerRadius = 11.dp,
            contentPadding = PaddingValues(horizontal = 10.dp, vertical = 4.dp),
        ) {
            AuroraSettingRow(
                label = "Moonlight Common-C",
                valueText = "超低延迟媒体串流协议",
                onClick = { onOpenUrl("https://github.com/moonlight-stream/moonlight-common-c") },
            )
            AuroraSettingRow(
                label = "Sunshine",
                valueText = "被控端硬件编码采集",
                onClick = { onOpenUrl("https://github.com/LizardByte/Sunshine") },
            )
            AuroraSettingRow(
                label = "Tailscale",
                valueText = "端到端 WireGuard 组网",
                onClick = { onOpenUrl("https://github.com/tailscale/tailscale") },
            )
        }
    }
}
