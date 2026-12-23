// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.graphics.BlendMode
import androidx.compose.ui.graphics.CompositingStrategy
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Slider
import androidx.compose.material3.HorizontalDivider
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import io.github.blowingwind05.aurora.core.AuroraNative
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.scale
import androidx.compose.ui.graphics.vector.PathParser
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import io.github.blowingwind05.aurora.model.*
import io.github.blowingwind05.aurora.protocol.SafetyOption
import kotlin.math.roundToInt

// Stream-specific line art in the 24-unit coordinate system of the mobile prototype.
private enum class Symbol(val icon: AuroraIconKind? = null, val path: String = "") {
    Monitor(AuroraIconKind.Monitor), Pad(AuroraIconKind.Pointer), Keyboard(AuroraIconKind.Keyboard),
    Sliders(AuroraIconKind.Sliders), Copy(AuroraIconKind.Copy), Key(AuroraIconKind.KeyRound),
    Audio(path = "M11 4 5 9H2v6h3l6 5zM15 8q4 4 0 8M18 5q7 7 0 14"),
    Mute(path = "M11 4 5 9H2v6h3l6 5zM16 9l6 6m0-6-6 6"),
    Signal(path = "M4 20v-2m5 2v-5m5 5v-9m5 9V6"),
    Image(path = "M5 3H19a2 2 0 0 1 2 2V19a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2ZM7 9a2 2 0 1 0 4 0a2 2 0 1 0-4 0M21 15l-3.086-3.086a2 2 0 0 0-2.828 0L6 21"),
    Safety(path = "M12 2l8 3v6q0 7-8 11-8-4-8-11V5zM9 12l2 2 4-4"),
    Lock(path = "M5 10h14q2 0 2 2v8q0 2-2 2H5q-2 0-2-2v-8q0-2 2-2M7 10V7a5 5 0 0 1 10 0v3"),
    // Bootstrap Icons bi-microsoft, MIT. See assets/licenses/icons.txt.
    Microsoft(path = "M7.462 0H0v7.19h7.462zM16 0H8.538v7.19H16zM7.462 8.211H0V16h7.462zm8.538 0H8.538V16H16z"),
    Hand(path = "M8 13V5a1.5 1.5 0 0 1 3 0v5-7a1.5 1.5 0 0 1 3 0v7-5a1.5 1.5 0 0 1 3 0v6-3a1.5 1.5 0 0 1 3 0v7q0 7-7 7-4 0-6-3l-5-6q0-3 3-2l3 3"),
}

@Composable
private fun Glyph(symbol: Symbol, tint: Color = AuroraColors.Muted, size: Int = 17) {
    if (symbol.icon != null) {
        AuroraIcon(symbol.icon, tint, size = size.dp)
    } else {
        val path = remember(symbol) { PathParser().parsePathString(symbol.path).toPath() }
        Canvas(Modifier.size(size.dp)) {
            if (symbol == Symbol.Microsoft) {
                scale(this.size.width / 16f, pivot = Offset.Zero) { drawPath(path, tint) }
            } else scale(this.size.width / 24f, pivot = Offset.Zero) {
                drawPath(path, tint, style = Stroke(2f, cap = StrokeCap.Round, join = StrokeJoin.Round))
            }
        }
    }
}

private val HostResolutionMode.shortName get() = when (this) {
    HostResolutionMode.FollowHost -> "跟随主机"
    HostResolutionMode.P1440 -> "2K"
    else -> wireKey
}


@Composable
internal fun ColumnScope.StreamMenu(
    session: ActiveStreamSession,
    latency: String,
    inputMode: TouchInputMode,
    navigate: (StreamPage) -> Unit,
    keyboard: () -> Unit,
    disconnect: () -> Unit,
) {
    val profile = session.hostProfile
    val muted = session.safety.selected(SafetyOption.Mute)
    val mode = session.desiredPrivacy ?: session.privacyMode
    val audio = when {
        muted == null -> if (profile.playAudioOnPhone) "手机播放" else "手机静音"
        !profile.playAudioOnPhone -> if (muted == 1) "全部静音" else "仅远端播放"
        muted == 1 -> "远端静音"
        else -> "同步播放"
    }
    val safety = when {
        session.privacyRestoring -> "正在恢复显示器…"
        mode != PrivacyProtectionMode.Off -> mode.label
        profile.autoUnlockEnabled -> "自动解锁已开"
        session.safety.selected(SafetyOption.Lock) == 1 -> "结束时锁屏"
        else -> ""
    }
    Column(
        Modifier.weight(1f).verticalScroll(rememberScrollState()).padding(horizontal = 8.dp, vertical = 10.dp),
        verticalArrangement = Arrangement.spacedBy(2.dp),
    ) {
        val items = listOf(
            Triple(StreamPage.Video, Symbol.Monitor, "${session.selectedResolution.shortName} · ${session.selectedFps} FPS"),
            Triple(StreamPage.Input, Symbol.Pad, if (session.watchOnly) "仅观看" else inputMode.label),
            Triple(StreamPage.Audio, Symbol.Audio, audio),
            Triple(StreamPage.Safety, Symbol.Safety, safety),
            Triple(StreamPage.Stats, Symbol.Signal, latency),
        )
        for ((page, symbol, summary) in items) {
            Row(
                Modifier.fillMaxWidth().heightIn(min = 44.dp).clip(RoundedCornerShape(8.dp))
                    .clickable(role = Role.Button) { navigate(page) }.padding(horizontal = 10.dp),
                horizontalArrangement = Arrangement.spacedBy(10.dp), verticalAlignment = Alignment.CenterVertically,
            ) {
                Glyph(symbol, size = 19)
                Text(page.title, color = AuroraColors.Ink, fontSize = 15.sp, fontWeight = FontWeight.SemiBold)
                Text(summary, Modifier.weight(1f), color = AuroraColors.Muted, fontSize = 12.sp,
                    maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.End)
                AuroraIcon(AuroraIconKind.ChevronRight, AuroraColors.StreamChevron, size = 14.dp)
            }
        }
    }
    Row(Modifier.padding(start = 12.dp, end = 12.dp, top = 8.dp, bottom = 10.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        for (exit in listOf(false, true)) {
            val enabled = exit || !session.watchOnly
            val color = if (exit) AuroraColors.DestructiveRowText else AuroraColors.Ink
            Row(
                Modifier.weight(1f).heightIn(min = 44.dp).clip(RoundedCornerShape(8.dp))
                    .background(if (exit) AuroraColors.StreamExitFill else AuroraColors.Frame)
                    .alpha(if (enabled) 1f else AuroraColors.DisabledActionOpacity)
                    .clickable(enabled, role = Role.Button, onClick = if (exit) disconnect else keyboard),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(6.dp, Alignment.CenterHorizontally),
            ) {
                AuroraIcon(if (exit) AuroraIconKind.Logout else AuroraIconKind.Keyboard, color, size = 17.dp)
                Text(if (exit) "断开远控" else "键盘", color = color, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
            }
        }
    }
}

@Composable
private fun Group(label: String, action: String? = null, perform: (() -> Unit)? = null, content: @Composable ColumnScope.() -> Unit) {
    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text(label, Modifier.weight(1f), color = AuroraColors.Ink, fontSize = 13.sp, fontWeight = FontWeight.SemiBold)
            if (action != null) {
                val color = if (perform != null) AuroraColors.StrongBlue else AuroraColors.DisabledText
                Row(Modifier.heightIn(min = 44.dp).clickable(enabled = perform != null, role = Role.Button) { perform?.invoke() },
                    verticalAlignment = Alignment.CenterVertically) {
                    AuroraIcon(AuroraIconKind.Plus, color, size = 14.dp)
                    Text(action, color = color, fontSize = 12.sp)
                }
            }
        }
        content()
    }
}

@Composable
private fun RowScope.Choice(
    label: String, active: Boolean, enabled: Boolean = true, icon: Symbol? = null,
    weight: Float = 1f, select: () -> Unit,
) {
    val interactions = remember { MutableInteractionSource() }
    val pressed by interactions.collectIsPressedAsState()
    val focused by interactions.collectIsFocusedAsState()
    val color = AuroraColors.choiceForeground(if (active) AuroraColors.SelectedChoiceInk else AuroraColors.Ink, enabled)
    val shape = RoundedCornerShape(8.dp)
    val fill = when {
        enabled && pressed -> AuroraColors.Hover
        active -> AuroraColors.Selected
        else -> AuroraColors.Paper
    }
    Column(
        Modifier.weight(weight).heightIn(min = if (icon == null) 44.dp else 60.dp)
            .background(fill, shape)
            .then(if (enabled && focused) Modifier.border(1.dp, AuroraColors.Blue, shape) else Modifier)
            .semantics { selected = active }
            .clickable(interactionSource = interactions, indication = null, enabled = enabled,
                role = Role.RadioButton, onClick = select).padding(horizontal = 2.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(5.dp, Alignment.CenterVertically),
    ) {
        if (icon != null) {
            Box(Modifier.size(19.dp), contentAlignment = Alignment.Center) {
                Glyph(icon, if (active) color else AuroraColors.choiceForeground(AuroraColors.Muted, enabled),
                    if (icon == Symbol.Microsoft) 15 else 19)
            }
        }
        Text(label, color = color, fontSize = 13.sp, lineHeight = 18.sp, maxLines = 1,
            softWrap = false, textAlign = TextAlign.Center,
            fontWeight = if (active) FontWeight.SemiBold else FontWeight.Normal)
    }
}

@Composable
private fun DisplayChoice(
    display: RemoteDisplay, active: Boolean, selectable: Boolean, showClose: Boolean, closeable: Boolean,
    select: (RemoteDisplay) -> Unit, remove: (RemoteDisplay) -> Unit,
) {
    val shape = RoundedCornerShape(8.dp)
    val color = AuroraColors.choiceForeground(if (active) AuroraColors.SelectedChoiceInk else AuroraColors.Ink,
        active || selectable)
    Row(Modifier.fillMaxWidth().clip(shape).background(if (active) AuroraColors.Selected else AuroraColors.Paper),
        verticalAlignment = Alignment.CenterVertically) {
        Row(Modifier.weight(1f).heightIn(min = 44.dp).semantics { selected = active }
            .clickable(enabled = selectable, role = Role.RadioButton) { select(display) }
            .padding(start = 12.dp, end = if (showClose) 0.dp else 12.dp),
            horizontalArrangement = Arrangement.spacedBy(9.dp), verticalAlignment = Alignment.CenterVertically) {
            Glyph(Symbol.Monitor, if (active) color else AuroraColors.choiceForeground(AuroraColors.Muted, selectable), 16)
            var overflow by remember(display.name) { mutableStateOf(false) }
            val fade = if (!overflow) Modifier else Modifier
                .graphicsLayer { compositingStrategy = CompositingStrategy.Offscreen }
                .drawWithContent {
                    drawContent()
                    drawRect(Brush.horizontalGradient(listOf(AuroraColors.White, AuroraColors.Clear),
                        startX = (size.width - 28.dp.toPx()).coerceAtLeast(0f), endX = size.width),
                        blendMode = BlendMode.DstIn)
                }
            Text(display.name, Modifier.weight(1f).then(fade), color = color, fontSize = 13.sp,
                fontWeight = if (active) FontWeight.SemiBold else FontWeight.Normal,
                maxLines = 1, softWrap = false, overflow = TextOverflow.Clip,
                onTextLayout = { overflow = it.didOverflowWidth })
        }
        if (showClose) {
            Box(Modifier.size(44.dp).semantics { contentDescription = "关闭${display.name}" }
                .clickable(enabled = closeable, role = Role.Button) { remove(display) },
                contentAlignment = Alignment.Center) {
                AuroraIcon(AuroraIconKind.Close, if (closeable) AuroraColors.Muted else AuroraColors.DisabledText, size = 16.dp)
            }
        }
    }
}

@Composable
private fun Setting(
    title: String, symbol: Symbol, enabled: Boolean = true, value: String = "",
    checked: Boolean? = null, click: () -> Unit = {},
) {
    val action = if (checked == null) Modifier.clickable(enabled, role = Role.Button, onClick = click)
        else Modifier.toggleable(checked, enabled, Role.Switch) { click() }
    Row(
        Modifier.fillMaxWidth().heightIn(min = 48.dp).alpha(if (enabled) 1f else AuroraColors.DisabledControlOpacity).then(action),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        Glyph(symbol)
        Text(title, Modifier.weight(1f), fontSize = 13.sp, color = AuroraColors.Ink)
        if (checked == null) {
            if (value.isNotEmpty()) Text(value, Modifier.widthIn(max = 105.dp), color = AuroraColors.Muted,
                fontSize = 12.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
            AuroraIcon(AuroraIconKind.ChevronRight, AuroraColors.Muted, size = 15.dp)
        } else {
            Box(Modifier.size(38.dp, 22.dp)
                .background(if (checked) AuroraColors.Blue else AuroraColors.SwitchOffTrack, CircleShape).padding(3.dp),
                contentAlignment = if (checked) Alignment.CenterEnd else Alignment.CenterStart) {
                Box(Modifier.size(16.dp).background(AuroraColors.White, CircleShape))
            }
        }
    }
}

@Composable
internal fun StreamHint(message: String) {
    Text(message, color = AuroraColors.Muted, fontSize = 12.sp, lineHeight = 17.sp)
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun StreamSlider(
    epoch: Long, label: String, value: Int, range: IntProgression, enabled: Boolean,
    format: (Int) -> String, commit: (Int) -> Unit,
) {
    // Keep drag previews local to this session and send only on release.
    var preview by remember(epoch, label, enabled) { mutableStateOf<Int?>(null) }
    val current = (preview ?: value).coerceIn(range.first, range.last)
    val readout = format(current)
    val blue = if (enabled) AuroraColors.Blue else AuroraColors.Muted
    Column(Modifier.alpha(if (enabled) 1f else AuroraColors.DisabledSliderOpacity)) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            Text(label, fontSize = 13.sp, fontWeight = FontWeight.SemiBold, color = AuroraColors.Ink)
            Text(readout, fontSize = 13.sp, fontWeight = FontWeight.SemiBold, color = AuroraColors.Muted)
        }
        Slider(
            value = current.toFloat(), enabled = enabled,
            interactionSource = remember { MutableInteractionSource() },
            modifier = Modifier.fillMaxWidth().semantics { contentDescription = label; stateDescription = readout },
            valueRange = range.first.toFloat()..range.last.toFloat(),
            steps = (range.last - range.first) / range.step - 1,
            onValueChange = {
                val next = range.first + ((it - range.first) / range.step).roundToInt() * range.step
                preview = next
            },
            onValueChangeFinished = {
                preview?.takeIf { it != value }?.let(commit)
                preview = null
            },
            thumb = { Box(Modifier.size(20.dp).shadow(2.dp, CircleShape)
                .background(blue).border(1.dp, AuroraColors.White, CircleShape)) },
            track = {
                val fraction = (current - range.first).toFloat() / (range.last - range.first)
                Box(Modifier.fillMaxWidth().height(5.dp).background(AuroraColors.Selected, CircleShape)) {
                    Box(Modifier.fillMaxWidth(fraction).fillMaxHeight().background(blue, CircleShape))
                }
            },
        )
    }
}

@Composable
internal fun VideoSettings(
    session: ActiveStreamSession,
    selectDisplay: (RemoteDisplay) -> Unit,
    addDisplay: () -> Unit,
    removeDisplay: (RemoteDisplay) -> Unit,
    video: (HostResolutionMode?, Int?, Int?, Boolean?) -> Unit,
    bitrate: (Int) -> Unit,
    adaptive: (Boolean) -> Unit,
) {
    val ready = !session.watchOnly && !session.switchingDisplay && !session.changingAdaptive
    val idle = ready && session.pendingFps == null
    val locked = session.privacyMode == PrivacyProtectionMode.DisplayOff || session.privacyRestoring
    Group("远端显示器", "新增虚拟屏", addDisplay.takeIf { idle && !locked && session.canCreateDisplay }) {
        Column(Modifier.selectableGroup(), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            val displays = session.sessionDisplays.ifEmpty { listOf(session.activeDisplay) }
            for (display in displays) key(display.id) {
                val active = display.id == session.activeDisplayId
                DisplayChoice(display, active, selectable = ready && !locked && !active && display.selectable,
                    showClose = display.isVirtual && !locked,
                    closeable = idle && (display.removable || (active && displays.any { !it.isVirtual && it.selectable })),
                    select = selectDisplay, remove = removeDisplay)
            }
        }
    }
    val editable = !session.watchOnly && session.connectionError == null
    val resolution = session.selectedResolution
    val canResize = editable && session.canResize
    Group("分辨率") {
        StreamPreferences.controlResolutions.chunked(2).forEach { row ->
            Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                row.forEach { mode ->
                    Choice(mode.shortName, mode == resolution, canResize) { video(mode, null, null, null) }
                }
            }
        }
    }
    Group("帧率") {
        Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
            StreamPreferences.fpsOptions.forEach { fps ->
                Choice(fps.toString(), fps == session.selectedFps, editable && session.canSetFps) {
                    video(null, fps, null, null)
                }
            }
        }
    }
    Group("色度采样") {
        Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
            StreamPreferences.chromaOptions.forEach { value ->
                Choice(value.chromaText(), session.selectedChroma == value, editable && session.canConfigureChroma) {
                    if (value != session.selectedChroma) video(null, null, value, null)
                }
            }
        }
    }
    StreamSlider(session.streamEpoch, "视频码率", session.selectedBitrate,
        StreamPreferences.bitrateSteps, enabled = editable && session.safetySessionId != null,
        format = { if (it % 1000 == 0) "${it / 1000} Mbps" else "${it / 1000f} Mbps" }, commit = bitrate)
    HorizontalDivider(color = AuroraColors.Line)
    Setting("自适应码率", Symbol.Sliders,
        enabled = editable && session.safetySessionId != null,
        checked = session.selectedAdaptive) { adaptive(!session.selectedAdaptive) }
    if (session.changingAdaptive && !session.selectedAdaptive) StreamHint("正在恢复手动码率…")
    Setting("HDR", Symbol.Monitor,
        enabled = editable && session.canConfigureHdr, checked = session.selectedHdr) {
        video(null, null, null, !session.selectedHdr)
    }
}

@Composable
private fun SafetyToggle(
    session: ActiveStreamSession, option: SafetyOption, label: String, icon: Symbol,
    send: (SafetyOption, Int) -> Unit,
) {
    val safety = session.safety
    val value = safety.selected(option)
    val enabled = !session.watchOnly && session.connectionError == null && !safety.unsupported &&
        value != null && safety.available(option)
    Setting(label, icon, enabled = enabled, checked = value == 1) { send(option, if (value == 1) 0 else 1) }
}

@Composable
internal fun AudioSettings(
    session: ActiveStreamSession, onSessionSafety: (SafetyOption, Int) -> Unit,
    sync: (Boolean) -> Unit,
) {
    val profile = session.hostProfile
    val safety = session.safety
    Column {
        SafetyToggle(session, SafetyOption.Mute, "被控端静音", Symbol.Mute, onSessionSafety)
        SafetyToggle(session, SafetyOption.Restore, "结束后恢复电脑声音", Symbol.Audio, onSessionSafety)
        Setting("同步声音到手机", Symbol.Audio, checked = profile.playAudioOnPhone) { sync(!profile.playAudioOnPhone) }
    }
    val gain = safety.selected(SafetyOption.Gain)
    if (!session.watchOnly && !safety.gainUnsupported && gain != null) {
        StreamSlider(session.streamEpoch, "采集音量", gain, 0..100,
            enabled = safety.available(SafetyOption.Gain) && session.connectionError == null,
            format = { "$it%" }, commit = { onSessionSafety(SafetyOption.Gain, it) })
    }
}

@Composable
internal fun InputSettings(
    session: ActiveStreamSession, onMode: (TouchInputMode) -> Unit,
    clipboardReady: Boolean, onClipboardSync: (Boolean) -> Unit,
    nativeAvailable: Boolean = false,
) {
    val native = session.nativeTouchEnabled(nativeAvailable)
    val enabled = !session.watchOnly
    val selected = session.hostProfile.inputMode.effective(native)
    Group("操控模式") {
        Row(Modifier.selectableGroup(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            for (mode in TouchInputMode.sessionModes(native)) {
                val icon = when (mode) {
                    TouchInputMode.Touchpad -> Symbol.Pad
                    TouchInputMode.DirectTouch -> Symbol.Hand
                    TouchInputMode.NativeTouch -> Symbol.Microsoft
                    else -> continue
                }
                Choice(mode.label, selected == mode, enabled, icon) { onMode(mode) }
            }
        }
    }
    Group("虚拟控件") {
        Row(Modifier.selectableGroup(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            for (label in listOf("关闭", "游戏键位", "虚拟手柄")) {
                Choice(label, label == "关闭", enabled = false) {}
            }
        }
        StreamHint("暂不可用")
    }
    Column {
        Setting("同步剪贴板", Symbol.Copy, clipboardReady, checked = session.clipboardEnabled) {
            onClipboardSync(!session.clipboardEnabled)
        }
    }
    if (!enabled) StreamHint("当前为仅观看模式，无法发送输入。")
}

@Composable
internal fun PrivacySettings(
    session: ActiveStreamSession, state: AuroraUiState, setMode: (PrivacyProtectionMode) -> Unit, edit: () -> Unit,
) {
    val supported = !session.privacyUnsupported && session.device.supportsPrivacy && !session.device.certSha256Hex.isNullOrBlank()
    val available = supported && !session.watchOnly && !state.savingWallpaper
    Group("隐私保护") {
        Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
            for (mode in PrivacyProtectionMode.entries) {
                Choice(mode.label, session.selectedPrivacy == mode,
                    available && (mode != PrivacyProtectionMode.DisplayOff || session.privacyDisplayOff),
                    weight = if (mode == PrivacyProtectionMode.Off) .65f else 1f) { setMode(mode) }
            }
        }
    }
    Setting("设置隐私屏保", Symbol.Image, available && !session.privacyBusy && session.privacyConfirmed && session.device.supportsCustomScreensaver,
        state.savedWallpaper.title, click = edit)
    when {
        session.watchOnly -> StreamHint("仅观看模式无法更改隐私设置。")
        !supported -> StreamHint("当前连接不支持隐私保护。")
        session.privacyRestoring -> StreamHint("正在恢复显示器并启动隐私屏保…")
        state.savingWallpaper -> StreamHint("正在保存样式…")
        !session.device.supportsCustomScreensaver -> StreamHint("被控端不支持自定义屏保。")
    }
}

@Composable
internal fun SafetySettings(
    session: ActiveStreamSession, onSessionSafety: (SafetyOption, Int) -> Unit,
    onAutoUnlock: (Boolean) -> Unit, onUnlockPassword: () -> Unit, onManualUnlock: () -> Unit,
) {
    val enabled = !session.watchOnly
    Column {
        Setting("锁屏时自动解锁", Symbol.Safety, enabled, checked = session.hostProfile.autoUnlockEnabled) {
            onAutoUnlock(!session.hostProfile.autoUnlockEnabled)
        }
        Setting(if (session.hostProfile.hasSavedPassword) "更新解锁密码" else "设置解锁密码",
            Symbol.Key, enabled, click = onUnlockPassword)
        if (session.hostProfile.hasSavedPassword && enabled) {
            Setting("立即解锁远端桌面", Symbol.Lock, session.unlockReady && !session.unlockBusy,
                value = if (session.unlockBusy) "正在解锁…" else "", click = onManualUnlock)
        }
        if (session.unlockBusy) StreamHint("正在解锁…")
        session.unlockNotice?.let { StreamHint(it) }
        SafetyToggle(session, SafetyOption.Lock, "结束后锁定电脑", Symbol.Lock, onSessionSafety)
    }
}

@Composable
internal fun PerformanceDetails(
    path: String, session: ActiveStreamSession, sample: AuroraNative.ReceiveStats?, codec: String,
) {
    val short = androidx.compose.ui.platform.LocalConfiguration.current.screenHeightDp <= 370
    Column(Modifier.fillMaxWidth().padding(horizontal = 5.dp)) {
        Row(Modifier.fillMaxWidth().padding(top = if (short) 2.dp else 6.dp),
            verticalAlignment = Alignment.CenterVertically) {
            Text("网络延迟", Modifier.weight(1f), color = AuroraColors.Muted, fontSize = 13.sp, lineHeight = 18.sp)
            if (sample != null) {
                val tint = if (sample.poor) AuroraColors.SignalWarning else AuroraColors.StatusOnline
                Glyph(Symbol.Signal, tint, 16)
                Text(if (sample.poor) "网络较差" else "良好", Modifier.padding(start = 4.dp),
                    color = tint, fontSize = 13.sp, lineHeight = 18.sp, fontWeight = FontWeight.Medium)
            }
        }
        Row(Modifier.fillMaxWidth().padding(top = 3.dp, bottom = if (short) 6.dp else 9.dp),
            horizontalArrangement = Arrangement.spacedBy(16.dp), verticalAlignment = Alignment.CenterVertically) {
            Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                Text(sample?.rttMs?.toString() ?: "—", Modifier.alignByBaseline(), color = AuroraColors.Ink,
                    fontSize = 44.sp, lineHeight = 50.sp, fontWeight = FontWeight.SemiBold, letterSpacing = (-1).sp)
                if (sample?.rttMs != null) Text("ms", Modifier.alignByBaseline(),
                    fontSize = 16.sp, color = AuroraColors.Ink, fontWeight = FontWeight.Medium)
            }
            if (sample?.history?.any { it >= 0 } == true) LatencyTrend(sample.history, Modifier.weight(1f))
        }
        val m = session.metrics
        val chroma = session.videoChroma?.chromaText() ?: m.chromaLabel
        val fields = listOf(
            "接收码率" to (sample?.let { "%.2f Mbps".format(it.receivedKbps / 1000.0) } ?: "—"),
            "网络丢帧" to (sample?.lossHundredths?.let { "%.2f%%".format(it / 100.0) } ?: "—"),
            "画面分辨率" to "${m.width} × ${m.height}",
            "接收帧率" to (sample?.let { "%.1f FPS".format(it.fpsHundredths / 100.0) } ?: "—"),
            "视频编码" to (if (codec == "—") codec else "$codec · $chroma"),
            "平均解码耗时" to (sample?.decodeUs?.let { "%.1f ms".format(it / 1000.0) } ?: "—"),
        )
        val gap = Arrangement.spacedBy(16.dp)
        Box(Modifier.fillMaxWidth().height(1.dp).background(AuroraColors.Line))
        Row(Modifier.fillMaxWidth().padding(vertical = if (short) 7.dp else 10.dp),
            horizontalArrangement = gap, verticalAlignment = Alignment.CenterVertically) {
            Text("连接路径", Modifier.weight(1.15f), color = AuroraColors.Muted, fontSize = 12.sp, lineHeight = 17.sp)
            Text(path, Modifier.weight(1f), color = AuroraColors.Ink, fontWeight = FontWeight.Medium,
                fontSize = 13.sp, lineHeight = 22.sp)
        }
        Box(Modifier.fillMaxWidth().height(1.dp).background(AuroraColors.Line))
        val rowGap = if (short) 11.dp else 15.dp
        for (pair in fields.chunked(2)) {
            Row(Modifier.fillMaxWidth().padding(top = rowGap), horizontalArrangement = gap) {
                pair.forEachIndexed { index, (label, value) ->
                    Column(Modifier.weight(if (index == 0) 1.15f else 1f).semantics(mergeDescendants = true) {},
                        verticalArrangement = Arrangement.spacedBy(3.dp)) {
                        Text(label, color = AuroraColors.Muted, fontSize = 12.sp, lineHeight = 17.sp)
                        Text(value, color = AuroraColors.Ink, fontSize = 16.sp, lineHeight = 22.sp,
                            fontWeight = FontWeight.Medium)
                    }
                }
            }
        }
    }
}

@Composable
private fun LatencyTrend(history: List<Int>, modifier: Modifier) {
    Canvas(modifier.height(48.dp).semantics { contentDescription = "最近 30 秒网络延迟" }) {
        if (size.width <= 16.dp.toPx()) return@Canvas
        val ceiling = maxOf(30, history.maxOrNull() ?: 0)
        val dx = (size.width - 8.dp.toPx()) / history.lastIndex.coerceAtLeast(1)
        val tint = Brush.horizontalGradient(listOf(AuroraColors.LatencyHalo, AuroraColors.Blue), endX = size.width * .42f)
        val fill = Brush.verticalGradient(listOf(AuroraColors.LatencyFill, AuroraColors.Clear))
        var start = 0
        while (start < history.size) {
            if (history[start] < 0) { start++; continue }
            var end = start
            while (end < history.lastIndex && history[end + 1] >= 0) end++
            fun y(i: Int) = size.height * (.76f - .60f * history[i] / ceiling)
            val line = Path().apply {
                moveTo(start * dx, y(start))
                for (index in start + 1..end) lineTo(index * dx, y(index))
            }
            if (end > start) {
                drawPath(line, tint, style = Stroke(1.6.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round))
                line.lineTo(end * dx, size.height)
                line.lineTo(start * dx, size.height)
                line.close()
                drawPath(line, fill)
            }
            val point = Offset(end * dx, y(end))
            if (end == history.lastIndex) {
                drawCircle(AuroraColors.LatencyHalo, 7.dp.toPx(), point)
                drawCircle(AuroraColors.Blue, 3.dp.toPx(), point)
            } else if (start == end) drawCircle(AuroraColors.Blue, 1.5.dp.toPx(), point)
            start = end + 1
        }
    }
}
