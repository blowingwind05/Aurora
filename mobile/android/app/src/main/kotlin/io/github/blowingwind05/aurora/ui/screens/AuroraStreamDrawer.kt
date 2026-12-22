// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.tween
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.foundation.focusable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.HorizontalDivider
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.input.key.*
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChange
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.IntOffset
import kotlinx.coroutines.delay
import kotlin.math.roundToInt

internal enum class StreamPage(val title: String) {
    Home("远控菜单"), Video("画面"), Input("输入"), Audio("声音"), Privacy("隐私"), Safety("安全"), Stats("性能统计"),
    Wallpaper("设置隐私屏保"), SendText("发送文字");

    val parent: StreamPage? get() = when (this) {
        Home -> null
        Wallpaper -> Privacy
        SendText -> Input
        else -> Home
    }
}

private enum class Dock { Left, Right, Bottom }

@Composable
internal fun StreamOrb(visible: Boolean, game: Boolean, keyboardHeight: Int, onOpen: () -> Unit) {
    // Keep the normal dock intact during temporary keyboard / controller avoidance.
    var dock by rememberSaveable { mutableStateOf<Dock?>(null) }
    var fraction by rememberSaveable { mutableFloatStateOf(0f) }
    val special = game || keyboardHeight > 0
    var temporary by remember(special) { mutableStateOf<Dock?>(null) }
    var temporaryFraction by remember(special) { mutableFloatStateOf(0f) }
    var stowed by remember { mutableStateOf(false) }
    var held by remember { mutableStateOf(false) }
    var drag by remember { mutableStateOf<Offset?>(null) }
    LaunchedEffect(visible, held, game, keyboardHeight) {
        if (held || !visible) return@LaunchedEffect
        stowed = false
        delay(2200)
        stowed = true
    }
    if (!visible) return
    BoxWithConstraints(Modifier.fillMaxSize()) {
        val density = LocalDensity.current.density
        val maxX = (constraints.maxWidth - 44 * density).coerceAtLeast(0f)
        val maxY = (constraints.maxHeight - 44 * density).coerceAtLeast(0f)
        val edge = temporary ?: dock?.takeUnless { special && it == Dock.Bottom } ?: Dock.Right
        val position = when {
            temporary != null -> temporaryFraction
            special && dock == Dock.Bottom -> 0f
            else -> fraction
        }
        val inset = 12 * density
        val initial = dock == null && temporary == null && !stowed
        // Match the compact shoulder / ABXY margins on short landscape windows.
        val shortGame = game && maxHeight < 290.dp
        val minY = when {
            shortGame -> 58 * density
            game -> 90 * density
            else -> inset
        }.coerceAtMost(maxY * .45f)
        val cluster = when {
            shortGame -> 140 * density
            game -> 158 * density
            else -> inset
        }
        val limit = maxY - maxOf(cluster, keyboardHeight + inset)
        val parked = when (edge) {
            Dock.Bottom -> Offset((maxX * position).coerceIn(inset, maxOf(inset, maxX - inset)), maxY)
            else -> Offset(
                if (edge == Dock.Left) 0f else if (initial) maxX - inset else maxX,
                (position * maxY).coerceIn(minY, maxOf(minY, limit)),
            )
        }
        val compact = stowed && drag == null
        val bottom = edge == Dock.Bottom
        val thickness by animateDpAsState(if (compact) 20.dp else 44.dp, tween(160), label = "orb")
        val shape = when {
            initial || drag != null -> RoundedCornerShape(13.dp)
            bottom -> RoundedCornerShape(topStart = 11.dp, topEnd = 11.dp)
            edge == Dock.Left -> RoundedCornerShape(topEnd = 11.dp, bottomEnd = 11.dp)
            else -> RoundedCornerShape(topStart = 11.dp, bottomStart = 11.dp)
        }
        val currentPark by rememberUpdatedState(parked)
        Box(
            Modifier.offset {
                val p = drag ?: parked
                IntOffset(p.x.roundToInt(), p.y.roundToInt())
            }.size(44.dp)
                .semantics { contentDescription = "打开控制中心" }
                .pointerInput(maxX, maxY, special) {
                    awaitEachGesture {
                        val down = awaitFirstDown(requireUnconsumed = false)
                        held = true
                        val start = currentPark
                        var delta = Offset.Zero
                        try {
                            while (true) {
                                val change = awaitPointerEvent().changes.firstOrNull { it.id == down.id } ?: break
                                if (change.isConsumed) break
                                if (!change.pressed) {
                                    val end = drag ?: break
                                    val side = when {
                                        !special && maxY - end.y < minOf(end.x, maxX - end.x) -> Dock.Bottom
                                        end.x < maxX / 2 -> Dock.Left
                                        else -> Dock.Right
                                    }
                                    val f = if (side == Dock.Bottom) end.x / maxOf(1f, maxX)
                                        else end.y / maxOf(1f, maxY)
                                    if (special) {
                                        temporary = side
                                        temporaryFraction = f
                                    } else {
                                        dock = side
                                        fraction = f
                                    }
                                    change.consume()
                                    break
                                }
                                delta += change.positionChange()
                                if (drag != null || delta.getDistance() > 6.dp.toPx()) {
                                    change.consume()
                                    drag = Offset(
                                        (start.x + delta.x).coerceIn(0f, maxX),
                                        (start.y + delta.y).coerceIn(0f, maxY),
                                    )
                                }
                            }
                        } finally {
                            held = false
                            drag = null
                        }
                    }
                }.clickable(remember { MutableInteractionSource() }, null, role = Role.Button, onClick = onOpen),
            contentAlignment = when (edge) {
                Dock.Left -> Alignment.CenterStart
                Dock.Right -> Alignment.CenterEnd
                Dock.Bottom -> Alignment.BottomCenter
            },
        ) {
            Box(
                Modifier.size(if (bottom) 44.dp else thickness, if (bottom) thickness else 44.dp)
                    .shadow(5.dp, shape).background(AuroraColors.FloatingControlSurface).border(1.dp, AuroraColors.Line, shape),
                contentAlignment = Alignment.Center,
            ) {
                if (compact) {
                    Box(Modifier.size(if (bottom) 15.dp else 3.dp, if (bottom) 3.dp else 15.dp)
                        .background(AuroraColors.Muted, RoundedCornerShape(2.dp)))
                } else AuroraIcon(AuroraIconKind.Sliders, AuroraColors.Ink, size = 18.dp)
            }
        }
    }
}

@Composable
internal fun StreamDrawer(
    page: StreamPage?,
    onBack: () -> Unit,
    onClose: () -> Unit,
    content: @Composable ColumnScope.(StreamPage) -> Unit,
) {
    var last by remember { mutableStateOf(StreamPage.Home) }
    SideEffect { if (page != null) last = page }
    val current = page ?: last
    val close by rememberUpdatedState(onClose)
    val backdrop by animateColorAsState(
        if (page != null) AuroraColors.DrawerScrim else AuroraColors.Clear, tween(200), label = "scrim",
    )
    BoxWithConstraints(Modifier.fillMaxSize(), contentAlignment = Alignment.CenterEnd) {
        if (page != null || backdrop.alpha > 0f) {
            Box(Modifier.fillMaxSize().background(backdrop).clickable(
                remember { MutableInteractionSource() }, null, onClickLabel = "收起控制中心", onClick = onClose,
            ))
        }
        val wide = current == StreamPage.Wallpaper
        val width by animateDpAsState(
            if (wide) minOf(540.dp, maxWidth * .92f) else minOf(308.dp, maxWidth * .74f),
            tween(180), label = "drawerWidth",
        )
        val short = maxHeight < 395.dp
        AnimatedVisibility(
            visible = page != null,
            enter = slideInHorizontally(tween(220)) { it },
            exit = slideOutHorizontally(tween(220)) { it },
        ) {
            val focus = remember { FocusRequester() }
            LaunchedEffect(current) { focus.requestFocus() }
            var translation by remember { mutableFloatStateOf(0f) }
            LaunchedEffect(page) { if (page != null) translation = 0f }
            var start by remember { mutableLongStateOf(0L) }
            Column(
                Modifier.width(width).fillMaxHeight().offset { IntOffset(translation.roundToInt(), 0) }
                    .shadow(12.dp).background(AuroraColors.White)
                    .semantics { paneTitle = current.title }
                    .onPreviewKeyEvent {
                        if (it.key != Key.Escape) false else {
                            if (it.type == KeyEventType.KeyUp) onBack()
                            true
                        }
                    }.focusRequester(focus).focusable()
                    .pointerInput(current) {
                        detectHorizontalDragGestures(
                            onDragStart = { start = android.os.SystemClock.uptimeMillis() },
                            onHorizontalDrag = { _, dx -> translation = maxOf(0f, translation + dx) },
                            onDragCancel = { translation = 0f },
                            onDragEnd = {
                                val ms = (android.os.SystemClock.uptimeMillis() - start).coerceAtLeast(1)
                                val dx = translation / density
                                if (dx >= 76 || (dx >= 32 && dx / ms >= .45f)) close() else translation = 0f
                            },
                        )
                    }
                    // Transient status bars overlay the video without pushing the menu down.
                    .windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Bottom + WindowInsetsSides.End))
                    .windowInsetsPadding(WindowInsets.displayCutout.only(WindowInsetsSides.Top)),
            ) {
                if (current != StreamPage.Home) {
                    Box(Modifier.fillMaxWidth().height(44.dp), contentAlignment = Alignment.Center) {
                        Box(Modifier.align(Alignment.CenterStart).size(44.dp)
                            .semantics { contentDescription = "返回上一级" }
                            .clickable(role = Role.Button, onClick = onBack), contentAlignment = Alignment.Center) {
                            AuroraIcon(AuroraIconKind.ChevronLeft, AuroraColors.Muted, size = 16.dp)
                        }
                        Text(current.title, fontSize = 16.sp, fontWeight = FontWeight.SemiBold, color = AuroraColors.Ink)
                    }
                    HorizontalDivider(color = AuroraColors.Line)
                }
                key(current) {
                    if (current == StreamPage.Home || wide) {
                        content(current)
                    } else {
                        Column(
                            Modifier.fillMaxWidth().weight(1f).verticalScroll(rememberScrollState())
                                .padding(horizontal = 15.dp, vertical = if (short) 8.dp else 10.dp),
                            verticalArrangement = Arrangement.spacedBy(if (short) 9.dp else 14.dp),
                        ) { content(current) }
                    }
                }
            }
        }
    }
}
