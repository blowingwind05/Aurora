// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.Image
import androidx.compose.ui.res.painterResource
import io.github.blowingwind05.aurora.R
import androidx.compose.ui.graphics.asImageBitmap
import io.github.blowingwind05.aurora.viewmodel.AuroraMobileViewModel.DeviceCover
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import io.github.blowingwind05.aurora.media.AuroraStreamEngine
import io.github.blowingwind05.aurora.model.VideoDefaults
import io.github.blowingwind05.aurora.model.VideoCodecOption
import io.github.blowingwind05.aurora.model.StreamPreferences
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.BuildConfig
import io.github.blowingwind05.aurora.model.AccountProfile
import io.github.blowingwind05.aurora.model.HomePhase
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.MobileView
import io.github.blowingwind05.aurora.model.TouchInputMode
import io.github.blowingwind05.aurora.ui.components.*
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.icons.TailscaleDotMark
import io.github.blowingwind05.aurora.ui.theme.AuroraColors

@Composable
private fun PageHeader(
    title: String,
    onBack: (() -> Unit)? = null,
    backLabel: String = "返回更多",
    trailing: (@Composable () -> Unit)? = null,
) {
    Row(
        Modifier.fillMaxWidth().padding(bottom = 14.dp).heightIn(min = 44.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (onBack != null) {
            AuroraIconButton(AuroraIconKind.ChevronLeft, backLabel, onBack, Modifier.offset(x = (-8).dp))
        }
        Text(
            title, Modifier.weight(1f).semantics { heading() },
            color = AuroraColors.Ink, fontSize = 24.sp, lineHeight = 32.sp,
            fontWeight = FontWeight.Bold, letterSpacing = (-0.4).sp,
            textAlign = if (onBack == null) TextAlign.Start else TextAlign.Center,
        )
        if (onBack != null) Spacer(Modifier.width(44.dp)) else trailing?.invoke()
    }
}

@Composable
private fun GroupHeading(text: String, first: Boolean = false) {
    Text(
        text, Modifier.padding(top = if (first) 2.dp else 16.dp, bottom = 6.dp).semantics { heading() },
        color = AuroraColors.Ink, fontSize = 14.sp, lineHeight = 20.sp, fontWeight = FontWeight.SemiBold,
    )
}

private val HomePhase.message get() = when (this) {
    HomePhase.Checking -> "正在读取账户…"
    HomePhase.Reconnecting -> "正在重新连接 Tailscale…"
    HomePhase.Approval -> "等待 Tailscale 管理员批准"
    HomePhase.Discovering -> "正在查找设备…"
    HomePhase.SignedOut, HomePhase.Ready -> ""
}

@Composable
fun DevicesPage(
    state: AuroraUiState,
    onRefresh: () -> Unit,
    onConnectDevice: (AuroraDevice) -> Unit,
    onDeviceTool: (AuroraDevice, String) -> Unit,
    onOpenDeviceMore: (AuroraDevice) -> Unit,
    onLoginTailscale: (() -> Unit)? = null,
    covers: Map<String, DeviceCover> = emptyMap(),
) {
    Column(Modifier.fillMaxWidth()) {
        PageHeader("我的设备") {
            SpinningRefreshButton(state.devicesRefreshing, "刷新设备列表", onRefresh)
        }
        Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(14.dp)) {
            val startup = state.startup
            val cards = startup.preview?.devices.orEmpty()
            if (startup.pendingIdentity || (startup.phase == HomePhase.Discovering && cards.isNotEmpty())) {
                cards.forEach { card ->
                    AuroraDeviceCard(card.name, card.wallpaper, card.coverKey, null, null, {}, {}, {})
                }
            } else state.devices.forEach { device ->
                key(device.id) {
                    AuroraDeviceCard(
                        name = device.name,
                        wallpaper = device.wallpaperId,
                        coverKey = startup.coverKeys[device.id],
                        device = device,
                        cover = covers[device.id]?.takeIf { state.signedIn && it.matches(state.activeAccount, device) },
                        onConnect = { onConnectDevice(device) },
                        onToolClick = { onDeviceTool(device, it) },
                        onMoreClick = { onOpenDeviceMore(device) },
                    )
                }
            }
            if (startup.pendingIdentity || startup.phase == HomePhase.Discovering) {
                if (cards.isEmpty() && (startup.pendingIdentity || state.devices.isEmpty())) {
                    Text(startup.phase.message, color = AuroraColors.Muted, fontSize = 13.sp)
                }
            } else if (!state.signedIn && onLoginTailscale != null) {
                LoginCard(state, onLoginTailscale, fromDevices = true)
            } else if (state.devices.isEmpty()) {
                AuroraEmptyStateCard(
                    icon = { AuroraIcon(AuroraIconKind.Monitor, AuroraColors.Muted, size = 35.dp) },
                    title = "还没有发现其他 Aurora 设备",
                    subtitle = if (state.signedIn) "请在另一台设备上打开 Aurora，并登录同一个 Tailscale 账户。"
                        else "请连接同一局域网，或从底栏的 Tailscale 登录后查看跨网设备。",
                )
            }
        }
    }
}

@Composable
private fun AuroraDeviceCard(
    name: String,
    wallpaper: String,
    coverKey: String?,
    device: AuroraDevice?,
    cover: DeviceCover?,
    onConnect: () -> Unit,
    onToolClick: (String) -> Unit,
    onMoreClick: () -> Unit,
) {
    AuroraCard(cornerRadius = 14.dp, contentPadding = PaddingValues(1.dp)) {
        Box(
            Modifier.fillMaxWidth().aspectRatio(1.85f)
                .clickable(
                    enabled = device?.online == true && device.canStream,
                    role = Role.Button, onClickLabel = "连接${name}", onClick = onConnect,
                ),
        ) {
            if (cover != null) Image(
                bitmap = cover.bitmap.asImageBitmap(),
                contentDescription = null,
                contentScale = ContentScale.Crop,
                modifier = Modifier.fillMaxSize(),
            ) else AuroraWallpaperImage(
                wallpaperIdOrAsset = wallpaper,
                desktopCoverKey = coverKey,
                contentScale = ContentScale.Crop,
                modifier = Modifier.fillMaxSize(),
            )
            if (device?.online != true) Box(Modifier.fillMaxSize().background(AuroraColors.OfflineMist))
            Box(Modifier.fillMaxSize().background(Brush.verticalGradient(
                0.34f to AuroraColors.WallpaperGradientStart, 1f to AuroraColors.WallpaperGradientBottom,
            )))
            Row(
                Modifier.padding(start = 10.dp, top = 10.dp)
                    .background(AuroraColors.OnlineBadgeBg, RoundedCornerShape(6.dp))
                    .padding(horizontal = 7.dp, vertical = 3.dp),
                horizontalArrangement = Arrangement.spacedBy(5.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                StatusDot(device?.online == true)
                Text(
                    when {
                        device?.online != true -> "离线"
                        !device.canStream -> "串流不可用"
                        else -> "在线"
                    },
                    color = if (device?.online == true) AuroraColors.StatusOnline else AuroraColors.Muted,
                    fontSize = 12.sp, lineHeight = 17.sp, fontWeight = FontWeight.SemiBold,
                )
            }
            Text(
                name, Modifier.align(Alignment.BottomStart).padding(horizontal = 13.dp, vertical = 10.dp),
                color = AuroraColors.WallpaperTitle, fontSize = 17.sp, fontWeight = FontWeight.SemiBold,
                maxLines = 2, overflow = TextOverflow.Ellipsis,
            )
        }
        Row(Modifier.fillMaxWidth().padding(3.dp), horizontalArrangement = Arrangement.spacedBy(2.dp)) {
            DeviceBarAction("文件传输", AuroraIconKind.FolderSync, name,
                enabled = MobileView.FileHub.enabled && device?.online == true && device.supportsFiles) { onToolClick("文件传输") }
            DeviceBarAction("终端", AuroraIconKind.SquareTerminal, name,
                enabled = MobileView.Terminal.enabled && device?.online == true && device.supportsTerminal) { onToolClick("终端") }
            DeviceBarAction("端口映射", AuroraIconKind.PanelsTopLeft, name,
                enabled = MobileView.PortForward.enabled && device?.online == true) { onToolClick("端口映射") }
            DeviceBarAction("更多工具", AuroraIconKind.AppsDiamond, name, enabled = device != null, onClick = onMoreClick)
        }
    }
}

@Composable
private fun RowScope.DeviceBarAction(
    label: String,
    icon: AuroraIconKind,
    name: String,
    enabled: Boolean,
    onClick: () -> Unit,
) {
    val tint = if (enabled) AuroraColors.Ink else AuroraColors.DisabledText
    Column(
        Modifier.weight(1f).heightIn(min = 48.dp).clip(RoundedCornerShape(7.dp))
            .semantics { contentDescription = "${name} $label" }
            .clickable(enabled = enabled, role = Role.Button) { if (enabled) onClick() },
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(3.dp, Alignment.CenterVertically),
    ) {
        AuroraIcon(icon, tint, size = 17.dp)
        Text(label, color = tint, fontSize = 11.sp, lineHeight = 15.sp, textAlign = TextAlign.Center)
    }
}

@Composable
private fun StatusDot(connected: Boolean) {
    Box(Modifier.size(6.dp).then(
        if (connected) Modifier.background(AuroraColors.StatusOnline, CircleShape)
        else Modifier.border(1.dp, AuroraColors.Muted, CircleShape)
    ))
}

@Composable
private fun LoginCard(state: AuroraUiState, onLogin: () -> Unit, fromDevices: Boolean = false) {
    val pending = !state.authUrlPending.isNullOrBlank()
    AuroraEmptyStateCard(
        icon = { TailscaleDotMark(size = 35.dp) },
        title = if (fromDevices) "登录后连接设备" else "登录 Tailscale",
        subtitle = when {
            pending -> "请在浏览器完成 Tailscale 授权，然后返回 Aurora。"
            fromDevices -> "用 Tailscale 登录，查看自己的设备。"
            else -> "登录后可跨网连接自己的设备。局域网内可以直接连接。"
        },
        actionText = when {
            state.signingInTailscale -> "正在获取登录链接…"
            pending -> "重新打开 Tailscale 登录页"
            else -> "登录 Tailscale"
        },
        actionEnabled = !state.signingInTailscale,
        login = true,
        onAction = onLogin,
    )
}

@Composable
private fun AuroraEmptyStateCard(
    icon: @Composable () -> Unit,
    title: String,
    subtitle: String,
    actionText: String? = null,
    actionEnabled: Boolean = true,
    login: Boolean = false,
    onAction: (() -> Unit)? = null,
) {
    AuroraCard(
        cornerRadius = 11.dp,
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
                fontSize = 17.sp,
                fontWeight = FontWeight.SemiBold,
                textAlign = TextAlign.Center,
            )
            Text(
                text = subtitle,
                color = AuroraColors.Muted,
                fontSize = 13.sp,
                lineHeight = 18.sp,
                textAlign = TextAlign.Center,
            )
            if (actionText != null && onAction != null) {
                Spacer(modifier = Modifier.height(2.dp))
                AuroraPrimaryButton(text = actionText, enabled = actionEnabled, onClick = onAction, login = login)
            }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun TailscaleAccountPage(
    state: AuroraUiState,
    onRefresh: () -> Unit,
    onOpenAccounts: () -> Unit,
    onCopyAddress: (String) -> Unit,
    onOpenLogout: () -> Unit,
    onLoginTailscale: () -> Unit,
) {
    Column(Modifier.fillMaxWidth()) {
        PageHeader("Tailscale 账户") {
            SpinningRefreshButton(state.accountRefreshing, "刷新 Tailscale 状态", onRefresh)
        }
        val account = state.activeAccount
        if (state.startup.pendingIdentity) {
            AuroraCard(contentPadding = PaddingValues(16.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    val preview = state.startup.preview
                    if (preview != null) {
                        AuroraAvatar(preview.name.take(1), 60.dp, 22.sp, cachedKey = preview.avatarKey)
                    }
                    Column {
                        if (preview != null) {
                            Text(preview.name, color = AuroraColors.Ink, fontSize = 18.sp, fontWeight = FontWeight.Bold)
                            Text(preview.login, color = AuroraColors.Muted, fontSize = 12.sp)
                        }
                        Text(state.startup.phase.message, color = AuroraColors.Muted, fontSize = 13.sp)
                    }
                }
            }
            return@Column
        }
        if (!state.signedIn || account == null) {
            LoginCard(state, onLoginTailscale)
            if (state.accounts.isNotEmpty()) {
                AuroraSettingRow("切换账户", showChevron = true, onClick = onOpenAccounts)
            }
            return@Column
        }
        Row(
            Modifier.fillMaxWidth().clip(RoundedCornerShape(11.dp)).background(AuroraColors.White)
                .border(1.dp, AuroraColors.Line, RoundedCornerShape(11.dp))
                .clickable(role = Role.Button, onClickLabel = "切换或添加 Tailscale 账户", onClick = onOpenAccounts)
                .padding(horizontal = 16.dp, vertical = 15.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            AuroraAvatar(account.initial, 60.dp, 22.sp, avatarUrl = account.avatarUrl)
            Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                FlowRow(horizontalArrangement = Arrangement.spacedBy(7.dp)) {
                    Text(account.name, color = AuroraColors.Ink, fontSize = 18.sp, lineHeight = 23.sp, fontWeight = FontWeight.Bold)
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(4.dp),
                    ) {
                        StatusDot(account.connected)
                        Text(
                            if (account.connected) "已连接" else "未连接",
                            color = if (account.connected) AuroraColors.StatusOnline else AuroraColors.Muted,
                            fontSize = 11.sp, lineHeight = 23.sp,
                        )
                    }
                }
                if (account.login.isNotBlank()) {
                    Text(account.login, color = AuroraColors.Muted, fontSize = 12.sp, lineHeight = 17.sp)
                }
            }
            AuroraIcon(AuroraIconKind.ChevronRight, AuroraColors.Muted, size = 16.dp)
        }
        AuroraCard(Modifier.padding(top = 14.dp), contentPadding = PaddingValues(13.dp)) {
            Text(
                "网络", Modifier.padding(bottom = 10.dp).semantics { heading() },
                color = AuroraColors.Ink, fontSize = 14.sp, lineHeight = 20.sp, fontWeight = FontWeight.SemiBold,
            )
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                Column(Modifier.weight(1f)) {
                    Text("所属网络", color = AuroraColors.Muted, fontSize = 11.sp, lineHeight = 15.sp)
                    Box(Modifier.heightIn(min = 44.dp), contentAlignment = Alignment.CenterStart) {
                        Text(account.network.ifBlank { "—" }, color = AuroraColors.Ink, fontSize = 13.sp, fontWeight = FontWeight.SemiBold)
                    }
                }
                Column(Modifier.weight(1.15f)) {
                    Text("本机 Tailscale 地址", color = AuroraColors.Muted, fontSize = 11.sp, lineHeight = 15.sp)
                    Row(Modifier.heightIn(min = 44.dp), verticalAlignment = Alignment.CenterVertically) {
                        Text(
                            account.address.ifBlank { "—" }, Modifier.weight(1f, fill = false),
                            color = AuroraColors.Ink, fontSize = 13.sp, fontWeight = FontWeight.SemiBold,
                        )
                        if (account.address.isNotBlank()) {
                            AuroraIconButton(AuroraIconKind.Copy, "复制本机 Tailscale 地址", { onCopyAddress(account.address) })
                        }
                    }
                }
            }
        }
        Row(
            Modifier.padding(top = 18.dp).fillMaxWidth().heightIn(min = 48.dp)
                .clip(RoundedCornerShape(11.dp)).background(AuroraColors.White)
                .border(1.dp, AuroraColors.Line, RoundedCornerShape(11.dp))
                .clickable(role = Role.Button, onClick = onOpenLogout),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(7.dp, Alignment.CenterHorizontally),
        ) {
            AuroraIcon(AuroraIconKind.Logout, AuroraColors.DestructiveRowText, size = 17.dp)
            Text("退出登录", color = AuroraColors.DestructiveRowText, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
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
    val busy = state.switchingAccountId != null || state.signingInTailscale
    Column(Modifier.fillMaxWidth()) {
        PageHeader("切换账户", onBack, "返回 Tailscale 账户")
        if (state.accounts.isNotEmpty()) {
            GroupHeading("已添加的账户", first = true)
            AuroraCard(Modifier.selectableGroup(), contentPadding = PaddingValues(6.dp)) {
                state.accounts.forEach { profile ->
                    val current = profile.id == state.activeAccount?.id
                    val switching = profile.id == state.switchingAccountId
                    Row(
                        Modifier.fillMaxWidth().heightIn(min = 60.dp).clip(RoundedCornerShape(7.dp))
                            .background(if (current) AuroraColors.Selected else AuroraColors.White)
                            .semantics { if (switching) stateDescription = "正在切换账户" }
                            .selectable(current, enabled = !current && !busy, role = Role.RadioButton) { onSelectAccount(profile) }
                            .padding(horizontal = 8.dp, vertical = 7.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                    ) {
                        AuroraAvatar(profile.initial, 38.dp, 15.sp, avatarUrl = profile.avatarUrl)
                        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                            Text(profile.name, color = AuroraColors.Ink, fontSize = 15.sp, lineHeight = 21.sp, fontWeight = FontWeight.Bold)
                            val detail = listOf(profile.login, profile.network).filter { it.isNotBlank() }.joinToString(" · ")
                            if (detail.isNotEmpty()) Text(detail, color = AuroraColors.Muted, fontSize = 12.sp, lineHeight = 17.sp)
                        }
                        if (switching) InlineSpinner(18.dp)
                        else if (current) AuroraIcon(AuroraIconKind.Check, AuroraColors.Blue, size = 17.dp)
                    }
                }
            }
        }
        AuroraCard(Modifier.padding(top = 14.dp), contentPadding = PaddingValues(1.dp)) {
            AuroraSettingRow(
                "添加账户", leadingIcon = AuroraIconKind.Plus, leadingTint = AuroraColors.StrongBlue,
                labelColor = AuroraColors.StrongBlue, showChevron = true, enabled = !busy, minHeight = 46.dp,
                onClick = onOpenAddAccount,
            )
        }
    }
}

internal const val projectUrl = "https://github.com/blowingwind05/Aurora"

// Kept for callers that also provide the previous inline preferences callbacks.
@Suppress("UNUSED_PARAMETER")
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
    Column(Modifier.fillMaxWidth()) {
        val (exporting, exportLogs) = io.github.blowingwind05.aurora.ui.rememberLogExporter()
        PageHeader("更多")
        AuroraCard(contentPadding = PaddingValues(6.dp)) {
            AuroraSettingRow("设置", leadingIcon = AuroraIconKind.Gear, showChevron = true, minHeight = 51.dp) {
                onNavigate(MobileView.Settings)
            }
            AuroraSettingRow(
                if (state.checkingUpdate) "正在检查…" else "检查更新", leadingIcon = AuroraIconKind.Refresh,
                enabled = !state.checkingUpdate, loading = state.checkingUpdate, minHeight = 51.dp, onClick = onCheckUpdate,
            )
            AuroraSettingRow("导出日志", leadingIcon = AuroraIconKind.FileDown, enabled = !exporting,
                loading = exporting, minHeight = 51.dp, onClick = exportLogs)
            AuroraSettingRow("开源地址", leadingIcon = AuroraIconKind.GitHub, minHeight = 51.dp) { onOpenUrl(projectUrl) }
            AuroraSettingRow("帮助", leadingIcon = AuroraIconKind.QuestionCircle, minHeight = 51.dp) {
                onOpenUrl("$projectUrl#从极光窗口开始")
            }
            AuroraSettingRow("反馈", leadingIcon = AuroraIconKind.MessageSquare, showChevron = true, minHeight = 51.dp, onClick = onOpenFeedback)
            AuroraSettingRow("关于", leadingIcon = AuroraIconKind.Info, showChevron = true, minHeight = 51.dp) {
                onNavigate(MobileView.About)
            }
        }
        AuroraCard(Modifier.padding(top = 14.dp)) {
            AuroraSettingRow(
                "端口映射", leadingIcon = AuroraIconKind.PanelsTopLeft,
                valueText = if (state.portForwards.isEmpty()) null else "${state.portForwards.size} 条",
                enabled = MobileView.PortForward.enabled,
                showChevron = MobileView.PortForward.enabled,
            ) { if (MobileView.PortForward.enabled) onNavigate(MobileView.PortForward) }
        }
    }
}

private enum class Preference(val title: String) {
    Input("默认输入方式"), Codec("编码格式")
}

@Composable
fun SettingsPage(
    state: AuroraUiState,
    onBack: () -> Unit,
    onVideo: (VideoDefaults) -> Unit,
    onInput: (TouchInputMode) -> Unit,
    onToggleHwLowLatency: (Boolean) -> Unit,
) {
    var preference by rememberSaveable { mutableStateOf<Preference?>(null) }
    val video = state.defaultVideo
    fun choose(next: VideoDefaults) {
        onVideo(next)
        preference = null
    }
    Column(Modifier.fillMaxWidth()) {
        PageHeader("设置", onBack)
        GroupHeading("串流", first = true)
        AuroraCard {
            AuroraSettingRow(Preference.Input.title, valueText = state.defaultInputMode.label, showChevron = true) {
                preference = Preference.Input
            }
        }
        GroupHeading("默认画面")
        AuroraCard {
            AuroraSettingRow(Preference.Codec.title, valueText = video.codec.badge, showChevron = true) {
                preference = Preference.Codec
            }
            PreferenceSwitch("HDR 10-bit", video.hdr) { choose(video.copy(hdr = it)) }
        }
        GroupHeading("高级设置")
        AuroraCard {
            PreferenceSwitch("硬件解码低延迟优先", state.lowLatencyHwDecode, onToggleHwLowLatency)
        }
    }
    preference?.let { page ->
        AuroraModalSheet(page.title, onDismiss = { preference = null }) {
            Column(Modifier.selectableGroup()) {
                when (page) {
                    Preference.Codec -> {
                        val (av1, hevc) = remember { AuroraStreamEngine.detectHardwareCodecs() }
                        StreamPreferences.codecs.forEach { codec ->
                            if ((codec != VideoCodecOption.AV1 || av1) && (codec != VideoCodecOption.HEVC || hevc))
                                AuroraChoiceRow(codec.label, video.codec == codec) { choose(video.copy(codec = codec)) }
                        }
                    }
                    Preference.Input -> TouchInputMode.entries.forEach { mode ->
                        AuroraChoiceRow(mode.label, state.defaultInputMode == mode) {
                            onInput(mode)
                            preference = null
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun PreferenceSwitch(label: String, checked: Boolean, onToggle: (Boolean) -> Unit) {
    Row(
        Modifier.fillMaxWidth().heightIn(min = 44.dp).clip(RoundedCornerShape(6.dp))
            .toggleable(checked, role = Role.Switch, onValueChange = onToggle).padding(horizontal = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(label, Modifier.weight(1f), color = AuroraColors.Ink, fontSize = 14.sp)
        AuroraSwitch(checked, onCheckedChange = null)
    }
}

@Composable
fun AboutPage(onBack: () -> Unit, onOpenUrl: (String) -> Unit) {
    Column(Modifier.fillMaxWidth()) {
        PageHeader("关于", onBack)
        AuroraCard(contentPadding = PaddingValues(15.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                Image(painterResource(R.drawable.aurora_logo), contentDescription = null, contentScale = ContentScale.Fit, modifier = Modifier.size(46.dp))
                Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                    Text("Aurora 远程桌面", color = AuroraColors.Ink, fontSize = 17.sp, fontWeight = FontWeight.Bold)
                    Text("版本 ${BuildConfig.VERSION_NAME}", color = AuroraColors.Muted, fontSize = 12.sp, lineHeight = 17.sp)
                }
            }
            Text(
                "Aurora 是一款开源的跨平台远程桌面应用。",
                Modifier.padding(top = 12.dp), color = AuroraColors.Muted, fontSize = 13.sp, lineHeight = 21.sp,
            )
        }
        GroupHeading("项目信息")
        AuroraCard(contentPadding = PaddingValues(6.dp)) {
            AboutLink("作者", "blowingwind05") { onOpenUrl("https://github.com/blowingwind05") }
            AboutLink("开源仓库", "GitHub") { onOpenUrl(projectUrl) }
            AboutLink("开源许可", "GPL-3.0-only") { onOpenUrl("$projectUrl/blob/main/LICENSE") }
        }
        GroupHeading("主要组件")
        AuroraCard(contentPadding = PaddingValues(6.dp)) {
            AboutLink("Moonlight", "播放远程桌面并传送输入。") { onOpenUrl("https://github.com/moonlight-stream/moonlight-common-c") }
            AboutLink("Sunshine", "在被控端采集并发送桌面画面。") { onOpenUrl("https://github.com/LizardByte/Sunshine") }
            AboutLink("Tailscale", "发现同账号设备并建立跨网连接。") { onOpenUrl("https://github.com/tailscale/tailscale") }
        }
    }
}

@Composable
private fun AboutLink(title: String, detail: String, onClick: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().heightIn(min = 51.dp).clip(RoundedCornerShape(6.dp))
            .clickable(role = Role.Button, onClickLabel = "在浏览器中打开", onClick = onClick)
            .padding(horizontal = 8.dp, vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(9.dp),
    ) {
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(2.dp)) {
            Text(title, color = AuroraColors.Ink, fontSize = 14.sp, lineHeight = 20.sp, fontWeight = FontWeight.SemiBold)
            Text(detail, color = AuroraColors.Muted, fontSize = 12.sp, lineHeight = 17.sp)
        }
        AuroraIcon(AuroraIconKind.ExternalLink, AuroraColors.Muted, size = 15.dp)
    }
}
