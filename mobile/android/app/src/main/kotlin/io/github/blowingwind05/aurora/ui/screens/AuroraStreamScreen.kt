// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import android.app.Activity
import android.content.pm.ActivityInfo
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTransformGestures
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.ExperimentalComposeUiApi
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.pointerInteropFilter
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.media.AuroraStreamEngine
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.ExtendedKeySpec
import io.github.blowingwind05.aurora.model.ExtendedKeyboardLayout
import io.github.blowingwind05.aurora.model.HostResolutionMode
import io.github.blowingwind05.aurora.model.PowerActionKind
import io.github.blowingwind05.aurora.model.PrivacyProtectionMode
import io.github.blowingwind05.aurora.model.RemoteDisplay
import io.github.blowingwind05.aurora.model.TouchInputMode
import io.github.blowingwind05.aurora.model.VideoCodecOption
import io.github.blowingwind05.aurora.model.VkControlSpec
import io.github.blowingwind05.aurora.model.VkPlanPreset
import io.github.blowingwind05.aurora.ui.components.AuroraSwitch
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.roundToInt

private enum class FloatingSubPage(val title: String) {
    Home(""),
    Display("显示设置"),
    QualityAudio("画质与声音"),
    Input("操作方式"),
    Clipboard("剪贴板与文字"),
    HostActions("电脑操作"),
}

/**
 * Restrained, UU-Remote-Inspired Stream Screen:
 * - Default state: 100% pure remote video + ONE translucent half-hidden edge-peeking ball (`半遮掩半透明贴边悬浮球`)
 * - Zero floating bottom bars or telemetry banners by default
 * - Tapping the edge ball opens a compact floating panel with 2-level navigation (`二级菜单`)
 * - All display/resolution/FPS/bitrate/codec/audio/input settings are per-host and dynamically adapted to host capabilities
 */
@OptIn(ExperimentalComposeUiApi::class)
@Composable
fun AuroraStreamScreen(
    state: AuroraUiState,
    session: ActiveStreamSession,
    streamEngine: AuroraStreamEngine,
    onSelectDisplay: (RemoteDisplay) -> Unit,
    onUpdateHostVideo: (HostResolutionMode?, Int?, VideoCodecOption?, Boolean?, Boolean?, Boolean?) -> Unit,
    onUpdateHostBitrate: (Int) -> Unit,
    onUpdateHostInputMode: (TouchInputMode) -> Unit,
    onUpdateHostPhoneAudio: (Boolean) -> Unit,
    onUpdateHostCornerStats: (Boolean) -> Unit,
    onSelectVkPreset: (VkPlanPreset) -> Unit,
    onToggleVkEditMode: () -> Unit,
    onMoveVkControl: (String, Float, Float) -> Unit,
    onVkWheelVector: (Float, Float) -> Unit,
    onToggleExtendedKeyboard: () -> Unit,
    onSwitchKeyboardLayout: (String) -> Unit,
    onKeyTap: (Int, Int, Boolean) -> Unit,
    onToggleStickyModifier: (Int) -> Unit,
    onSendCtrlAltDel: () -> Unit,
    onSetPrivacyMode: (PrivacyProtectionMode) -> Unit,
    onRequestPower: (PowerActionKind) -> Unit,
    onPullClipboard: () -> Unit,
    onPushClipboard: () -> Unit,
    onSendText: (String) -> Unit,
    onTouchpadMove: (Float, Float, Float, Float) -> Unit,
    onTouchpadClick: (Boolean) -> Unit,
    onTouchpadScroll: (Float) -> Unit,
    onViewportTransform: (Float, Float, Float) -> Unit,
    onDisconnect: () -> Unit,
) {
    val context = LocalContext.current
    DisposableEffect(Unit) {
        val activity = context as? Activity
        val prevOrientation = activity?.requestedOrientation ?: ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
        activity?.requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
        onDispose {
            activity?.requestedOrientation = prevOrientation
        }
    }

    val decoderStats by streamEngine.stats.collectAsState()
    val safePadding = WindowInsets.safeDrawing.asPaddingValues()
    val density = LocalDensity.current
    val hostProfile = session.hostProfile
    val inputMode = hostProfile.inputMode

    // Edge-peeking floating ball state: docked half-offscreen on left or right edge
    var menuOpen by rememberSaveable { mutableStateOf(false) }
    var subPage by remember { mutableStateOf(FloatingSubPage.Home) }
    var dockedRight by rememberSaveable { mutableStateOf(false) }
    var ballYFraction by rememberSaveable { mutableFloatStateOf(0.22f) }
    var isDraggingBall by remember { mutableStateOf(false) }
    var dragOffsetPx by remember { mutableStateOf(Offset.Zero) }

    BoxWithConstraints(
        contentAlignment = Alignment.Center,
        modifier = Modifier
            .fillMaxSize()
            .background(Color(0xFF090C12)),
    ) {
        val stageWidthPx = with(density) { maxWidth.toPx() }
        val stageHeightPx = with(density) { maxHeight.toPx() }
        val stageWidthDp = maxWidth.value
        val remoteW = session.metrics.width.coerceAtLeast(1)
        val remoteH = session.metrics.height.coerceAtLeast(1)
        val remoteAspect = (remoteW.toFloat() / remoteH.toFloat()).coerceIn(0.5f, 3.6f)

        val viewport = remember(
            stageWidthPx, stageHeightPx,
            remoteW, remoteH,
            session.zoomScale, session.panX, session.panY,
        ) {
            AuroraNative.computeViewport(
                stageW = stageWidthPx,
                stageH = stageHeightPx,
                remoteW = remoteW,
                remoteH = remoteH,
                zoomScale = session.zoomScale,
                panX = session.panX,
                panY = session.panY,
            )
        }

        // Stage pointer & gesture layer
        val stageGestureModifier = when {
            session.watchOnly -> Modifier.pointerInput("watchZoom") {
                detectTransformGestures { _, pan, zoom, _ ->
                    if (zoom != 1f || session.zoomScale > 1.01f) {
                        onViewportTransform(zoom, pan.x, pan.y)
                    }
                }
            }

            inputMode == TouchInputMode.DirectTouch -> {
                Modifier.pointerInteropFilter { ev ->
                    if (viewport.width <= 0f || viewport.height <= 0f) return@pointerInteropFilter false
                    val actionMasked = ev.actionMasked
                    val actionIdx = ev.actionIndex

                    fun dispatchPointer(idx: Int, touchType: Int) {
                        val x = ev.getX(idx)
                        val y = ev.getY(idx)
                        val normX = ((x - viewport.x) / viewport.width).coerceIn(0f, 1f)
                        val normY = ((y - viewport.y) / viewport.height).coerceIn(0f, 1f)
                        val pressure = ev.getPressure(idx).coerceIn(0.05f, 1f)
                        val tool = ev.getToolType(idx)

                        if (tool == MotionEvent.TOOL_TYPE_STYLUS || tool == MotionEvent.TOOL_TYPE_ERASER) {
                            val tiltRad = ev.getAxisValue(MotionEvent.AXIS_TILT, idx)
                            val tiltDeg = Math.toDegrees(tiltRad.toDouble()).roundToInt().coerceIn(0, 90)
                            val penTool = if (tool == MotionEvent.TOOL_TYPE_ERASER) {
                                AuroraNative.PEN_TOOL_ERASER
                            } else {
                                AuroraNative.PEN_TOOL_PEN
                            }
                            val buttons = if ((ev.buttonState and MotionEvent.BUTTON_STYLUS_PRIMARY) != 0) 1 else 0
                            streamEngine.sendStylusPen(touchType, penTool, buttons, normX, normY, pressure, tiltDeg)
                        } else {
                            streamEngine.sendNativeTouch(
                                eventType = touchType,
                                pointerId = ev.getPointerId(idx),
                                normX = normX,
                                normY = normY,
                                pressure = pressure,
                            )
                        }
                    }

                    when (actionMasked) {
                        MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN ->
                            dispatchPointer(actionIdx, AuroraNative.TOUCH_EVENT_DOWN)
                        MotionEvent.ACTION_MOVE -> {
                            for (i in 0 until ev.pointerCount) dispatchPointer(i, AuroraNative.TOUCH_EVENT_MOVE)
                        }
                        MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP ->
                            dispatchPointer(actionIdx, AuroraNative.TOUCH_EVENT_UP)
                        MotionEvent.ACTION_HOVER_MOVE ->
                            dispatchPointer(actionIdx, AuroraNative.TOUCH_EVENT_HOVER)
                        MotionEvent.ACTION_HOVER_EXIT ->
                            dispatchPointer(actionIdx, AuroraNative.TOUCH_EVENT_HOVER_LEAVE)
                        MotionEvent.ACTION_CANCEL ->
                            streamEngine.sendNativeTouch(AuroraNative.TOUCH_EVENT_CANCEL_ALL, 0, 0f, 0f)
                    }
                    true
                }
            }

            else -> {
                // Natural laptop-style trackpad:
                // 1-finger tap = left click, 2-finger tap = right click, 1-finger drag = move, 2-finger drag = scroll
                Modifier.pointerInput(session.device.id, inputMode) {
                    val slopPx = viewConfiguration.touchSlop
                    awaitEachGesture {
                        val down = awaitFirstDown(requireUnconsumed = false)
                        val downTime = System.currentTimeMillis()
                        var lastPos = down.position
                        var lastTime = downTime
                        var maxPointers = 1
                        var totalMoved = 0f

                        do {
                            val event = awaitPointerEvent()
                            val active = event.changes.filter { it.pressed }
                            if (active.size > maxPointers) maxPointers = active.size
                            val now = System.currentTimeMillis()
                            val dt = (now - lastTime).coerceAtLeast(1L).toFloat()
                            lastTime = now

                            if (active.size == 1 && maxPointers == 1) {
                                val cur = active[0].position
                                val stepDist = hypot(cur.x - lastPos.x, cur.y - lastPos.y)
                                totalMoved += stepDist
                                val dxDp = (cur.x - lastPos.x) / density.density
                                val dyDp = (cur.y - lastPos.y) / density.density
                                lastPos = cur
                                if (totalMoved > slopPx * 0.4f && (dxDp != 0f || dyDp != 0f)) {
                                    onTouchpadMove(dxDp, dyDp, dt, stageWidthDp)
                                }
                            } else if (active.size >= 2) {
                                val avgY = active.map { it.position.y }.average().toFloat()
                                val dyPx = avgY - lastPos.y
                                totalMoved += abs(dyPx)
                                val dyDp = dyPx / density.density
                                lastPos = Offset(lastPos.x, avgY)
                                if (totalMoved > slopPx && abs(dyDp) > 0.25f) {
                                    onTouchpadScroll(dyDp)
                                }
                            }
                        } while (event.changes.any { it.pressed })

                        val elapsed = System.currentTimeMillis() - downTime
                        if (totalMoved < slopPx * 1.3f && elapsed < 320L && inputMode == TouchInputMode.Touchpad) {
                            if (maxPointers >= 2) {
                                onTouchpadClick(true) // 2-finger tap = Right Click!
                            } else {
                                onTouchpadClick(false) // 1-finger tap = Left Click!
                            }
                        }
                    }
                }
            }
        }

        // 1. Hardware Zero-Copy Video Stage
        Box(
            contentAlignment = Alignment.Center,
            modifier = Modifier
                .fillMaxSize()
                .then(stageGestureModifier),
        ) {
            Box(
                modifier = Modifier
                    .aspectRatio(remoteAspect, matchHeightConstraintsFirst = true)
                    .graphicsLayer {
                        scaleX = session.zoomScale
                        scaleY = session.zoomScale
                        translationX = session.panX
                        translationY = session.panY
                    },
            ) {
                AndroidView(
                    factory = { ctx ->
                        SurfaceView(ctx).apply {
                            holder.addCallback(object : SurfaceHolder.Callback {
                                override fun surfaceCreated(h: SurfaceHolder) {
                                    streamEngine.attachVideoSurface(
                                        surface = h.surface,
                                        width = remoteW,
                                        height = remoteH,
                                        fps = session.metrics.fps,
                                    )
                                }
                                override fun surfaceChanged(h: SurfaceHolder, format: Int, w: Int, ht: Int) = Unit
                                override fun surfaceDestroyed(h: SurfaceHolder) {
                                    streamEngine.releaseVideoDecoder()
                                }
                            })
                        }
                    },
                    modifier = Modifier
                        .fillMaxSize()
                        .alpha(if (decoderStats.decodedFrames > 0L) 1f else 0f),
                )

                // Local trackpad cursor (only when live frames are rendering & in Touchpad mode)
                if (decoderStats.decodedFrames > 0L && inputMode == TouchInputMode.Touchpad && !session.watchOnly) {
                    Canvas(modifier = Modifier.fillMaxSize()) {
                        val cx = (session.cursor.normalizedX * size.width).coerceIn(0f, size.width)
                        val cy = (session.cursor.normalizedY * size.height).coerceIn(0f, size.height)
                        val pointerPath = Path().apply {
                            moveTo(cx, cy)
                            lineTo(cx, cy + 16.dp.toPx())
                            lineTo(cx + 4.5.dp.toPx(), cy + 12.5.dp.toPx())
                            lineTo(cx + 10.5.dp.toPx(), cy + 12.5.dp.toPx())
                            close()
                        }
                        drawPath(pointerPath, color = Color.White)
                        drawPath(pointerPath, color = Color(0xFF0F172A), style = Stroke(width = 1.4.dp.toPx()))
                    }
                }
            }

            // Honest, restrained connection progress overlay until the first real video frame arrives
            if (decoderStats.decodedFrames == 0L) {
                Column(
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(12.dp),
                    modifier = Modifier.padding(24.dp),
                ) {
                    if (session.connectionError == null) {
                        CircularProgressIndicator(
                            color = Color.White.copy(alpha = 0.85f),
                            strokeWidth = 2.2.dp,
                            modifier = Modifier.size(28.dp),
                        )
                    }
                    Text(
                        text = session.connectionError ?: "正在连接「${session.device.name}」",
                        color = Color.White.copy(alpha = 0.92f),
                        fontSize = 14.sp,
                        fontWeight = FontWeight.Medium,
                    )
                    if (session.connectionError == null) {
                        Text(
                            text = decoderStats.stageText,
                            color = Color.White.copy(alpha = 0.52f),
                            fontSize = 12.sp,
                        )
                    }
                    Box(
                        modifier = Modifier
                            .padding(top = 4.dp)
                            .clip(RoundedCornerShape(8.dp))
                            .background(Color.White.copy(alpha = 0.10f))
                            .clickable(role = Role.Button, onClick = onDisconnect)
                            .padding(horizontal = 16.dp, vertical = 7.dp),
                    ) {
                        Text(text = "取消连接", color = Color.White.copy(alpha = 0.82f), fontSize = 12.sp)
                    }
                }
            }
        }

        // 2. Optional Corner Stats (OFF by default; only tiny unobtrusive corner text if enabled for this host)
        if (hostProfile.showCornerStats && decoderStats.decodedFrames > 0L) {
            Text(
                text = "${decoderStats.rttMs}ms · ${session.metrics.fps}fps · ${decoderStats.codecFamily} · 解码 ${"%.1f".format(decoderStats.lastDecodeMs)}ms",
                color = Color.White.copy(alpha = 0.58f),
                fontSize = 10.sp,
                fontFamily = FontFamily.Monospace,
                modifier = Modifier
                    .align(Alignment.TopStart)
                    .padding(
                        start = safePadding.calculateLeftPadding(androidx.compose.ui.unit.LayoutDirection.Ltr) + 10.dp,
                        top = safePadding.calculateTopPadding() + 6.dp,
                    )
                    .clip(RoundedCornerShape(4.dp))
                    .background(Color.Black.copy(alpha = 0.32f))
                    .padding(horizontal = 6.dp, vertical = 2.dp),
            )
        }

        // 3. Mode-Specific Gaming / Gamepad Overlays (ONLY shown when user explicitly switches input mode!)
        if (!session.watchOnly && inputMode == TouchInputMode.GamingVkPlan) {
            val activePreset = state.activeVkPresetFor(hostProfile)
            VkPlanGamingOverlay(
                controls = activePreset.controls,
                editing = session.editingVkLayout,
                opacity = session.vkOpacity,
                activeWheelMask = session.activeWheelMask,
                onMoveControl = onMoveVkControl,
                onExitEditMode = onToggleVkEditMode,
                onWheelVector = onVkWheelVector,
                onKeyTap = onKeyTap,
                onMouseButton = { btn, down -> streamEngine.sendMouseButton(btn, down) },
                onScrollStep = { units -> streamEngine.sendHighResScroll(units) },
            )
        } else if (!session.watchOnly && inputMode == TouchInputMode.VirtualGamepad) {
            VirtualGamepadOverlay(
                onSendGamepadState = streamEngine::sendGamepadState,
            )
        }

        // 4. Optional Soft Keyboard Dock (HIDDEN by default; only appears when tapped in floating menu)
        AnimatedVisibility(
            visible = session.extendedKeyboardVisible && !session.watchOnly,
            enter = fadeIn(),
            exit = fadeOut(),
            modifier = Modifier.align(Alignment.BottomCenter),
        ) {
            val activeKbd = state.keyboardLayouts[session.activeKeyboardKey]
                ?: state.keyboardLayouts.values.firstOrNull()
            if (activeKbd != null) {
                CompactStreamKeyboardDock(
                    layouts = state.keyboardLayouts,
                    activeKey = session.activeKeyboardKey,
                    activeLayout = activeKbd,
                    stickyModifiers = session.stickyModifiers,
                    onSelectLayout = onSwitchKeyboardLayout,
                    onToggleModifier = onToggleStickyModifier,
                    onKeyTap = onKeyTap,
                    onSendText = onSendText,
                    onCollapse = onToggleExtendedKeyboard,
                )
            }
        }

        // 5. UU-Remote Style Edge-Peeking Translucent Floating Ball (`半遮掩半透明贴边悬浮球`)
        if (!menuOpen) {
            val ballSizeDp = 38.dp
            val ballSizePx = with(density) { ballSizeDp.toPx() }
            val peekHidePx = with(density) { 16.dp.toPx() } // Half-tucked into the screen edge!
            val baseX = if (dockedRight) {
                stageWidthPx - ballSizePx + peekHidePx
            } else {
                -peekHidePx
            }
            val baseY = (ballYFraction * (stageHeightPx - ballSizePx)).coerceIn(
                with(density) { 24.dp.toPx() },
                (stageHeightPx - ballSizePx - with(density) { 24.dp.toPx() }).coerceAtLeast(24f),
            )
            val renderX = if (isDraggingBall) (baseX + dragOffsetPx.x).coerceIn(0f, stageWidthPx - ballSizePx) else baseX
            val renderY = if (isDraggingBall) (baseY + dragOffsetPx.y).coerceIn(0f, stageHeightPx - ballSizePx) else baseY

            Box(
                contentAlignment = if (dockedRight && !isDraggingBall) Alignment.CenterStart else Alignment.CenterEnd,
                modifier = Modifier
                    .align(Alignment.TopStart)
                    .offset { IntOffset(renderX.roundToInt(), renderY.roundToInt()) }
                    .size(ballSizeDp)
                    .clip(CircleShape)
                    .background(Color(0xFF141B26).copy(alpha = if (isDraggingBall) 0.82f else 0.38f))
                    .border(
                        width = 0.8.dp,
                        color = Color.White.copy(alpha = if (isDraggingBall) 0.45f else 0.22f),
                        shape = CircleShape,
                    )
                    .pointerInput(dockedRight) {
                        detectDragGestures(
                            onDragStart = {
                                isDraggingBall = true
                                dragOffsetPx = Offset.Zero
                            },
                            onDrag = { change, dragAmount ->
                                change.consume()
                                dragOffsetPx += dragAmount
                            },
                            onDragEnd = {
                                val finalCenterX = (baseX + dragOffsetPx.x) + ballSizePx * 0.5f
                                val finalY = (baseY + dragOffsetPx.y).coerceIn(0f, (stageHeightPx - ballSizePx).coerceAtLeast(1f))
                                dockedRight = finalCenterX > stageWidthPx * 0.5f
                                ballYFraction = (finalY / (stageHeightPx - ballSizePx).coerceAtLeast(1f)).coerceIn(0.06f, 0.92f)
                                isDraggingBall = false
                                dragOffsetPx = Offset.Zero
                            },
                            onDragCancel = {
                                isDraggingBall = false
                                dragOffsetPx = Offset.Zero
                            },
                        )
                    }
                    .clickable(role = Role.Button) {
                        subPage = FloatingSubPage.Home
                        menuOpen = true
                    }
                    .padding(horizontal = 7.dp),
            ) {
                // Minimalist peeking chevron/grip mark inside the visible half of the ball
                Canvas(modifier = Modifier.size(11.dp)) {
                    val strokeW = 1.6.dp.toPx()
                    val path = Path().apply {
                        if (dockedRight && !isDraggingBall) {
                            moveTo(size.width * 0.72f, size.height * 0.22f)
                            lineTo(size.width * 0.32f, size.height * 0.50f)
                            lineTo(size.width * 0.72f, size.height * 0.78f)
                        } else {
                            moveTo(size.width * 0.28f, size.height * 0.22f)
                            lineTo(size.width * 0.68f, size.height * 0.50f)
                            lineTo(size.width * 0.28f, size.height * 0.78f)
                        }
                    }
                    drawPath(
                        path = path,
                        color = Color.White.copy(alpha = 0.80f),
                        style = Stroke(width = strokeW, cap = StrokeCap.Round),
                    )
                }
            }
        }

        // 6. Expanded Two-Level Floating Menu (`点开悬浮球才展开的一级面板与二级主机专属菜单`)
        if (menuOpen) {
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .background(Color.Black.copy(alpha = 0.28f))
                    .clickable(
                        interactionSource = remember { MutableInteractionSource() },
                        indication = null,
                    ) {
                        menuOpen = false
                    },
            ) {
                val panelAlignment = if (dockedRight) Alignment.CenterEnd else Alignment.CenterStart
                Box(
                    modifier = Modifier
                        .align(panelAlignment)
                        .padding(
                            start = if (!dockedRight) 20.dp else 0.dp,
                            end = if (dockedRight) 20.dp else 0.dp,
                            top = 16.dp,
                            bottom = 16.dp,
                        )
                        .width(324.dp)
                        .clip(RoundedCornerShape(16.dp))
                        .background(Color(0xF2151C28))
                        .border(1.dp, Color.White.copy(alpha = 0.12f), RoundedCornerShape(16.dp))
                        .clickable(
                            interactionSource = remember { MutableInteractionSource() },
                            indication = null,
                            onClick = {},
                        )
                        .padding(14.dp),
                ) {
                    FloatingTwoLevelMenuContent(
                        state = state,
                        session = session,
                        liveRttMs = decoderStats.rttMs,
                        subPage = subPage,
                        onNavigateSubPage = { subPage = it },
                        onCloseMenu = { menuOpen = false },
                        onSelectDisplay = {
                            onSelectDisplay(it)
                            menuOpen = false
                        },
                        onUpdateHostVideo = onUpdateHostVideo,
                        onUpdateHostBitrate = onUpdateHostBitrate,
                        onUpdateHostInputMode = {
                            onUpdateHostInputMode(it)
                        },
                        onUpdateHostPhoneAudio = onUpdateHostPhoneAudio,
                        onUpdateHostCornerStats = onUpdateHostCornerStats,
                        onSelectVkPreset = onSelectVkPreset,
                        onEnterVkEdit = {
                            menuOpen = false
                            onToggleVkEditMode()
                        },
                        onOpenSoftKeyboard = {
                            menuOpen = false
                            if (!session.extendedKeyboardVisible) onToggleExtendedKeyboard()
                        },
                        onSendCtrlAltDel = {
                            menuOpen = false
                            onSendCtrlAltDel()
                        },
                        onSendWinD = {
                            menuOpen = false
                            streamEngine.sendKeyCombo(68 /* D */, 8 /* Win */)
                        },
                        onSendWinTab = {
                            menuOpen = false
                            streamEngine.sendKeyCombo(9 /* Tab */, 8 /* Win */)
                        },
                        onLockHost = {
                            menuOpen = false
                            onRequestPower(PowerActionKind.Lock)
                        },
                        onSetPrivacy = onSetPrivacyMode,
                        onPullClipboard = onPullClipboard,
                        onPushClipboard = onPushClipboard,
                        onSendText = {
                            onSendText(it)
                            menuOpen = false
                        },
                        onDisconnect = {
                            menuOpen = false
                            onDisconnect()
                        },
                    )
                }
            }
        }
    }
}

@Composable
private fun FloatingTwoLevelMenuContent(
    state: AuroraUiState,
    session: ActiveStreamSession,
    liveRttMs: Int,
    subPage: FloatingSubPage,
    onNavigateSubPage: (FloatingSubPage) -> Unit,
    onCloseMenu: () -> Unit,
    onSelectDisplay: (RemoteDisplay) -> Unit,
    onUpdateHostVideo: (HostResolutionMode?, Int?, VideoCodecOption?, Boolean?, Boolean?, Boolean?) -> Unit,
    onUpdateHostBitrate: (Int) -> Unit,
    onUpdateHostInputMode: (TouchInputMode) -> Unit,
    onUpdateHostPhoneAudio: (Boolean) -> Unit,
    onUpdateHostCornerStats: (Boolean) -> Unit,
    onSelectVkPreset: (VkPlanPreset) -> Unit,
    onEnterVkEdit: () -> Unit,
    onOpenSoftKeyboard: () -> Unit,
    onSendCtrlAltDel: () -> Unit,
    onSendWinD: () -> Unit,
    onSendWinTab: () -> Unit,
    onLockHost: () -> Unit,
    onSetPrivacy: (PrivacyProtectionMode) -> Unit,
    onPullClipboard: () -> Unit,
    onPushClipboard: () -> Unit,
    onSendText: (String) -> Unit,
    onDisconnect: () -> Unit,
) {
    val profile = session.hostProfile
    val device = session.device

    Column(
        modifier = Modifier
            .fillMaxWidth()
            .verticalScroll(rememberScrollState()),
    ) {
        if (subPage == FloatingSubPage.Home) {
            // Level 1 Header: Host Name + Live RTT + Restrained Disconnect
            Row(
                verticalAlignment = Alignment.CenterVertically,
                modifier = Modifier.fillMaxWidth(),
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = device.name,
                        color = Color.White,
                        fontSize = 15.sp,
                        fontWeight = FontWeight.SemiBold,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                    Text(
                        text = "${liveRttMs}ms · ${session.metrics.width}×${session.metrics.height} · ${profile.fps}Hz",
                        color = Color.White.copy(alpha = 0.55f),
                        fontSize = 11.sp,
                    )
                }
                Box(
                    modifier = Modifier
                        .clip(RoundedCornerShape(7.dp))
                        .background(Color(0x2EF87171))
                        .clickable(role = Role.Button, onClick = onDisconnect)
                        .padding(horizontal = 10.dp, vertical = 5.dp),
                ) {
                    Text(
                        text = "退出远控",
                        color = Color(0xFFFCA5A5),
                        fontSize = 11.sp,
                        fontWeight = FontWeight.Medium,
                    )
                }
            }

            Spacer(modifier = Modifier.height(12.dp))

            // Clean 2x3 Primary Grid -> Opens Level 2 Submenus
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                    FloatingGridTile(
                        title = "操作方式",
                        subtitle = profile.inputMode.label,
                        icon = AuroraIconKind.Pointer,
                        onClick = { onNavigateSubPage(FloatingSubPage.Input) },
                        modifier = Modifier.weight(1f),
                    )
                    FloatingGridTile(
                        title = "软键盘",
                        subtitle = if (session.extendedKeyboardVisible) "已展开" else "唤起输入",
                        icon = AuroraIconKind.Keyboard,
                        onClick = onOpenSoftKeyboard,
                        modifier = Modifier.weight(1f),
                    )
                }
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                    FloatingGridTile(
                        title = "显示设置",
                        subtitle = "${profile.resolutionMode.label} · ${profile.fps}Hz",
                        icon = AuroraIconKind.Monitor,
                        onClick = { onNavigateSubPage(FloatingSubPage.Display) },
                        modifier = Modifier.weight(1f),
                    )
                    FloatingGridTile(
                        title = "画质与声音",
                        subtitle = "${profile.bitrateMbps}Mbps · ${profile.codec.badge}",
                        icon = AuroraIconKind.Sliders,
                        onClick = { onNavigateSubPage(FloatingSubPage.QualityAudio) },
                        modifier = Modifier.weight(1f),
                    )
                }
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                    FloatingGridTile(
                        title = "剪贴板",
                        subtitle = "同步与发文字",
                        icon = AuroraIconKind.Copy,
                        onClick = { onNavigateSubPage(FloatingSubPage.Clipboard) },
                        modifier = Modifier.weight(1f),
                    )
                    FloatingGridTile(
                        title = "电脑操作",
                        subtitle = "快捷键 · 锁屏",
                        icon = AuroraIconKind.Power,
                        onClick = { onNavigateSubPage(FloatingSubPage.HostActions) },
                        modifier = Modifier.weight(1f),
                    )
                }
            }
        } else {
            // Level 2 Header: Back Chevron + Submenu Title + Per-Host Badge
            Row(
                verticalAlignment = Alignment.CenterVertically,
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(bottom = 10.dp),
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    modifier = Modifier
                        .clip(RoundedCornerShape(6.dp))
                        .clickable(role = Role.Button) { onNavigateSubPage(FloatingSubPage.Home) }
                        .padding(end = 8.dp, top = 4.dp, bottom = 4.dp),
                ) {
                    AuroraIcon(kind = AuroraIconKind.ChevronLeft, tint = Color.White, size = 16.dp)
                    Spacer(modifier = Modifier.width(4.dp))
                    Text(
                        text = subPage.title,
                        color = Color.White,
                        fontSize = 14.sp,
                        fontWeight = FontWeight.SemiBold,
                    )
                }
                Spacer(modifier = Modifier.weight(1f))
                Text(
                    text = device.name,
                    color = Color.White.copy(alpha = 0.45f),
                    fontSize = 11.sp,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
            HorizontalDivider(color = Color.White.copy(alpha = 0.08f), thickness = 1.dp)
            Spacer(modifier = Modifier.height(10.dp))

            when (subPage) {
                FloatingSubPage.Display -> {
                    if (session.sessionDisplays.size > 1) {
                        DarkMenuLabel("切换显示器")
                        Row(
                            horizontalArrangement = Arrangement.spacedBy(6.dp),
                            modifier = Modifier
                                .fillMaxWidth()
                                .horizontalScroll(rememberScrollState())
                                .padding(bottom = 10.dp),
                        ) {
                            session.sessionDisplays.forEach { disp ->
                                DarkOptionPill(
                                    text = "${disp.name} (${disp.width}×${disp.height})",
                                    selected = disp.id == session.activeDisplay.id,
                                    onClick = { onSelectDisplay(disp) },
                                )
                            }
                        }
                    }

                    DarkMenuLabel("分辨率（仅对当前主机生效）")
                    val hostNativeW = session.activeDisplay.width
                    val hostNativeH = session.activeDisplay.height
                    val resChoices = buildList {
                        add(HostResolutionMode.FollowHost to "原始 (${hostNativeW}×${hostNativeH})")
                        add(HostResolutionMode.FitScreen to "铺满全屏")
                        add(HostResolutionMode.P1080 to "1080P")
                        if (hostNativeW >= 2000 || profile.resolutionMode == HostResolutionMode.P1440) {
                            add(HostResolutionMode.P1440 to "2K")
                        }
                        if (hostNativeW >= 3200 || device.hostSupportsHevc || device.hostSupportsAv1) {
                            add(HostResolutionMode.P2160 to "4K")
                        }
                    }
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        modifier = Modifier
                            .fillMaxWidth()
                            .horizontalScroll(rememberScrollState())
                            .padding(bottom = 12.dp),
                    ) {
                        resChoices.forEach { (mode, text) ->
                            DarkOptionPill(
                                text = text,
                                selected = profile.resolutionMode == mode,
                                onClick = { onUpdateHostVideo(mode, null, null, null, null, null) },
                            )
                        }
                    }

                    DarkMenuLabel("画面帧率")
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        modifier = Modifier.fillMaxWidth(),
                    ) {
                        listOf(30, 60, 120).forEach { fpsVal ->
                            DarkOptionPill(
                                text = "$fpsVal FPS",
                                selected = profile.fps == fpsVal,
                                onClick = { onUpdateHostVideo(null, fpsVal, null, null, null, null) },
                                modifier = Modifier.weight(1f),
                            )
                        }
                    }
                }

                FloatingSubPage.QualityAudio -> {
                    DarkMenuLabel("画面码率（实时生效）")
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(bottom = 12.dp),
                    ) {
                        listOf(8 to "省流 8M", 20 to "均衡 20M", 40 to "高清 40M", 80 to "原画 80M").forEach { (mbps, label) ->
                            DarkOptionPill(
                                text = label,
                                selected = profile.bitrateMbps == mbps,
                                onClick = { onUpdateHostBitrate(mbps) },
                                modifier = Modifier.weight(1f),
                            )
                        }
                    }

                    val (phoneAv1, phoneHevc) = remember { AuroraStreamEngine.detectHardwareCodecs() }
                    val availableCodecs = buildList {
                        add(VideoCodecOption.Auto)
                        if (phoneHevc && (device.hostSupportsHevc || device.serverCodecModeSupport <= 1)) {
                            add(VideoCodecOption.HEVC)
                        }
                        if (phoneAv1 && device.hostSupportsAv1) {
                            add(VideoCodecOption.AV1)
                        }
                        add(VideoCodecOption.H264)
                    }
                    DarkMenuLabel("编码格式（已匹配主机显卡能力）")
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(bottom = 10.dp),
                    ) {
                        availableCodecs.forEach { codecOpt ->
                            DarkOptionPill(
                                text = codecOpt.badge,
                                selected = profile.codec == codecOpt,
                                onClick = { onUpdateHostVideo(null, null, codecOpt, null, null, null) },
                                modifier = Modifier.weight(1f),
                            )
                        }
                    }

                    if (device.hostSupportsHdr10) {
                        DarkSwitchRow(
                            label = "HDR 10-bit 高动态范围",
                            checked = profile.hdrEnabled,
                            onCheckedChange = { onUpdateHostVideo(null, null, null, it, null, null) },
                        )
                    }
                    if (device.hostSupportsYuv444) {
                        DarkSwitchRow(
                            label = "YUV 4:4:4 原生色彩",
                            checked = profile.yuv444Enabled,
                            onCheckedChange = { onUpdateHostVideo(null, null, null, null, it, null) },
                        )
                    }

                    DarkSwitchRow(
                        label = "手机播放电脑声音",
                        checked = profile.playAudioOnPhone,
                        onCheckedChange = onUpdateHostPhoneAudio,
                    )
                    DarkSwitchRow(
                        label = "远控时电脑扬声器静音",
                        checked = profile.muteHostSpeakers,
                        onCheckedChange = { onUpdateHostVideo(null, null, null, null, null, it) },
                    )
                    DarkSwitchRow(
                        label = "角落显示延迟与帧率",
                        checked = profile.showCornerStats,
                        onCheckedChange = onUpdateHostCornerStats,
                    )
                }

                FloatingSubPage.Input -> {
                    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        TouchInputMode.entries.forEach { mode ->
                            val selected = profile.inputMode == mode
                            Column(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .clip(RoundedCornerShape(9.dp))
                                    .background(if (selected) AuroraColors.Blue.copy(alpha = 0.24f) else Color.White.copy(alpha = 0.05f))
                                    .border(
                                        width = 1.dp,
                                        color = if (selected) AuroraColors.Blue else Color.Transparent,
                                        shape = RoundedCornerShape(9.dp),
                                    )
                                    .clickable { onUpdateHostInputMode(mode) }
                                    .padding(horizontal = 11.dp, vertical = 8.dp),
                            ) {
                                Text(
                                    text = mode.label,
                                    color = Color.White,
                                    fontSize = 13.sp,
                                    fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
                                )
                                Text(
                                    text = mode.subtitle,
                                    color = Color.White.copy(alpha = 0.55f),
                                    fontSize = 11.sp,
                                )
                            }
                        }

                        if (profile.inputMode == TouchInputMode.GamingVkPlan) {
                            Spacer(modifier = Modifier.height(4.dp))
                            DarkMenuLabel("键位方案")
                            Row(
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .horizontalScroll(rememberScrollState()),
                            ) {
                                state.vkPresets.forEach { preset ->
                                    DarkOptionPill(
                                        text = preset.name,
                                        selected = preset.id == profile.activeVkPresetId,
                                        onClick = { onSelectVkPreset(preset) },
                                    )
                                }
                            }
                            Spacer(modifier = Modifier.height(4.dp))
                            DarkActionRow(label = "自由拖拽调整按键位置", onClick = onEnterVkEdit)
                        }
                    }
                }

                FloatingSubPage.Clipboard -> {
                    var draftText by rememberSaveable { mutableStateOf("") }
                    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                            DarkOptionPill(
                                text = "拉取电脑剪贴板",
                                selected = false,
                                onClick = onPullClipboard,
                                modifier = Modifier.weight(1f),
                            )
                            DarkOptionPill(
                                text = "粘贴手机剪贴板",
                                selected = false,
                                onClick = onPushClipboard,
                                modifier = Modifier.weight(1f),
                            )
                        }
                        Box(
                            modifier = Modifier
                                .fillMaxWidth()
                                .heightIn(min = 64.dp)
                                .clip(RoundedCornerShape(8.dp))
                                .background(Color.White.copy(alpha = 0.07f))
                                .border(1.dp, Color.White.copy(alpha = 0.14f), RoundedCornerShape(8.dp))
                                .padding(10.dp),
                        ) {
                            if (draftText.isEmpty()) {
                                Text(
                                    text = "输入中文或密码直接发送至电脑光标处…",
                                    color = Color.White.copy(alpha = 0.38f),
                                    fontSize = 12.sp,
                                )
                            }
                            BasicTextField(
                                value = draftText,
                                onValueChange = { draftText = it },
                                textStyle = TextStyle(color = Color.White, fontSize = 13.sp),
                                modifier = Modifier.fillMaxWidth(),
                            )
                        }
                        if (draftText.isNotBlank()) {
                            Box(
                                contentAlignment = Alignment.Center,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .clip(RoundedCornerShape(8.dp))
                                    .background(AuroraColors.Blue)
                                    .clickable {
                                        onSendText(draftText)
                                        draftText = ""
                                    }
                                    .padding(vertical = 9.dp),
                            ) {
                                Text(text = "发送到电脑", color = Color.White, fontSize = 12.sp, fontWeight = FontWeight.SemiBold)
                            }
                        }
                    }
                }

                FloatingSubPage.HostActions -> {
                    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        DarkActionRow(label = "发送 Ctrl + Alt + Del", onClick = onSendCtrlAltDel)
                        DarkActionRow(label = "显示桌面 (Win + D)", onClick = onSendWinD)
                        DarkActionRow(label = "任务视图 (Win + Tab)", onClick = onSendWinTab)
                        DarkActionRow(label = "锁定电脑屏幕", onClick = onLockHost)

                        if (device.supportsPrivacy) {
                            Spacer(modifier = Modifier.height(4.dp))
                            DarkMenuLabel("被控端防窥隐私屏")
                            Row(horizontalArrangement = Arrangement.spacedBy(6.dp), modifier = Modifier.fillMaxWidth()) {
                                PrivacyProtectionMode.entries.forEach { pMode ->
                                    DarkOptionPill(
                                        text = pMode.label,
                                        selected = session.privacyMode == pMode,
                                        onClick = { onSetPrivacy(pMode) },
                                        modifier = Modifier.weight(1f),
                                    )
                                }
                            }
                        }
                    }
                }

                FloatingSubPage.Home -> Unit
            }
        }
    }
}

@Composable
private fun FloatingGridTile(
    title: String,
    subtitle: String,
    icon: AuroraIconKind,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(9.dp),
        modifier = modifier
            .clip(RoundedCornerShape(10.dp))
            .background(Color.White.copy(alpha = 0.06f))
            .clickable(role = Role.Button, onClick = onClick)
            .padding(horizontal = 10.dp, vertical = 10.dp),
    ) {
        AuroraIcon(kind = icon, tint = Color.White.copy(alpha = 0.88f), size = 16.dp)
        Column(modifier = Modifier.weight(1f)) {
            Text(
                text = title,
                color = Color.White,
                fontSize = 12.sp,
                fontWeight = FontWeight.Medium,
                maxLines = 1,
            )
            Text(
                text = subtitle,
                color = Color.White.copy(alpha = 0.50f),
                fontSize = 10.sp,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}

@Composable
private fun DarkMenuLabel(text: String) {
    Text(
        text = text,
        color = Color.White.copy(alpha = 0.52f),
        fontSize = 11.sp,
        modifier = Modifier.padding(bottom = 6.dp),
    )
}

@Composable
private fun DarkOptionPill(
    text: String,
    selected: Boolean,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    Box(
        contentAlignment = Alignment.Center,
        modifier = modifier
            .heightIn(min = 32.dp)
            .clip(RoundedCornerShape(7.dp))
            .background(if (selected) AuroraColors.Blue else Color.White.copy(alpha = 0.07f))
            .clickable(role = Role.Button, onClick = onClick)
            .padding(horizontal = 10.dp, vertical = 6.dp),
    ) {
        Text(
            text = text,
            color = Color.White,
            fontSize = 11.sp,
            fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
            maxLines = 1,
        )
    }
}

@Composable
private fun DarkSwitchRow(
    label: String,
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit,
) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        modifier = Modifier
            .fillMaxWidth()
            .heightIn(min = 38.dp)
            .clip(RoundedCornerShape(7.dp))
            .clickable { onCheckedChange(!checked) }
            .padding(vertical = 4.dp),
    ) {
        Text(
            text = label,
            color = Color.White.copy(alpha = 0.90f),
            fontSize = 12.sp,
            modifier = Modifier.weight(1f),
        )
        AuroraSwitch(checked = checked, onCheckedChange = onCheckedChange)
    }
}

@Composable
private fun DarkActionRow(
    label: String,
    onClick: () -> Unit,
) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(8.dp))
            .background(Color.White.copy(alpha = 0.06f))
            .clickable(role = Role.Button, onClick = onClick)
            .padding(horizontal = 12.dp, vertical = 9.dp),
    ) {
        Text(
            text = label,
            color = Color.White.copy(alpha = 0.90f),
            fontSize = 12.sp,
            modifier = Modifier.weight(1f),
        )
        AuroraIcon(kind = AuroraIconKind.ChevronRight, tint = Color.White.copy(alpha = 0.45f), size = 14.dp)
    }
}

@Composable
private fun CompactStreamKeyboardDock(
    layouts: Map<String, ExtendedKeyboardLayout>,
    activeKey: String,
    activeLayout: ExtendedKeyboardLayout,
    stickyModifiers: Int,
    onSelectLayout: (String) -> Unit,
    onToggleModifier: (Int) -> Unit,
    onKeyTap: (Int, Int, Boolean) -> Unit,
    onSendText: (String) -> Unit,
    onCollapse: () -> Unit,
) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .background(Color(0xEB111622))
            .padding(horizontal = 8.dp, vertical = 6.dp),
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(6.dp),
            modifier = Modifier
                .fillMaxWidth()
                .padding(bottom = 5.dp),
        ) {
            layouts.forEach { (key, layout) ->
                val selected = key == activeKey
                Box(
                    modifier = Modifier
                        .clip(RoundedCornerShape(6.dp))
                        .background(if (selected) AuroraColors.Blue else Color.White.copy(alpha = 0.08f))
                        .clickable { onSelectLayout(key) }
                        .padding(horizontal = 9.dp, vertical = 4.dp),
                ) {
                    Text(text = layout.title, color = Color.White, fontSize = 11.sp)
                }
            }
            Spacer(modifier = Modifier.weight(1f))
            Box(
                modifier = Modifier
                    .clip(RoundedCornerShape(6.dp))
                    .background(Color.White.copy(alpha = 0.10f))
                    .clickable(onClick = onCollapse)
                    .padding(horizontal = 10.dp, vertical = 4.dp),
            ) {
                Text(text = "收起", color = Color.White, fontSize = 11.sp)
            }
        }

        activeLayout.rows.forEach { row ->
            Row(
                horizontalArrangement = Arrangement.spacedBy(4.dp),
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(vertical = 2.dp),
            ) {
                row.forEach { keySpec: ExtendedKeySpec ->
                    val modBit = if (keySpec.sticky && keySpec.modBit != 0) {
                        keySpec.modBit
                    } else {
                        when (keySpec.vk) {
                            16 -> 1
                            17 -> 2
                            18 -> 4
                            91 -> 8
                            else -> 0
                        }
                    }
                    val isStickyOn = modBit != 0 && (stickyModifiers and modBit) != 0
                    Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier
                            .weight(keySpec.weight.coerceAtLeast(0.5f))
                            .height(34.dp)
                            .clip(RoundedCornerShape(6.dp))
                            .background(if (isStickyOn) AuroraColors.Blue else Color(0xFF1F2737))
                            .clickable {
                                when {
                                    modBit != 0 && keySpec.mod == 0 -> onToggleModifier(modBit)
                                    !keySpec.text.isNullOrEmpty() -> onSendText(keySpec.text)
                                    else -> {
                                        onKeyTap(keySpec.vk, keySpec.mod, true)
                                        onKeyTap(keySpec.vk, keySpec.mod, false)
                                    }
                                }
                            },
                    ) {
                        Text(text = keySpec.label, color = Color.White, fontSize = 11.sp, maxLines = 1)
                    }
                }
            }
        }
    }
}

@Composable
private fun VkPlanGamingOverlay(
    controls: List<VkControlSpec>,
    editing: Boolean,
    opacity: Float,
    activeWheelMask: Int,
    onMoveControl: (String, Float, Float) -> Unit,
    onExitEditMode: () -> Unit,
    onWheelVector: (Float, Float) -> Unit,
    onKeyTap: (Int, Int, Boolean) -> Unit,
    onMouseButton: (Int, Boolean) -> Unit,
    onScrollStep: (Int) -> Unit,
) {
    BoxWithConstraints(modifier = Modifier.fillMaxSize()) {
        val wPx = constraints.maxWidth.toFloat().coerceAtLeast(1f)
        val hPx = constraints.maxHeight.toFloat().coerceAtLeast(1f)
        val density = LocalDensity.current

        if (editing) {
            Box(
                modifier = Modifier
                    .align(Alignment.TopCenter)
                    .padding(top = 12.dp)
                    .clip(RoundedCornerShape(8.dp))
                    .background(Color(0xE6151C28))
                    .border(1.dp, AuroraColors.Blue, RoundedCornerShape(8.dp))
                    .clickable(onClick = onExitEditMode)
                    .padding(horizontal = 14.dp, vertical = 7.dp),
            ) {
                Text(text = "拖拽按键调整位置 · 点击此处保存退出", color = Color.White, fontSize = 12.sp)
            }
        }

        controls.forEach { ctrl ->
            val sizeDp = (ctrl.radiusDp * 2).coerceIn(32, 220).dp
            val sizePx = with(density) { sizeDp.toPx() }
            val normRelX = if (ctrl.relX > 1.05f) ctrl.relX / 100f else ctrl.relX
            val normRelY = if (ctrl.relY > 1.05f) ctrl.relY / 100f else ctrl.relY
            val xPx = (normRelX * wPx - sizePx * 0.5f).coerceIn(0f, (wPx - sizePx).coerceAtLeast(0f))
            val yPx = (normRelY * hPx - sizePx * 0.5f).coerceIn(0f, (hPx - sizePx).coerceAtLeast(0f))

            if (ctrl.type == "direction_wheel" || ctrl.type == "direction_swipehold") {
                var knobOffset by remember { mutableStateOf(Offset.Zero) }
                Box(
                    contentAlignment = Alignment.Center,
                    modifier = Modifier
                        .offset { IntOffset(xPx.roundToInt(), yPx.roundToInt()) }
                        .size(sizeDp)
                        .alpha(opacity)
                        .clip(CircleShape)
                        .background(Color.Black.copy(alpha = 0.25f))
                        .border(1.dp, Color.White.copy(alpha = 0.35f), CircleShape)
                        .pointerInput(editing, ctrl.id) {
                            if (editing) {
                                detectDragGestures { change, drag ->
                                    change.consume()
                                    val nx = ((xPx + sizePx * 0.5f + drag.x) / wPx * 100f).coerceIn(5f, 95f)
                                    val ny = ((yPx + sizePx * 0.5f + drag.y) / hPx * 100f).coerceIn(8f, 92f)
                                    onMoveControl(ctrl.id, nx, ny)
                                }
                            } else {
                                val radius = sizePx * 0.5f
                                detectDragGestures(
                                    onDrag = { change, drag ->
                                        change.consume()
                                        knobOffset += drag
                                        val normX = (knobOffset.x / radius).coerceIn(-1.2f, 1.2f)
                                        val normY = (knobOffset.y / radius).coerceIn(-1.2f, 1.2f)
                                        onWheelVector(normX, normY)
                                    },
                                    onDragEnd = {
                                        knobOffset = Offset.Zero
                                        onWheelVector(0f, 0f)
                                    },
                                    onDragCancel = {
                                        knobOffset = Offset.Zero
                                        onWheelVector(0f, 0f)
                                    },
                                )
                            }
                        },
                ) {
                    val sprintOn = (activeWheelMask and AuroraNative.VK_WHEEL_SPRINT) != 0
                    Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier
                            .size(sizeDp * 0.42f)
                            .clip(CircleShape)
                            .background(if (sprintOn) AuroraColors.Blue.copy(alpha = 0.75f) else Color.White.copy(alpha = 0.32f)),
                    ) {
                        Text(text = ctrl.label, color = Color.White, fontSize = 10.sp, fontWeight = FontWeight.SemiBold)
                    }
                }
            } else {
                Box(
                    contentAlignment = Alignment.Center,
                    modifier = Modifier
                        .offset { IntOffset(xPx.roundToInt(), yPx.roundToInt()) }
                        .size(sizeDp)
                        .alpha(opacity)
                        .clip(CircleShape)
                        .background(Color.Black.copy(alpha = 0.30f))
                        .border(1.dp, Color.White.copy(alpha = 0.38f), CircleShape)
                        .pointerInput(editing, ctrl.id) {
                            if (editing) {
                                detectDragGestures { change, drag ->
                                    change.consume()
                                    val nx = ((xPx + sizePx * 0.5f + drag.x) / wPx * 100f).coerceIn(4f, 96f)
                                    val ny = ((yPx + sizePx * 0.5f + drag.y) / hPx * 100f).coerceIn(6f, 94f)
                                    onMoveControl(ctrl.id, nx, ny)
                                }
                            } else {
                                awaitEachGesture {
                                    awaitFirstDown()
                                    when {
                                        ctrl.type == "mouse_button" -> onMouseButton(ctrl.mouseButton, true)
                                        ctrl.type == "scroll_strip" || ctrl.type == "directional_mouse_scroll" -> onScrollStep(120)
                                        ctrl.vkCode > 0 -> onKeyTap(ctrl.vkCode, ctrl.modifiers, true)
                                    }
                                    do {
                                        val ev = awaitPointerEvent()
                                    } while (ev.changes.any { it.pressed })
                                    when {
                                        ctrl.type == "mouse_button" -> onMouseButton(ctrl.mouseButton, false)
                                        ctrl.vkCode > 0 -> onKeyTap(ctrl.vkCode, ctrl.modifiers, false)
                                    }
                                }
                            }
                        },
                ) {
                    Text(text = ctrl.label, color = Color.White, fontSize = 11.sp)
                }
            }
        }
    }
}

@Composable
private fun VirtualGamepadOverlay(
    onSendGamepadState: (Int, Int, Int, Int, Int, Int, Int) -> Unit,
) {
    var pressedMask by remember { mutableStateOf(0) }
    var leftStick by remember { mutableStateOf(Offset.Zero) }
    var rightStick by remember { mutableStateOf(Offset.Zero) }

    fun push() {
        onSendGamepadState(
            pressedMask,
            if ((pressedMask and 0x10000) != 0) 255 else 0,
            if ((pressedMask and 0x20000) != 0) 255 else 0,
            (leftStick.x * 32767f).toInt().coerceIn(-32768, 32767),
            (-leftStick.y * 32767f).toInt().coerceIn(-32768, 32767),
            (rightStick.x * 32767f).toInt().coerceIn(-32768, 32767),
            (-rightStick.y * 32767f).toInt().coerceIn(-32768, 32767),
        )
    }

    Box(modifier = Modifier.fillMaxSize().padding(22.dp)) {
        // Left Analog Stick
        GamepadStickPad(
            label = "LS",
            modifier = Modifier.align(Alignment.BottomStart),
            onVector = {
                leftStick = it
                push()
            },
        )
        // Right Analog Stick + ABXY cluster
        Row(
            verticalAlignment = Alignment.Bottom,
            horizontalArrangement = Arrangement.spacedBy(18.dp),
            modifier = Modifier.align(Alignment.BottomEnd),
        ) {
            GamepadStickPad(
                label = "RS",
                onVector = {
                    rightStick = it
                    push()
                },
            )
            Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(6.dp)) {
                GamepadBtn("Y", 0x8000, { pressedMask = pressedMask or it; push() }, { pressedMask = pressedMask and it.inv(); push() })
                Row(horizontalArrangement = Arrangement.spacedBy(18.dp)) {
                    GamepadBtn("X", 0x4000, { pressedMask = pressedMask or it; push() }, { pressedMask = pressedMask and it.inv(); push() })
                    GamepadBtn("B", 0x2000, { pressedMask = pressedMask or it; push() }, { pressedMask = pressedMask and it.inv(); push() })
                }
                GamepadBtn("A", 0x1000, { pressedMask = pressedMask or it; push() }, { pressedMask = pressedMask and it.inv(); push() })
            }
        }
    }
}

@Composable
private fun GamepadStickPad(
    label: String,
    modifier: Modifier = Modifier,
    onVector: (Offset) -> Unit,
) {
    var knob by remember { mutableStateOf(Offset.Zero) }
    val density = LocalDensity.current
    Box(
        contentAlignment = Alignment.Center,
        modifier = modifier
            .size(116.dp)
            .clip(CircleShape)
            .background(Color.Black.copy(alpha = 0.26f))
            .border(1.dp, Color.White.copy(alpha = 0.30f), CircleShape)
            .pointerInput(label) {
                val r = with(density) { 58.dp.toPx() }
                detectDragGestures(
                    onDrag = { c, d ->
                        c.consume()
                        knob += d
                        onVector(Offset((knob.x / r).coerceIn(-1f, 1f), (knob.y / r).coerceIn(-1f, 1f)))
                    },
                    onDragEnd = {
                        knob = Offset.Zero
                        onVector(Offset.Zero)
                    },
                    onDragCancel = {
                        knob = Offset.Zero
                        onVector(Offset.Zero)
                    },
                )
            },
    ) {
        Box(
            contentAlignment = Alignment.Center,
            modifier = Modifier
                .size(44.dp)
                .clip(CircleShape)
                .background(Color.White.copy(alpha = 0.28f)),
        ) {
            Text(text = label, color = Color.White, fontSize = 10.sp)
        }
    }
}

@Composable
private fun GamepadBtn(
    label: String,
    bit: Int,
    onDown: (Int) -> Unit,
    onUp: (Int) -> Unit,
) {
    Box(
        contentAlignment = Alignment.Center,
        modifier = Modifier
            .size(42.dp)
            .clip(CircleShape)
            .background(Color.Black.copy(alpha = 0.32f))
            .border(1.dp, Color.White.copy(alpha = 0.35f), CircleShape)
            .pointerInput(label) {
                awaitEachGesture {
                    awaitFirstDown()
                    onDown(bit)
                    do {
                        val ev = awaitPointerEvent()
                    } while (ev.changes.any { it.pressed })
                    onUp(bit)
                }
            },
    ) {
        Text(text = label, color = Color.White, fontSize = 12.sp, fontWeight = FontWeight.SemiBold)
    }
}
