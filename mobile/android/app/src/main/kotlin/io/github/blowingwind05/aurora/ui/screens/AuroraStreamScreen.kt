// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import android.app.Activity
import android.hardware.input.InputManager
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.compose.runtime.key
import androidx.compose.ui.platform.LocalWindowInfo
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import io.github.blowingwind05.aurora.media.PadState
import android.content.pm.ActivityInfo
import android.net.Uri
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.focusable
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.input.key.onPreviewKeyEvent
import io.github.blowingwind05.aurora.media.PhysicalKeyboard
import io.github.blowingwind05.aurora.media.desktopFlags
import io.github.blowingwind05.aurora.media.isDesktopInput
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
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.displayCutout
import androidx.compose.foundation.layout.systemBars
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.union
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
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.pointerInteropFilter
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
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
import io.github.blowingwind05.aurora.media.DockKey
import io.github.blowingwind05.aurora.model.PrivacyProtectionMode
import io.github.blowingwind05.aurora.model.RemoteDisplay
import io.github.blowingwind05.aurora.model.TouchInputMode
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
internal fun AuroraStreamScreen(
    state: AuroraUiState,
    session: ActiveStreamSession,
    streamEngine: AuroraStreamEngine,
    onSelectDisplay: (RemoteDisplay) -> Unit,
    onAddDisplay: () -> Unit,
    onRemoveDisplay: (RemoteDisplay) -> Unit,
    onUpdateHostVideo: (HostResolutionMode?, Int?, Int?, Boolean?) -> Unit,
    onUpdateHostBitrate: (kbps: Int) -> Unit,
    onAdaptiveBitrate: (Boolean) -> Unit,
    onSessionSafety: (SafetyOption, Int) -> Unit,
    onUpdateHostInputMode: (TouchInputMode) -> Unit,
    onUpdateHostPhoneAudio: (Boolean) -> Unit,
    onClipboardFocus: (Long, Boolean) -> Unit,
    onClipboardSync: (Boolean) -> Unit,
    onToggleVkEditMode: () -> Unit,
    onMoveVkControl: (String, Float, Float) -> Unit,
    onVkWheelVector: (Float, Float) -> Unit,
    onToggleExtendedKeyboard: () -> Unit,
    onKeyTap: (Int, Int, Boolean) -> Unit,
    onDockKey: (DockKey) -> Boolean,
    onReleaseDesktopKeys: () -> Unit,
    onPhysicalKey: (Int, Int, Boolean) -> Boolean,
    onSendCtrlAltDel: (hardware: Boolean) -> Unit,
    onSetPrivacyMode: (PrivacyProtectionMode) -> Unit,
    onSelectWallpaper: (WallpaperChoice) -> Unit,
    onImportWallpaper: (List<Uri>) -> Unit,
    onRemovePicture: (WallpaperChoice) -> Unit,
    onSaveWallpaper: () -> Unit,
    onSendText: (String) -> Unit,
    onImeCommit: (String) -> Boolean,
    onTouchpadMove: (Float, Float, Float, Float) -> Unit,
    onTouchpadClick: (Boolean) -> Unit,
    onTouchpadScroll: (Float) -> Unit,
    onViewportTransform: (Float, Float, Float) -> Unit,
    onDisconnect: () -> Unit,
    onAutoUnlock: (Boolean) -> Unit,
    onUnlockPassword: () -> Unit,
    onManualUnlock: () -> Unit,
) {
    val decoderStats by streamEngine.stats.collectAsState()
    val view = androidx.compose.ui.platform.LocalView.current
    val clipboardReady = decoderStats.active && decoderStats.decodedFrames > 0 &&
        session.clipboardPaired && session.device.supportsClipboard && !session.watchOnly &&
        !session.remoteLocked && !session.unlockBusy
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
    val density = LocalDensity.current
    val hostProfile = session.hostProfile
    val pointer = streamEngine.pointer
    val pointerReady by pointer.ready.collectAsState()
    val currentPointer = pointerReady?.takeIf { it.epoch == session.streamEpoch && !session.watchOnly }
    val nativeAvailable = session.nativeTouchEnabled(currentPointer?.nativeAvailable == true)
    val inputMode = hostProfile.inputMode.effective(nativeAvailable)

    val host = session.device.id
    var page by rememberSaveable(host) { mutableStateOf<StreamPage?>(null) }
    var keyboardHeight by remember { mutableIntStateOf(0) }
    val usePlan by rememberSaveable(host) {
        mutableStateOf(session.editingVkLayout || hostProfile.activeVkPresetId != "fps-pro")
    }
    val dualStick by rememberSaveable(host) { mutableStateOf(false) }
    val keyboard = !session.watchOnly && session.extendedKeyboardVisible
    val gaming = !session.watchOnly && !keyboard &&
        (inputMode == TouchInputMode.GamingVkPlan || inputMode == TouchInputMode.VirtualGamepad)
    val editing = gaming && inputMode == TouchInputMode.GamingVkPlan && session.editingVkLayout
    val lifecycleState by LocalLifecycleOwner.current.lifecycle.currentStateFlow.collectAsState()
    // Watch-only streams also stay awake without touch or controller events.
    val keepAwake = decoderStats.active && session.connectionError == null &&
        lifecycleState.isAtLeast(Lifecycle.State.STARTED)
    DisposableEffect(view, keepAwake) {
        val previous = view.keepScreenOn
        if (keepAwake) view.keepScreenOn = true
        onDispose { if (keepAwake) view.keepScreenOn = previous }
    }
    val padEnabled = lifecycleState == Lifecycle.State.RESUMED && LocalWindowInfo.current.isWindowFocused &&
        !session.watchOnly && session.connectionError == null && session.pendingResolution == null &&
        state.activeSheet == null && page == null && !editing
    val pad = streamEngine.gamepad
    val epoch = session.streamEpoch
    val pointerEnabled = padEnabled && currentPointer != null
    val hardwareEnabled = padEnabled && !keyboard && !gaming && !session.remoteLocked && !session.unlockBusy &&
        state.connectingDesktop == null && decoderStats.active && decoderStats.decodedFrames > 0
    val stageFocus = remember(epoch) { FocusRequester() }
    val hardware = remember(epoch) { PhysicalKeyboard(onPhysicalKey) }
    LaunchedEffect(epoch, hardwareEnabled) {
        if (hardwareEnabled) stageFocus.requestFocus()
    }
    DisposableEffect(hardware, hardwareEnabled, view) {
        val manager = if (hardwareEnabled) view.context.getSystemService(InputManager::class.java) else null
        val listener = object : InputManager.InputDeviceListener {
            override fun onInputDeviceRemoved(id: Int) = hardware.reset(id)
            override fun onInputDeviceAdded(id: Int) = Unit
            override fun onInputDeviceChanged(id: Int) = Unit
        }
        manager?.registerInputDeviceListener(listener, null)
        onDispose {
            manager?.unregisterInputDeviceListener(listener)
            hardware.reset()
        }
    }
    val hardwareModifier = if (!hardwareEnabled) Modifier else Modifier
        .focusRequester(stageFocus)
        .onFocusChanged { if (!it.isFocused) hardware.reset() }
        .onPreviewKeyEvent { key ->
            val event = key.nativeKeyEvent
            if (!event.isDesktopInput()) return@onPreviewKeyEvent false
            val flags = event.desktopFlags()
            val down = event.action == android.view.KeyEvent.ACTION_DOWN
            if (down && (event.isCanceled || !view.hasWindowFocus())) return@onPreviewKeyEvent false
            hardware.handle(event.deviceId, event.keyCode, flags, down, event.repeatCount,
                onSecurity = if (session.windowsHost) ({ onSendCtrlAltDel(true) }) else null)
        }.focusable()
    DisposableEffect(pointer, epoch, pointerEnabled, inputMode, keyboard) {
        onDispose { pointer.cancel() }
    }
    DisposableEffect(pad, epoch, padEnabled) {
        if (padEnabled) pad.show(epoch)
        onDispose { if (padEnabled) pad.show(null) }
    }

    fun toggleKeyboard() {
        if (session.watchOnly) return
        if (editing) onToggleVkEditMode()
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

            inputMode == TouchInputMode.DirectTouch || inputMode == TouchInputMode.NativeTouch -> {
                if (!pointerEnabled) Modifier else
                Modifier.pointerInteropFilter { ev ->
                    if (viewport.width <= 0f || viewport.height <= 0f) return@pointerInteropFilter false
                    val actionMasked = ev.actionMasked
                    val actionIdx = ev.actionIndex

                    fun dispatchPointer(idx: Int, touchType: Int) {
                        val x = ev.getX(idx)
                        val y = ev.getY(idx)
                        val (normX, normY) = AuroraNative.mapPointer(viewport, x, y)
                        val id = ev.getPointerId(idx)
                        if (inputMode == TouchInputMode.DirectTouch) {
                            if (touchType != AuroraNative.TOUCH_EVENT_DOWN || actionMasked == MotionEvent.ACTION_DOWN)
                                pointer.direct(epoch, touchType, id, normX, normY)
                            return
                        }
                        val pressure = ev.getPressure(idx).coerceIn(0f, 1f)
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
                            pointer.nativeContact(epoch, touchType, id, normX, normY, pressure, penTool, buttons, tiltDeg)
                        } else {
                            pointer.nativeContact(epoch, touchType, id, normX, normY, pressure)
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
                            pointer.cancel()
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
                .then(hardwareModifier)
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
                                    streamEngine.outputDisplay = display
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
                        drawPath(pointerPath, color = AuroraColors.White)
                        drawPath(pointerPath, color = AuroraColors.CursorOutline, style = Stroke(width = 1.4.dp.toPx()))
                    }
                }
            }

            // Decoders can restart during a display switch or transport recovery.
            // Only an explicit connection owns a startup stage.
            val pending = state.connectingDesktop
            if (pending != null || session.connectionError != null) {
                ConnectionStatus(pending?.name ?: session.device.name, pending?.stage.orEmpty(),
                    session.connectionError, onDisconnect)
            }
        }

        // Apply animated IME/system insets only to the controls. Never shrink
        // the SurfaceView or change its pointer mapping when the IME opens.
        StreamControlsLayer {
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
                    key(epoch, padEnabled, dualStick) {
                        DisposableEffect(pad) {
                            onDispose { pad.touch(epoch, PadState()) }
                        }
                        StreamGamepad(dualStick) { flags, lt, rt, lx, ly, rx, ry ->
                            if (padEnabled) pad.touch(epoch, PadState(flags, lt, rt, lx, ly, rx, ry))
                        }
                    }
                }
            }
            if (keyboard && page == null) {
                StreamKeyboard(
                    modifier = Modifier.align(Alignment.BottomCenter).onSizeChanged { keyboardHeight = it.height },
                    session = session,
                    onDockKey = onDockKey,
                    onRelease = onReleaseDesktopKeys,
                    imeAllowed = padEnabled && !session.remoteLocked && !session.unlockBusy &&
                        state.connectingDesktop == null,
                    onImeCommit = onImeCommit,
                    onCollapse = ::toggleKeyboard,
                )
            }
            StreamOrb(
                visible = page == null,
                game = gaming,
                keyboardHeight = if (keyboard) keyboardHeight else 0,
                onOpen = {
                    if (keyboard) toggleKeyboard()
                    page = StreamPage.Home
                },
            )
            if (page == null && !keyboard && !session.watchOnly && session.remoteLocked &&
                hostProfile.hasSavedPassword && (!hostProfile.autoUnlockEnabled || session.unlockRetryNeeded || session.unlockBusy)) {
                Row(
                    Modifier.align(Alignment.BottomCenter).padding(bottom = 18.dp)
                        .clip(RoundedCornerShape(50))
                        .background(AuroraColors.White)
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

        val sampling = (page == StreamPage.Home || page == StreamPage.Stats) &&
            decoderStats.active && streamEngine.sessionRunning
        var sample by remember(session.streamEpoch, sampling) { mutableStateOf<AuroraNative.ReceiveStats?>(null) }
        val latency = sample?.rttMs?.let { "$it ms" } ?: "—"
        var path by remember(session.streamEpoch, sampling, session.metrics.routeKind, session.controlHost) {
            mutableStateOf(streamPathBadge(session.metrics.routeKind, session.controlHost))
        }
        LaunchedEffect(session.streamEpoch, sampling, session.metrics.routeKind, session.controlHost) {
            while (sampling && streamEngine.sessionRunning) {
                sample = withContext(Dispatchers.Default) { AuroraNative.getReceiveStats() }
                path = streamPathBadge(session.metrics.routeKind, session.controlHost) {
                    AuroraNative.pathLabel(null, 0, android.os.SystemClock.elapsedRealtime())
                }
                delay(1000)
            }
        }
        StreamDrawer(page, onBack = ::back, onClose = { page = null }) { current ->
            when (current) {
                StreamPage.Home -> StreamMenu(session, latency, inputMode, { page = it }, ::toggleKeyboard, onDisconnect)
                StreamPage.Stats -> PerformanceDetails(
                    path, session, sample,
                    if (decoderStats.decodedFrames > 0L) decoderStats.codecFamily else "—",
                )
                StreamPage.Video -> VideoSettings(
                    session, onSelectDisplay, onAddDisplay, onRemoveDisplay, onUpdateHostVideo, onUpdateHostBitrate, onAdaptiveBitrate,
                )
                StreamPage.Input -> InputSettings(
                    session, nativeAvailable = nativeAvailable, onMode = onUpdateHostInputMode,
                    clipboardReady = clipboardReady, onClipboardSync = onClipboardSync,
                )
                StreamPage.Audio -> AudioSettings(
                    session, onSessionSafety,
                    onUpdateHostPhoneAudio,
                )
                StreamPage.Wallpaper -> StreamWallpaperEditor(
                    session.device, state, onSelectWallpaper, onImportWallpaper, onRemovePicture, onSaveWallpaper,
                )
                StreamPage.Safety -> {
                    SafetySettings(
                        session, onSessionSafety, onAutoUnlock, onUnlockPassword, onManualUnlock,
                    )
                    PrivacySettings(session, state, onSetPrivacyMode) {
                        onSelectWallpaper(state.savedWallpaper.previewChoice)
                        page = StreamPage.Wallpaper
                    }
                }
                StreamPage.SendText -> StreamTextEntry {
                    onSendText(it)
                    page = null
                }
            }
        }
    }
}


// Union takes the larger bottom inset on each animation frame. Navigation
// bars already covered by the IME must not introduce another gap.
internal fun streamControlInsets(bars: WindowInsets, cutout: WindowInsets, ime: WindowInsets) =
    bars.union(cutout).union(ime)

@Composable
internal fun StreamControlsLayer(
    insets: WindowInsets = streamControlInsets(WindowInsets.systemBars, WindowInsets.displayCutout, WindowInsets.ime),
    content: @Composable BoxScope.() -> Unit,
) {
    Box(Modifier.fillMaxSize().windowInsetsPadding(insets), content = content)
}

@Composable
internal fun LandscapeStreamOrientation() {
    val context = LocalContext.current
    val activity = context as? Activity ?: return
    DisposableEffect(activity) {
        val prevOrientation = activity.requestedOrientation
        val window = activity.window
        val bars = WindowCompat.getInsetsController(window, window.decorView)
        val previousBehavior = bars.systemBarsBehavior
        val types = WindowInsetsCompat.Type.statusBars() or WindowInsetsCompat.Type.navigationBars()
        bars.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        bars.hide(types)
        activity.requestedOrientation = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
        onDispose {
            bars.systemBarsBehavior = previousBehavior
            bars.show(types)
            activity.requestedOrientation = prevOrientation
        }
    }
}

@Composable
internal fun ConnectionStatus(name: String, stage: String, error: String?, onDisconnect: () -> Unit) {
    Column(
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(12.dp),
        modifier = Modifier.padding(24.dp),
    ) {
        if (error == null) {
            CircularProgressIndicator(
                color = AuroraColors.ConnectionSpinner,
                strokeWidth = 2.2.dp,
                modifier = Modifier.size(28.dp),
            )
        }
        Text(
            text = error ?: "正在连接「${name}」",
            color = AuroraColors.ConnectionTitle,
            fontSize = 14.sp,
            fontWeight = if (error == null) FontWeight.SemiBold else FontWeight.Medium,
        )
        if (error == null) {
            Text(
                text = stage,
                modifier = Modifier.semantics { liveRegion = LiveRegionMode.Polite },
                color = AuroraColors.ConnectionDetail,
                fontSize = 12.sp,
            )
        }
        Box(
            modifier = Modifier
                .padding(top = 4.dp)
                .clip(RoundedCornerShape(8.dp))
                .background(AuroraColors.ConnectionCancelFill)
                .clickable(role = Role.Button, onClick = onDisconnect)
                .padding(horizontal = 16.dp, vertical = 7.dp),
        ) {
            Text(text = "取消连接", color = AuroraColors.ConnectionCancelText, fontSize = 12.sp)
        }
    }
}
