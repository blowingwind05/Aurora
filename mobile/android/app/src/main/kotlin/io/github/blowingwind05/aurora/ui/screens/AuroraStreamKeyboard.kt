// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import io.github.blowingwind05.aurora.diagnostics.TraceLog
import android.app.Activity
import android.os.Build
import android.view.WindowManager
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.focusable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.border
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.input.key.*
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import io.github.blowingwind05.aurora.media.DockKey
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.HostPlatform
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors

private enum class KeyboardTab(val title: String) {
    Ime("系统输入法"), Shortcuts("快捷键"), Computer("电脑键盘")
}

@Composable
internal fun StreamKeyboard(
    modifier: Modifier,
    session: ActiveStreamSession,
    onDockKey: (DockKey) -> Boolean,
    onRelease: () -> Unit,
    imeAllowed: Boolean,
    onImeCommit: (String) -> Boolean,
    onCollapse: () -> Unit,
) = key(session.streamEpoch, session.device.hostPlatform) {
    val host = session.device.hostPlatform
    var tab by remember { mutableStateOf(KeyboardTab.Ime) }
    var editing by remember { mutableStateOf(false) }
    val enabled = imeAllowed && !session.watchOnly && !session.remoteLocked && !session.unlockBusy &&
        session.connectionError == null && session.pendingResolution == null
    val ime = tab == KeyboardTab.Ime && enabled
    val focus = remember { FocusRequester() }
    val view = LocalView.current
    val collapse by rememberUpdatedState(onCollapse)
    DisposableEffect(tab, enabled, editing) { onDispose { onRelease() } }
    LaunchedEffect(tab, editing) {
        if (tab != KeyboardTab.Ime && !editing) focus.requestFocus()
    }
    if (ime) {
        val insets = WindowInsets.ime
        val density = LocalDensity.current
        LaunchedEffect(insets, density) {
            var shown = false
            snapshotFlow { insets.getBottom(density) > 0 }.collect { visible ->
                if (visible) shown = true else if (shown && tab == KeyboardTab.Ime) collapse()
            }
        }
    }
    fun dispatch(event: DockKey): Boolean =
        enabled && !editing && view.hasWindowFocus() && tab != KeyboardTab.Ime && onDockKey(event)

    Column(modifier.fillMaxWidth()
        .shadow(12.dp, ambientColor = AuroraColors.KeyboardShadow, spotColor = AuroraColors.KeyboardShadow)
        .background(AuroraColors.Frame)
        .onPreviewKeyEvent {
            if (editing || it.key != Key.Escape) false else {
                if (it.type == KeyEventType.KeyUp) collapse()
                true
            }
        }.focusRequester(focus).focusable(!editing && !ime)) {
        if (!editing) {
            Box {
                if (ime) StreamImeAnchor { text ->
                    tab == KeyboardTab.Ime && enabled && view.hasWindowFocus() && onImeCommit(text)
                }
                KeyboardBar(tab, { next ->
                    if (next != tab) {
                        onRelease()
                        tab = next
                    }
                }, onCollapse)
            }
        }
        when (tab) {
            KeyboardTab.Ime -> Unit
            KeyboardTab.Shortcuts -> CompositionLocalProvider(LocalKeyboardHost provides host) {
                ShortcutPanel(mac = host == HostPlatform.Mac, windows = host == HostPlatform.Windows,
                    onShortcut = { codes ->
                        if (host == HostPlatform.Windows && codes.size == 3 &&
                            codes.containsAll(listOf("Ctrl", "Alt", "Del"))) {
                            TraceLog.event("safety", "sas_tap", "enabled" to enabled,
                                "focused" to view.hasWindowFocus(), "editing" to editing)
                        }
                        if (tab == KeyboardTab.Shortcuts) dispatch(DockKey.Shortcut(codes))
                    },
                    onEditing = { editing = it })
            }
            KeyboardTab.Computer -> ComputerKeyboard(host, enabled, ::dispatch, onRelease)
        }
    }
}

@Composable
private fun KeyboardBar(tab: KeyboardTab, select: (KeyboardTab) -> Unit, close: () -> Unit) {
    val height = if (LocalConfiguration.current.screenHeightDp <= 330) 36.dp else 42.dp
    BoxWithConstraints(Modifier.fillMaxWidth().height(height).background(AuroraColors.White)) {
        val tight = maxWidth <= 420.dp
        val compact = maxWidth <= 510.dp
        val padding = when {
            tight -> 4.dp
            compact -> 7.dp
            else -> (maxWidth * .022f).coerceIn(8.dp, 24.dp)
        }
        val font = when { tight -> 12.sp; compact -> 13.sp; else -> 14.sp }
        Row(Modifier.fillMaxSize().padding(horizontal = if (tight) 2.dp else 8.dp),
            verticalAlignment = Alignment.CenterVertically) {
            Row(Modifier.weight(1f).selectableGroup(),
                horizontalArrangement = Arrangement.spacedBy(if (tight) 0.dp else 4.dp)) {
                for (item in KeyboardTab.entries) {
                    val active = item == tab
                    Box(Modifier.fillMaxHeight().selectable(active, role = Role.Tab) { select(item) }
                        .padding(horizontal = padding), contentAlignment = Alignment.Center) {
                        Text(item.title, color = if (active) AuroraColors.Blue else AuroraColors.Muted, fontSize = font,
                            maxLines = 1, softWrap = false, fontWeight = if (active) FontWeight.SemiBold else FontWeight.Normal)
                        if (active) Box(Modifier.align(Alignment.BottomCenter).size(24.dp, 3.dp)
                            .background(AuroraColors.Blue, RoundedCornerShape(2.dp)))
                    }
                }
            }
            Row(Modifier.fillMaxHeight().widthIn(min = if (tight) 34.dp else 42.dp)
                .semantics { contentDescription = "收起键盘" }.clickable(role = Role.Button, onClick = close)
                .padding(horizontal = if (tight) 5.dp else 10.dp),
                horizontalArrangement = Arrangement.spacedBy(5.dp, Alignment.CenterHorizontally),
                verticalAlignment = Alignment.CenterVertically) {
                AuroraIcon(AuroraIconKind.ChevronDown, AuroraColors.Muted, size = 17.dp)
                if (!compact) Text("收起", color = AuroraColors.Muted, fontSize = 13.sp)
            }
        }
    }
}

@Composable
private fun StreamImeAnchor(onCommit: (String) -> Boolean) {
    val commit by rememberUpdatedState(onCommit)
    val window = (LocalView.current.context as? Activity)?.window
    // Pre-R devices need adjustResize to report keyboard insets in edge-to-edge.
    DisposableEffect(window) {
        val old = window?.attributes?.softInputMode
        if (Build.VERSION.SDK_INT >= 30 && window != null && old != null) {
            val adjust = WindowManager.LayoutParams.SOFT_INPUT_MASK_ADJUST
            window.setSoftInputMode((old and adjust.inv()) or WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING)
        }
        onDispose {
            if (Build.VERSION.SDK_INT >= 30 && old != null) window.setSoftInputMode(old)
        }
    }
    AndroidView(
        factory = { context -> StreamImeView(context) { commit(it) } },
        modifier = Modifier.size(1.dp),
        onReset = null,
        onRelease = { it.dispose() },
    )
}

@Composable
internal fun StreamTextEntry(send: (String) -> Unit) {
    var text by remember { mutableStateOf("") }
    fun submit() {
        if (text.isNotEmpty()) {
            send(text)
            text = ""
        }
    }
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        BasicTextField(
            value = text, onValueChange = { text = it },
            modifier = Modifier.weight(1f).semantics { contentDescription = "发送文字到电脑" }
                .background(AuroraColors.White, RoundedCornerShape(7.dp)).border(1.dp, AuroraColors.Line, RoundedCornerShape(7.dp))
                .heightIn(min = 44.dp).padding(10.dp),
            textStyle = TextStyle(color = AuroraColors.Ink, fontSize = 14.sp),
            maxLines = 5,
            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Default),
            keyboardActions = KeyboardActions(onSend = { submit() }),
            decorationBox = { field ->
                if (text.isEmpty()) Text("输入文字", color = AuroraColors.Muted, fontSize = 14.sp)
                field()
            },
        )
        Box(Modifier.heightIn(min = 44.dp).clip(RoundedCornerShape(8.dp)).alpha(if (text.isEmpty()) AuroraColors.DisabledActionOpacity else 1f)
            .background(AuroraColors.PrimarySolid).clickable(text.isNotEmpty(), role = Role.Button, onClick = ::submit)
            .padding(horizontal = 14.dp), contentAlignment = Alignment.Center) {
            Text("发送", color = AuroraColors.White, fontSize = 13.sp)
        }
    }
}
