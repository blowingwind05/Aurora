// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import io.github.blowingwind05.aurora.core.AuroraNative
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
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
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Slider
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.scale
import androidx.compose.ui.graphics.vector.PathParser
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import io.github.blowingwind05.aurora.media.AuroraStreamEngine
import io.github.blowingwind05.aurora.model.*
import io.github.blowingwind05.aurora.protocol.SafetyOption
import kotlin.math.roundToInt

// Stream-specific line art in the 24-unit coordinate system of the mobile prototype.
private enum class Symbol(val icon: AuroraIconKind? = null, val path: String = "") {
    Monitor(AuroraIconKind.Monitor), Pad(AuroraIconKind.Pointer), Keyboard(AuroraIconKind.Keyboard),
    Sliders(AuroraIconKind.Sliders), Copy(AuroraIconKind.Copy), Key(AuroraIconKind.KeyRound),
    Audio(path = "M11 4 5 9H2v6h3l6 5zM15 8q4 4 0 8M18 5q7 7 0 14"),
    Mute(path = "M11 4 5 9H2v6h3l6 5zM16 9l6 6m0-6-6 6"),
    Privacy(path = "M2 2l20 20M9 5q8-2 13 7l-2 3M5 7l-3 5q6 10 15 6M9 10a3 3 0 0 0 5 5"),
    Safety(path = "M12 2l8 3v6q0 7-8 11-8-4-8-11V5zM9 12l2 2 4-4"),
    Lock(path = "M5 10h14q2 0 2 2v8q0 2-2 2H5q-2 0-2-2v-8q0-2 2-2M7 10V7a5 5 0 0 1 10 0v3"),
    Grid(path = "M4 3h16q1 0 1 1v16q0 1-1 1H4q-1 0-1-1V4q0-1 1-1M12 3v18M3 12h18"),
    Hand(path = "M8 13V5a1.5 1.5 0 0 1 3 0v5-7a1.5 1.5 0 0 1 3 0v7-5a1.5 1.5 0 0 1 3 0v6-3a1.5 1.5 0 0 1 3 0v7q0 7-7 7-4 0-6-3l-5-6q0-3 3-2l3 3"),
    Gamepad(path = "M7 5h10q4 0 4 4l1 8q-1 4-6-1H8q-5 5-6 1l1-8q0-4 4-4M6 11h4M8 9v4M15 12h.1M18 10h.1"),
}

@Composable
private fun Glyph(symbol: Symbol, tint: Color = AuroraColors.Muted, size: Int = 17) {
    if (symbol.icon != null) {
        AuroraIcon(symbol.icon, tint, size = size.dp)
    } else {
        val path = remember(symbol) { PathParser().parsePathString(symbol.path).toPath() }
        Canvas(Modifier.size(size.dp)) {
            scale(this.size.width / 24f, pivot = Offset.Zero) {
                drawPath(path, tint, style = Stroke(2f, cap = StrokeCap.Round, join = StrokeJoin.Round))
            }
        }
    }
}

@Composable
internal fun StreamPrivacyBadge(mode: PrivacyProtectionMode, modifier: Modifier) {
    Row(modifier.background(AuroraColors.StreamHudBg, RoundedCornerShape(6.dp))
        .padding(horizontal = 8.dp, vertical = 3.dp),
        horizontalArrangement = Arrangement.spacedBy(5.dp), verticalAlignment = Alignment.CenterVertically) {
        Glyph(Symbol.Privacy, AuroraColors.StreamHighlight, 13)
        Text(if (mode == PrivacyProtectionMode.DisplayOff) "已关闭本地显示器" else "隐私屏保运行中",
            color = AuroraColors.StreamSecondaryText, fontSize = 11.sp, fontWeight = FontWeight.Medium)
    }
}

private val HostResolutionMode.shortName get() = when (this) {
    HostResolutionMode.FollowHost -> "跟随主机"
    HostResolutionMode.FitScreen -> "铺满全屏"
    HostResolutionMode.P1440 -> "2K"
    HostResolutionMode.P2160 -> "4K"
    else -> wireKey
}


@Composable
internal fun ColumnScope.StreamMenu(
    session: ActiveStreamSession,
    navigate: (StreamPage) -> Unit,
    keyboard: () -> Unit,
    disconnect: () -> Unit,
) {
    val profile = session.hostProfile
    val confirmed = session.safety.snapshot
    val audio = when {
        confirmed == null -> if (profile.playAudioOnPhone) "手机播放 · ${profile.streamVolumePercent}%" else "手机静音"
        !profile.playAudioOnPhone || profile.streamVolumePercent == 0 ->
            if (confirmed.muted) "全部静音" else "仅远端播放"
        confirmed.muted -> "远端静音 · ${profile.streamVolumePercent}%"
        else -> "同步播放 · ${profile.streamVolumePercent}%"
    }
    val privacy = when {
        session.privacyRestoring -> "正在恢复显示器…"
        session.privacyBusy -> "正在确认…"
        !session.device.supportsPrivacy || session.privacyUnsupported -> "不可用"
        !session.privacyConfirmed -> "未确认"
        session.privacyMode == PrivacyProtectionMode.Off -> "已关闭"
        else -> session.privacyMode.label
    }
    Column(
        Modifier.weight(1f).verticalScroll(rememberScrollState()).padding(horizontal = 8.dp, vertical = 10.dp),
        verticalArrangement = Arrangement.spacedBy(2.dp),
    ) {
        val items = listOf(
            Triple(StreamPage.Video, Symbol.Monitor, "${profile.resolutionMode.shortName} · ${profile.fps} FPS"),
            Triple(StreamPage.Input, Symbol.Pad, if (session.watchOnly) "仅观看" else profile.inputMode.label),
            Triple(StreamPage.Audio, Symbol.Audio, audio),
            Triple(StreamPage.Privacy, Symbol.Privacy, privacy),
            Triple(StreamPage.Safety, Symbol.Safety, if (confirmed?.lockOnEnd == true) "结束时锁屏" else "电脑操作"),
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
    val color = if (active) AuroraColors.SelectedChoiceInk else AuroraColors.Ink
    Row(
        Modifier.weight(weight).heightIn(min = 44.dp).clip(RoundedCornerShape(8.dp))
            .background(if (active) AuroraColors.Selected else AuroraColors.Paper)
            .alpha(if (enabled) 1f else AuroraColors.DisabledChoiceOpacity).semantics { selected = active }
            .clickable(enabled, role = Role.RadioButton, onClick = select).padding(horizontal = 3.dp),
        horizontalArrangement = Arrangement.spacedBy(6.dp, Alignment.CenterHorizontally),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (icon != null) Glyph(icon, if (active) color else AuroraColors.Muted, 16)
        Text(label, color = color, fontSize = 13.sp, textAlign = TextAlign.Center,
            fontWeight = if (active) FontWeight.SemiBold else FontWeight.Normal)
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
    label: String, value: Int, range: IntProgression, enabled: Boolean, live: Boolean,
    format: (Int) -> String, commit: (Int) -> Unit,
) {
    // Local audio follows the finger. Send only the final bitrate to the remote encoder.
    var preview by remember(label, enabled) { mutableStateOf<Int?>(null) }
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
                if (live) commit(next) else preview = next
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
    video: (HostResolutionMode?, Int?, VideoCodecOption?, Boolean?, Boolean?, Boolean?) -> Unit,
    bitrate: (Int) -> Unit,
) {
    val p = session.hostProfile
    val device = session.device
    val ready = !session.watchOnly && !session.switchingDisplay
    val idle = ready && session.pendingFps == null
    Group("远端显示器", "新增虚拟屏", addDisplay.takeIf { idle && session.canCreateDisplay }) {
        session.sessionDisplays.ifEmpty { listOf(session.activeDisplay) }.chunked(3).forEach { displays ->
            Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                displays.forEach { d ->
                    val active = d.id == session.activeDisplayId
                    Choice(d.name, active, ready && !active && d.selectable) { selectDisplay(d) }
                    if (d.isVirtual) {
                        val closeable = idle && (d.removable || (active && session.sessionDisplays.any { !it.isVirtual && it.selectable }))
                        Box(Modifier.size(44.dp).semantics { contentDescription = "关闭${d.name}" }
                            .clickable(enabled = closeable, role = Role.Button) { removeDisplay(d) },
                            contentAlignment = Alignment.Center) {
                            AuroraIcon(AuroraIconKind.Close, if (closeable) AuroraColors.Muted else AuroraColors.DisabledText, size = 16.dp)
                        }
                    }
                }
            }
        }
    }
    val resolutions = StreamPreferences.resolutions.filterNot { it == HostResolutionMode.P2160 }
    val resolution = session.pendingResolution ?: p.resolutionMode
    val canResize = idle && session.canResize
    Group("分辨率") {
        Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
            resolutions.forEach { mode ->
                Choice(mode.shortName, mode == resolution, canResize, weight = if (mode == resolutions.first()) 1.4f else 1f) {
                    video(mode, null, null, null, null, null)
                }
            }
        }
    }
    Group("帧率") {
        Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
            StreamPreferences.fpsOptions.forEach { fps ->
                Choice(fps.toString(), fps == (session.pendingFps ?: p.fps), idle && session.canSetFps) {
                    video(null, fps, null, null, null, null)
                }
            }
        }
    }
    StreamSlider("视频码率", session.pendingBitrateKbps ?: session.metrics.bitrateKbps, StreamPreferences.bitrateSteps, enabled = !session.watchOnly, live = false,
        format = { if (it % 1000 == 0) "${it / 1000} Mbps" else "${it / 1000f} Mbps" }, commit = bitrate)
    Group("更多分辨率") {
        Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
            Choice("铺满全屏", resolution == HostResolutionMode.FitScreen, canResize) {
                video(HostResolutionMode.FitScreen, null, null, null, null, null)
            }
            if (HostResolutionMode.P2160 in StreamPreferences.resolutions &&
                (session.activeDisplay.width >= 3200 || device.hostSupportsHevc || device.hostSupportsAv1 ||
                    p.resolutionMode == HostResolutionMode.P2160)) {
                Choice("4K", resolution == HostResolutionMode.P2160, canResize) {
                    video(HostResolutionMode.P2160, null, null, null, null, null)
                }
            }
        }
    }
    val (av1, hevc) = remember { AuroraStreamEngine.detectHardwareCodecs() }
    fun plan(codec: VideoCodecOption, hdr: Boolean) = AuroraNative.videoPlan(
        codec.coreCode, device.serverCodecModeSupport, av1, hevc, hdr, true)
    val selected = plan(p.codec, p.hdrEnabled)
    Group("编码格式") {
        Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
            for (codec in StreamPreferences.codecs) {
                if (codec != VideoCodecOption.Auto && plan(codec, false).codec != codec.coreCode) continue
                Choice(codec.badge, p.codec == codec) { video(null, null, codec, null, null, null) }
            }
        }
        if (plan(p.codec, true).hdr) Setting("HDR 10-bit", Symbol.Monitor, checked = p.hdrEnabled) {
            video(null, null, null, !p.hdrEnabled, null, null)
        }
        if (selected.yuv444) Setting("YUV 4:4:4", Symbol.Monitor, checked = p.yuv444Enabled) {
            video(null, null, null, null, !p.yuv444Enabled, null)
        }
    }
    if (session.pendingResolution != null) StreamHint("正在确认分辨率…")
    else if (session.switchingDisplay) StreamHint("正在更新显示器…")
    else if (session.pendingFps != null) StreamHint("正在确认帧率…")
}

@Composable
private fun SafetyToggle(
    session: ActiveStreamSession, option: SafetyOption, label: String, icon: Symbol,
    send: (SafetyOption, Int) -> Unit,
) {
    val safety = session.safety
    val value = safety.value(option)
    val reason = when {
        session.watchOnly -> "仅观看"
        session.connectionError != null -> "未连接"
        safety.unsupported -> "不支持"
        safety.changing == option -> "等待确认…"
        value == null -> "正在确认…"
        !safety.available(option) -> "当前不可用"
        else -> null
    }
    if (value == null) {
        Row(Modifier.fillMaxWidth().heightIn(min = 48.dp).semantics(mergeDescendants = true) { disabled() },
            verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Glyph(icon)
            Text(label, Modifier.weight(1f), color = AuroraColors.Muted, fontSize = 13.sp)
            StreamHint(reason.orEmpty())
        }
        return
    }
    Setting(label, icon, enabled = reason == null && safety.changing == null, checked = value == 1) {
        send(option, if (value == 1) 0 else 1)
    }
    if (reason != null) StreamHint(reason)
}

@Composable
internal fun AudioSettings(
    session: ActiveStreamSession, onSessionSafety: (SafetyOption, Int) -> Unit,
    sync: (Boolean) -> Unit, volume: (Int) -> Unit,
) {
    val profile = session.hostProfile
    val safety = session.safety
    Column {
        SafetyToggle(session, SafetyOption.Mute, "被控端静音", Symbol.Mute, onSessionSafety)
        SafetyToggle(session, SafetyOption.Restore, "结束后恢复电脑声音", Symbol.Audio, onSessionSafety)
        safety.message?.let { StreamHint(it) }
        Setting("同步声音到手机", Symbol.Audio, checked = profile.playAudioOnPhone) { sync(!profile.playAudioOnPhone) }
    }
    StreamSlider("串流音量", profile.streamVolumePercent, 0..100, enabled = profile.playAudioOnPhone,
        live = true, format = { "$it%" }, commit = volume)
    val gain = safety.gain
    when {
        session.watchOnly -> Unit
        safety.gainUnsupported -> StreamHint("被控端不支持调节采集音量")
        gain == null -> StreamHint("正在确认被控端采集音量…")
        else -> StreamSlider("被控端采集音量", gain, 0..100,
            enabled = !safety.changingGain && session.connectionError == null, live = false,
            format = { "$it%" }, commit = { onSessionSafety(SafetyOption.Gain, it) })
    }
    if (safety.changingGain) StreamHint("正在确认采集音量…")
    safety.gainMessage?.let { StreamHint(it) }
}

@Composable
internal fun InputSettings(
    session: ActiveStreamSession, plans: List<VkPlanPreset>, usePlan: Boolean, dualStick: Boolean,
    onMode: (TouchInputMode) -> Unit, onPlan: (VkPlanPreset?) -> Unit, onEdit: () -> Unit,
    onDualStick: (Boolean) -> Unit, onKeyboard: () -> Unit, onStats: (Boolean) -> Unit, onOpenText: () -> Unit,
    clipboardReady: Boolean, onClipboardSync: (Boolean) -> Unit,
) {
    val p = session.hostProfile
    val enabled = !session.watchOnly
    Group("操控模式") {
        TouchInputMode.entries.chunked(2).forEach { modes ->
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                modes.forEach { mode ->
                    val icon = when (mode) {
                        TouchInputMode.Touchpad -> Symbol.Pad
                        TouchInputMode.DirectTouch -> Symbol.Hand
                        TouchInputMode.GamingVkPlan -> Symbol.Grid
                        TouchInputMode.VirtualGamepad -> Symbol.Gamepad
                    }
                    Choice(mode.label, enabled && mode == p.inputMode, enabled, icon) { onMode(mode) }
                }
            }
        }
    }
    Column {
        Setting("快捷扩展键盘", Symbol.Keyboard, enabled,
            if (session.extendedKeyboardVisible) "已展开" else "已收起", click = onKeyboard)
        Setting("性能统计", Symbol.Sliders, checked = p.showCornerStats) { onStats(!p.showCornerStats) }
        Setting("同步剪贴板", Symbol.Copy, clipboardReady, checked = session.clipboardEnabled) {
            onClipboardSync(!session.clipboardEnabled)
        }
        Setting("发送文字", Symbol.Keyboard, enabled, click = onOpenText)
    }
    if (!enabled) StreamHint("当前为仅观看模式，无法发送输入。")
    if (enabled && p.inputMode == TouchInputMode.GamingVkPlan) {
        Group("键位方案") {
            Row { Choice("精简键位", !usePlan) { onPlan(null) } }
            plans.forEach { plan ->
                Row { Choice(plan.name, usePlan && plan.id == p.activeVkPresetId) { onPlan(plan) } }
            }
            if (usePlan) Setting(if (session.editingVkLayout) "完成调整" else "拖动调整按键位置",
                Symbol.Grid, click = onEdit)
        }
    }
    if (enabled && p.inputMode == TouchInputMode.VirtualGamepad) {
        Setting("显示右摇杆", Symbol.Gamepad, checked = dualStick) { onDualStick(!dualStick) }
    }
}

@Composable
internal fun PrivacySettings(
    session: ActiveStreamSession, state: AuroraUiState, setMode: (PrivacyProtectionMode) -> Unit, edit: () -> Unit,
) {
    val supported = !session.privacyUnsupported && session.device.supportsPrivacy && !session.device.certSha256Hex.isNullOrBlank()
    val available = supported && !session.watchOnly && !session.privacyBusy && !state.savingWallpaper
    Group("隐私模式") {
        Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
            for (mode in PrivacyProtectionMode.entries) {
                Choice(mode.label, session.privacyConfirmed && session.privacyMode == mode,
                    available && (mode != PrivacyProtectionMode.DisplayOff || session.privacyDisplayOff),
                    weight = if (mode == PrivacyProtectionMode.Off) .65f else 1f) { setMode(mode) }
            }
        }
    }
    Setting("设置隐私屏保", Symbol.Privacy, available && session.privacyConfirmed && session.device.supportsCustomScreensaver,
        state.savedWallpaper.title, click = edit)
    when {
        session.watchOnly -> StreamHint("仅观看模式无法更改隐私设置。")
        !supported -> StreamHint("当前连接不支持隐私保护。")
        session.privacyRestoring -> StreamHint("正在恢复显示器并启动隐私屏保…")
        session.privacyBusy -> StreamHint("正在确认隐私保护状态…")
        !session.privacyConfirmed -> StreamHint("隐私保护状态暂未确认。")
        state.savingWallpaper -> StreamHint("正在保存样式…")
        !session.device.supportsCustomScreensaver -> StreamHint("被控端不支持自定义屏保。")
    }
}

@Composable
internal fun SafetySettings(
    session: ActiveStreamSession, onSessionSafety: (SafetyOption, Int) -> Unit,
    onCtrlAltDel: () -> Unit, onDesktop: () -> Unit,
    onTaskView: () -> Unit, onLock: () -> Unit,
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
        session.safety.message?.let { StreamHint(it) }
    }
    Column {
        Setting("发送 Ctrl + Alt + Del", Symbol.Keyboard, enabled, click = onCtrlAltDel)
        Setting("显示桌面 (Win + D)", Symbol.Monitor, enabled, click = onDesktop)
        Setting("任务视图 (Win + Tab)", Symbol.Grid, enabled, click = onTaskView)
        Setting("锁定电脑屏幕", Symbol.Lock, enabled, click = onLock)
    }
}
