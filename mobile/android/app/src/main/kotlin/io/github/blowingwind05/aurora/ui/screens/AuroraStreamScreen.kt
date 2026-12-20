// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import android.app.Activity
import android.content.pm.ActivityInfo
import android.net.Uri
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectTransformGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.AbsoluteAlignment
import androidx.compose.ui.Alignment
import androidx.compose.ui.graphics.TransformOrigin
import androidx.compose.ui.ExperimentalComposeUiApi
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.pointerInteropFilter
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.media.AuroraStreamEngine
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.HostResolutionMode
import io.github.blowingwind05.aurora.model.PowerActionKind
import io.github.blowingwind05.aurora.model.PrivacyProtectionMode
import io.github.blowingwind05.aurora.model.RemoteDisplay
import io.github.blowingwind05.aurora.model.TouchInputMode
import io.github.blowingwind05.aurora.model.VideoCodecOption
import io.github.blowingwind05.aurora.model.VkPlanPreset
import io.github.blowingwind05.aurora.model.WallpaperChoice
import io.github.blowingwind05.aurora.protocol.SafetyOption
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.roundToInt

@OptIn(ExperimentalComposeUiApi::class)
@Composable
fun AuroraStreamScreen(
    state: AuroraUiState,
    session: ActiveStreamSession,
    streamEngine: AuroraStreamEngine,
    onSelectDisplay: (RemoteDisplay) -> Unit,
    onAddDisplay: () -> Unit,
    onRemoveDisplay: (RemoteDisplay) -> Unit,
    onUpdateHostVideo: (HostResolutionMode?, Int?, VideoCodecOption?, Boolean?, Boolean?, Boolean?) -> Unit,
    onUpdateHostBitrate: (kbps: Int) -> Unit,
    onUpdateHostVolume: (Int) -> Unit,
    onSessionSafety: (SafetyOption, Int) -> Unit,
    onUpdateHostInputMode: (TouchInputMode) -> Unit,
    onUpdateHostPhoneAudio: (Boolean) -> Unit,
    onUpdateHostCornerStats: (Boolean) -> Unit,
    onClipboardFocus: (Long, Boolean) -> Unit,
    onClipboardSync: (Boolean) -> Unit,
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
    onSelectWallpaper: (WallpaperChoice) -> Unit,
    onImportWallpaper: (Uri, String) -> Unit,
    onRestoreWallpaper: () -> Unit,
    onSaveWallpaper: () -> Unit,
    onRequestPower: (PowerActionKind) -> Unit,
    onSendText: (String) -> Unit,
    onTouchpadMove: (Float, Float, Float, Float) -> Unit,
    onTouchpadClick: (Boolean) -> Unit,
    onTouchpadScroll: (Float) -> Unit,
    onViewportTransform: (Float, Float, Float) -> Unit,
    onDisconnect: () -> Unit,
    onAutoUnlock: (Boolean) -> Unit,
    onUnlockPassword: () -> Unit,
    onManualUnlock: () -> Unit,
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
    val view = androidx.compose.ui.platform.LocalView.current
    val clipboardReady = decoderStats.active && decoderStats.decodedFrames > 0 &&
        session.clipboardPaired && session.device.supportsClipboard && !session.watchOnly
    DisposableEffect(view, session.streamEpoch, clipboardReady) {
        val observer = view.viewTreeObserver
        val listener = android.view.ViewTreeObserver.OnWindowFocusChangeListener { focused ->
            onClipboardFocus(session.streamEpoch, focused && clipboardReady)
        }
        observer.addOnWindowFocusChangeListener(listener)
        listener.onWindowFocusChanged(view.hasWindowFocus())
        onDispose {
            if (observer.isAlive) observer.removeOnWindowFocusChangeListener(listener)
            onClipboardFocus(session.streamEpoch, false)
        }
    }
    val safePadding = WindowInsets.safeDrawing.asPaddingValues()
    val density = LocalDensity.current
    val hostProfile = session.hostProfile
    val inputMode = hostProfile.inputMode

    val host = session.device.id
    var page by rememberSaveable(host) { mutableStateOf<StreamPage?>(null) }
    var keyboardHeight by remember { mutableIntStateOf(0) }
    var usePlan by rememberSaveable(host) {
        mutableStateOf(session.editingVkLayout || hostProfile.activeVkPresetId != "fps-pro")
    }
    var dualStick by rememberSaveable(host) { mutableStateOf(false) }
    val keyboard = !session.watchOnly && session.extendedKeyboardVisible
    val gaming = !session.watchOnly && !keyboard &&
        (inputMode == TouchInputMode.GamingVkPlan || inputMode == TouchInputMode.VirtualGamepad)
    val editing = gaming && inputMode == TouchInputMode.GamingVkPlan && session.editingVkLayout
    fun toggleKeyboard() {
        if (session.watchOnly) return
        if (editing) onToggleVkEditMode()
        if (keyboard) {
            // Sticky modifiers are real key-downs. Release them before hiding the dock.
            for (bit in listOf(1, 2, 4, 8)) {
                if (session.stickyModifiers and bit != 0) onToggleStickyModifier(bit)
            }
        }
        onToggleExtendedKeyboard()
        page = null
    }
    fun back() {
        when {
            page != null -> page = page?.parent
            keyboard -> toggleKeyboard()
            editing -> onToggleVkEditMode()
        }
    }
    BackHandler(state.activeSheet == null && (page != null || keyboard || editing)) { back() }

    BoxWithConstraints(
        contentAlignment = Alignment.Center,
        modifier = Modifier
            .fillMaxSize()
            .background(AuroraColors.StreamStageBg),
    ) {
        val stageWidthPx = constraints.maxWidth.toFloat()
        val stageHeightPx = constraints.maxHeight.toFloat()
        val stageWidthDp = maxWidth.value
        val remoteW = session.metrics.width.coerceAtLeast(1)
        val remoteH = session.metrics.height.coerceAtLeast(1)
        val base = remember(stageWidthPx, stageHeightPx, remoteW, remoteH) {
            AuroraNative.computeViewport(stageWidthPx, stageHeightPx, remoteW, remoteH)
        }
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
        val surfaceMetrics by rememberUpdatedState(session.metrics)
        val stageGestureModifier = when {
            session.pendingResolution != null -> Modifier
            session.watchOnly -> Modifier.pointerInput("watchZoom", session.zoomScale > 1.01f) {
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
                        val (normX, normY) = AuroraNative.mapPointer(viewport, x, y)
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
                Modifier.pointerInput(session.device.id, inputMode, stageWidthDp) {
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
                .then(if (page != null) Modifier.clearAndSetSemantics {} else stageGestureModifier),
        ) {
            Box(
                modifier = Modifier
                    .align(AbsoluteAlignment.TopLeft)
                    .size(with(density) { base.width.toDp() }, with(density) { base.height.toDp() })
                    .graphicsLayer {
                        transformOrigin = TransformOrigin(0f, 0f)
                        scaleX = if (base.width > 0f) viewport.width / base.width else 1f
                        scaleY = if (base.height > 0f) viewport.height / base.height else 1f
                        translationX = viewport.x
                        translationY = viewport.y
                    },
            ) {
                AndroidView(
                    factory = { ctx ->
                        SurfaceView(ctx).apply {
                            holder.addCallback(object : SurfaceHolder.Callback {
                                override fun surfaceCreated(h: SurfaceHolder) {
                                    streamEngine.attachVideoSurface(
                                        surface = h.surface,
                                        width = surfaceMetrics.width,
                                        height = surfaceMetrics.height,
                                        fps = surfaceMetrics.fps,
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

        if (hostProfile.showCornerStats && decoderStats.decodedFrames > 0L) {
            val active = decoderStats.active && streamEngine.sessionRunning
            var path by remember(streamEngine, session.streamEpoch, active) {
                mutableStateOf(streamPathBadge(session.metrics.routeKind, session.controlHost))
            }
            var reading by remember(streamEngine, session.streamEpoch, active) {
                mutableStateOf("${receiveReading(null)} · —ms")
            }
            // Keep polling during frame stalls so expired samples disappear.
            LaunchedEffect(streamEngine, session.streamEpoch, active) {
                while (active && streamEngine.sessionRunning) {
                    reading = withContext(Dispatchers.Default) {
                        val rates = receiveReading(AuroraNative.getReceiveStats())
                        val rtt = AuroraNative.getRttInfo()?.first
                        "$rates · ${rtt ?: "—"}ms"
                    }
                    path = streamPathBadge(session.metrics.routeKind, session.controlHost) {
                        AuroraNative.pathLabel(null, 0, android.os.SystemClock.elapsedRealtime())
                    }
                    delay(500)
                }
            }
            Text(
                text = "${session.metrics.height}p · $reading · ${decoderStats.codecFamily} · 解码 ${"%.1f".format(decoderStats.lastDecodeMs)}ms · $path",
                color = Color(0xFFF1F5F9), fontSize = 11.sp, fontFamily = FontFamily.Monospace,
                modifier = Modifier.align(if (gaming) Alignment.TopCenter else Alignment.TopEnd)
                    .padding(safePadding)
                    .padding(end = if (gaming) 0.dp else 66.dp,
                        top = if (gaming && session.privacyConfirmed && session.privacyMode != PrivacyProtectionMode.Off) 30.dp else 8.dp)
                    .background(AuroraColors.StreamHudBg, RoundedCornerShape(6.dp))
                    .padding(horizontal = 7.dp, vertical = 3.dp),
            )
        }
        if (session.privacyConfirmed && session.privacyMode != PrivacyProtectionMode.Off) {
            StreamPrivacyBadge(
                session.privacyMode,
                Modifier.align(Alignment.TopStart).padding(safePadding).padding(start = 10.dp, top = 8.dp),
            )
        }

        Box(Modifier.fillMaxSize().padding(safePadding)) {
            // Removing the overlays cancels held buttons when opening the drawer.
            if (page == null && gaming && session.pendingResolution == null) {
                if (inputMode == TouchInputMode.GamingVkPlan) {
                    StreamGameKeys(
                        plan = if (usePlan || editing) state.activeVkPresetFor(hostProfile) else null,
                        session = session,
                        onMove = onMoveVkControl,
                        onFinish = onToggleVkEditMode,
                        onWheel = onVkWheelVector,
                        onKey = onKeyTap,
                        onMouse = streamEngine::sendMouseButton,
                        onScroll = { streamEngine.sendHighResScroll(it) },
                    )
                } else {
                    StreamGamepad(dualStick, streamEngine::sendGamepadState)
                }
            }
            if (keyboard && page == null) {
                StreamKeyboard(
                    modifier = Modifier.align(Alignment.BottomCenter).onSizeChanged { keyboardHeight = it.height },
                    layouts = state.keyboardLayouts,
                    session = session,
                    onLayout = onSwitchKeyboardLayout,
                    onModifier = onToggleStickyModifier,
                    onKey = onKeyTap,
                    onCtrlAltDel = onSendCtrlAltDel,
                    onSendText = onSendText,
                    onCollapse = ::toggleKeyboard,
                )
            }
            StreamOrb(
                visible = page == null,
                game = gaming,
                keyboardHeight = if (keyboard) keyboardHeight else 0,
                onOpen = { page = StreamPage.Home },
            )
            if (page == null && !session.watchOnly && session.remoteLocked &&
                hostProfile.hasSavedPassword && (!hostProfile.autoUnlockEnabled || session.unlockRetryNeeded || session.unlockBusy)) {
                val dockHeight = if (keyboard) with(density) { keyboardHeight.toDp() } else 0.dp
                Row(
                    Modifier.align(Alignment.BottomCenter).padding(bottom = 18.dp + dockHeight)
                        .clip(RoundedCornerShape(50))
                        .background(Color.White)
                        .clickable(enabled = session.unlockReady && !session.unlockBusy,
                            role = Role.Button, onClick = onManualUnlock)
                        .padding(horizontal = 20.dp, vertical = 12.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    AuroraIcon(AuroraIconKind.KeyRound, AuroraColors.Ink, size = 18.dp)
                    Text(if (session.unlockBusy) "正在解锁…" else "一键解锁",
                        color = AuroraColors.Ink, fontSize = 14.sp, fontWeight = FontWeight.SemiBold)
                }
            }
        }

        StreamDrawer(page, onBack = ::back, onClose = { page = null }) { current ->
            when (current) {
                StreamPage.Home -> StreamMenu(session, { page = it }, ::toggleKeyboard, onDisconnect)
                StreamPage.Video -> VideoSettings(
                    session, onSelectDisplay, onAddDisplay, onRemoveDisplay, onUpdateHostVideo, onUpdateHostBitrate,
                )
                StreamPage.Input -> InputSettings(
                    session, state.vkPresets, usePlan, dualStick,
                    onMode = { mode ->
                        if (editing) onToggleVkEditMode()
                        if (mode == TouchInputMode.GamingVkPlan || mode == TouchInputMode.VirtualGamepad) {
                            if (keyboard) toggleKeyboard()
                            page = null
                        }
                        onUpdateHostInputMode(mode)
                    },
                    onPlan = {
                        if (editing) onToggleVkEditMode()
                        usePlan = it != null
                        if (it != null) onSelectVkPreset(it)
                    },
                    onEdit = {
                        if (keyboard) toggleKeyboard()
                        page = null
                        onToggleVkEditMode()
                    },
                    onDualStick = { dualStick = it },
                    onKeyboard = ::toggleKeyboard,
                    onStats = onUpdateHostCornerStats,
                    clipboardReady = clipboardReady, onClipboardSync = onClipboardSync,
                    onOpenText = { page = StreamPage.SendText },
                )
                StreamPage.Audio -> AudioSettings(
                    session, onSessionSafety,
                    onUpdateHostPhoneAudio, onUpdateHostVolume,
                )
                StreamPage.Privacy -> PrivacySettings(session, state, onSetPrivacyMode) {
                    page = StreamPage.Wallpaper
                }
                StreamPage.Wallpaper -> StreamWallpaperEditor(
                    session, state, onSelectWallpaper, onImportWallpaper, onRestoreWallpaper, onSaveWallpaper,
                )
                StreamPage.Safety -> SafetySettings(
                    session,
                    onSessionSafety = onSessionSafety,
                    onCtrlAltDel = { page = null; onSendCtrlAltDel() },
                    onDesktop = { page = null; streamEngine.sendKeyCombo(68, 8) },
                    onTaskView = { page = null; streamEngine.sendKeyCombo(9, 8) },
                    onLock = { page = null; onRequestPower(PowerActionKind.Lock) },
                    onAutoUnlock = onAutoUnlock,
                    onUnlockPassword = onUnlockPassword,
                    onManualUnlock = onManualUnlock,
                )
                StreamPage.SendText -> StreamTextEntry(false) {
                    onSendText(it)
                    page = null
                }
            }
        }
    }
}
