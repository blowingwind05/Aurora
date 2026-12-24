// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.components

import androidx.compose.animation.core.LinearOutSlowInEasing
import androidx.compose.animation.core.animate
import androidx.compose.animation.core.tween
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.paneTitle
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.compose.ui.window.DialogWindowProvider
import androidx.compose.ui.window.SecureFlagPolicy
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch
import kotlin.math.abs
import kotlin.math.roundToInt

@Composable
fun AuroraModalSheet(
    title: String,
    onDismiss: () -> Unit,
    onBack: (() -> Unit)? = null,
    message: String? = null,
    secureContent: Boolean = false,
    passwordLayout: Boolean = false,
    scrollContent: Boolean = true,
    content: @Composable ColumnScope.() -> Unit,
) {
    // A separate dialog window isolates accessibility and keyboard focus from the page.
    Dialog(
        onDismissRequest = onBack ?: onDismiss,
        properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false,
            securePolicy = if (secureContent) SecureFlagPolicy.SecureOn else SecureFlagPolicy.Inherit),
    ) {
        val window = (LocalView.current.parent as? DialogWindowProvider)?.window
        SideEffect { window?.setDimAmount(0f) }
        val close by rememberUpdatedState(onDismiss)
        Box(
            Modifier.fillMaxSize().background(AuroraColors.SheetBackdrop)
                .onPreviewKeyEvent {
                    if (it.key != Key.Escape) return@onPreviewKeyEvent false
                    if (it.type == KeyEventType.KeyUp) close()
                    true
                },
        ) {
            Box(Modifier.matchParentSize().pointerInput(Unit) { detectTapGestures { close() } })
            BoxWithConstraints(
                Modifier.fillMaxSize().safeDrawingPadding().imePadding().padding(horizontal = 16.dp),
                contentAlignment = Alignment.Center,
            ) {
                val heightPx = constraints.maxHeight.toFloat()
                key(title, onBack != null) {
                    val scroll = rememberScrollState()
                    var offset by remember { mutableFloatStateOf(0f) }
                    var settling by remember { mutableStateOf<Job?>(null) }
                    val scope = rememberCoroutineScope()
                    val drag = Modifier.pointerInput(heightPx) {
                        awaitEachGesture {
                            val start = awaitFirstDown(requireUnconsumed = false, pass = PointerEventPass.Initial)
                            val initial = offset
                            var delta = Offset.Zero
                            var dragging = false
                            var dismiss = false
                            while (true) {
                                val event = awaitPointerEvent(PointerEventPass.Initial)
                                val point = event.changes.singleOrNull() ?: break
                                if (point.id != start.id || point.isConsumed) break
                                // Both positions are in the current, moving surface coordinate space.
                                delta += point.position - point.previousPosition
                                if (!point.pressed) {
                                    if (dragging) {
                                        point.consume()
                                        val elapsed = (point.uptimeMillis - start.uptimeMillis).coerceAtLeast(1)
                                        dismiss = offset >= 84.dp.toPx() ||
                                            (offset >= 36.dp.toPx() && offset / elapsed >= 0.55.dp.toPx())
                                    }
                                    break
                                }
                                if (!dragging) {
                                    if (delta.getDistance() < 8.dp.toPx()) continue
                                    if (delta.y <= abs(delta.x)) break
                                    settling?.cancel()
                                    dragging = true
                                }
                                point.consume()
                                offset = (initial + delta.y).coerceAtLeast(0f)
                            }
                            if (dragging) {
                                settling = scope.launch {
                                    animate(
                                        initialValue = offset,
                                        targetValue = if (dismiss) heightPx else 0f,
                                        animationSpec = tween(180, easing = LinearOutSlowInEasing),
                                    ) { value, _ -> offset = value }
                                    if (dismiss) close()
                                }
                            }
                        }
                    }
                    Surface(
                        Modifier.widthIn(max = 360.dp).fillMaxWidth()
                            .heightIn(max = if (passwordLayout) maxHeight else minOf(645.dp, maxHeight * 0.8f))
                            .offset { IntOffset(0, offset.roundToInt()) }
                            .semantics { paneTitle = title },
                        shape = RoundedCornerShape(13.dp),
                        color = AuroraColors.White,
                        border = BorderStroke(1.dp, AuroraColors.Line),
                        shadowElevation = 14.dp,
                    ) {
                        if (passwordLayout) {
                            // Scroll the header too when the IME leaves very little height.
                            Column(Modifier.fillMaxWidth().verticalScroll(scroll)) {
                                Row(
                                    Modifier.fillMaxWidth().then(if (scroll.value == 0) drag else Modifier)
                                        .padding(start = 20.dp, end = 3.25.dp, top = 10.dp),
                                    verticalAlignment = Alignment.CenterVertically,
                                ) {
                                    Text(
                                        title, Modifier.weight(1f).semantics { heading() },
                                        color = AuroraColors.Ink, fontSize = 18.sp, lineHeight = 24.sp,
                                        fontWeight = FontWeight.SemiBold,
                                    )
                                    // 44dp target, 18dp icon. Visible inset = 3.25 + 22 - 18 * 7/24.
                                    AuroraIconButton(AuroraIconKind.Close, "关闭菜单", onDismiss)
                                }
                                Column(
                                    Modifier.fillMaxWidth().padding(horizontal = 20.dp).padding(bottom = 18.dp),
                                    content = content,
                                )
                            }
                        } else Column {
                            Box(Modifier.fillMaxWidth().heightIn(min = 52.dp).then(drag)) {
                                Box(
                                    Modifier.align(Alignment.TopCenter).padding(top = 5.dp).size(29.dp, 3.dp)
                                        .background(AuroraColors.SheetHandle, RoundedCornerShape(2.dp)),
                                )
                                if (onBack != null) {
                                    AuroraIconButton(AuroraIconKind.ChevronLeft, "返回设备工具", onBack,
                                        Modifier.align(Alignment.CenterStart).padding(start = 4.dp))
                                }
                                Text(
                                    title, Modifier.align(Alignment.CenterStart).fillMaxWidth()
                                        .padding(start = if (onBack == null) 16.dp else 48.dp, end = 48.dp, top = 14.dp, bottom = 8.dp)
                                        .semantics { heading() },
                                    color = AuroraColors.Ink, fontSize = 17.sp, lineHeight = 24.sp,
                                    fontWeight = FontWeight.SemiBold,
                                    textAlign = if (onBack == null) TextAlign.Start else TextAlign.Center,
                                )
                                AuroraIconButton(AuroraIconKind.Close, "关闭菜单", onDismiss,
                                    Modifier.align(Alignment.CenterEnd).padding(end = 4.dp))
                            }
                            Column(
                                Modifier.fillMaxWidth().weight(1f, fill = false)
                                    .then(if (scrollContent) Modifier.then(if (scroll.value == 0) drag else Modifier)
                                        .verticalScroll(scroll) else Modifier)
                                    .padding(start = 8.dp, end = 8.dp, bottom = 10.dp),
                                content = content,
                            )
                        }
                    }
                }
                if (!message.isNullOrBlank()) {
                    AuroraToastPill(message, Modifier.align(Alignment.BottomCenter).padding(bottom = 12.dp))
                }
            }
        }
    }
}
