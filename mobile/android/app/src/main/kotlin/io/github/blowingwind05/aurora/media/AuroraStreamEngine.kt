// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.media

import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.media.MediaCodec
import android.media.MediaCodecList
import android.media.MediaFormat
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import android.view.Surface
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.core.RoutePolicy
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import java.nio.ByteBuffer
import java.util.concurrent.atomic.AtomicLong

/**
 * Moonlight + Sunshine-Aurora Streaming Engine for Android:
 * - Driven by upstream `moonlight-common-c-aurora` (`AuroraNative.startMoonlightSession`)
 * - Zero-copy Hardware `MediaCodec` video decoder (`AV1` / `HEVC` / `H.264`, 8-bit & 10-bit HDR10, YUV 4:4:4)
 * - Hardware/OS `MIMETYPE_AUDIO_OPUS` decoder + low-latency `AudioTrack` (`PERFORMANCE_MODE_LOW_LATENCY`)
 * - Haptic Rumble (`VibrationEffect`) + Gyroscope/Accelerometer Motion Aiming (`SensorManager`)
 * - Ordered encrypted `LiSendAuroraDisplayBarrier` virtual display cutover confirmation
 */
class AuroraStreamEngine(context: Context? = null) : AuroraNative.MoonlightSessionListener {

    enum class VideoCodecMime(val mime: String, val label: String) {
        AV1(MediaFormat.MIMETYPE_VIDEO_AV1, "AV1"),
        HEVC(MediaFormat.MIMETYPE_VIDEO_HEVC, "HEVC"),
        AVC(MediaFormat.MIMETYPE_VIDEO_AVC, "H.264"),
    }

    data class DecoderStats(
        val codecName: String = "Hardware Low-Latency",
        val codecFamily: String = "HEVC",
        val decodedFrames: Long = 0L,
        val lastDecodeMs: Float = 1.4f,
        val hostLatencyMs: Float = 2.1f,
        val poorConnection: Boolean = false,
        val hdrActive: Boolean = false,
        val stageText: String = "已就绪",
        val active: Boolean = false,
    )

    private val appContext = context?.applicationContext
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

    @Volatile private var attachedSurface: Surface? = null
    @Volatile private var videoCodec: MediaCodec? = null
    @Volatile private var negotiatedCodec: VideoCodecMime? = null
    @Volatile private var negotiatedWidth: Int = 0
    @Volatile private var negotiatedHeight: Int = 0
    @Volatile private var negotiatedFps: Int = 0
    @Volatile internal var lostPlaybackTransport: Boolean = false
        private set
    @Volatile var sessionRunning: Boolean = false
        private set
    @Volatile private var opusCodec: MediaCodec? = null
    @Volatile private var audioTrack: AudioTrack? = null
    @Volatile private var watchOnlySession: Boolean = false
    @Volatile private var audioMuted: Boolean = false
    @Volatile private var streamGain: Float = 0.8f
    @Volatile private var gyroManuallyEnabled: Boolean = false

    private val presentedFrames = AtomicLong(0L)
    private var launchGeneration = 0L
    private var nativeStart: kotlinx.coroutines.Job? = null
    private var resize = ResizeBarrier()
    private var lastPtsUs = Long.MIN_VALUE
    private data class QueuedFrame(
        val number: Int, val startNs: Long, val hostMs: Float, val hdr: Boolean,
        var releasedForRender: Boolean = false,
    )
    private val frameNumbers = object : LinkedHashMap<Long, QueuedFrame>() {
        override fun removeEldestEntry(eldest: MutableMap.MutableEntry<Long, QueuedFrame>?): Boolean = size > 64
    }
    @Volatile private var lastPresentedNumber: Int? = null
    internal val hasRenderedFrame get() = lastPresentedNumber != null
    private var pendingDisplay: Pair<Int, Int>? = null

    private val _stats = MutableStateFlow(DecoderStats())
    val stats: StateFlow<DecoderStats> = _stats.asStateFlow()

    private val sensorManager = appContext?.getSystemService(Context.SENSOR_SERVICE) as? SensorManager
    private var gyroRegistered = false

    private val sensorListener = object : SensorEventListener {
        override fun onSensorChanged(event: SensorEvent) {
            if (watchOnlySession) return
            when (event.sensor.type) {
                Sensor.TYPE_GYROSCOPE -> {
                    val radToDeg = 57.29578f
                    AuroraNative.sendGamepadMotion(
                        0,
                        AuroraNative.MOTION_TYPE_GYRO,
                        event.values[0] * radToDeg,
                        event.values[1] * radToDeg,
                        event.values[2] * radToDeg,
                    )
                }
                Sensor.TYPE_ACCELEROMETER -> {
                    AuroraNative.sendGamepadMotion(
                        0,
                        AuroraNative.MOTION_TYPE_ACCEL,
                        event.values[0],
                        event.values[1],
                        event.values[2],
                    )
                }
            }
        }

        override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) = Unit
    }

    companion object {
        fun detectHardwareCodecs(): Pair<Boolean, Boolean> {
            val infos = runCatching { MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos }.getOrNull().orEmpty()
            fun hasHw(mime: String): Boolean = infos.any { info ->
                !info.isEncoder &&
                    (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q || info.isHardwareAccelerated) &&
                    info.supportedTypes.any { it.equals(mime, ignoreCase = true) }
            }
            return hasHw(MediaFormat.MIMETYPE_VIDEO_AV1) to hasHw(MediaFormat.MIMETYPE_VIDEO_HEVC)
        }

    }

    @Volatile private var launchCodec = VideoCodecMime.AVC

    fun prepareVideo(plan: AuroraNative.VideoPlan) {
        launchCodec = when (plan.codec) {
            3 -> VideoCodecMime.AV1
            2 -> VideoCodecMime.HEVC
            else -> VideoCodecMime.AVC
        }
    }

    @Synchronized
    fun attachVideoSurface(
        surface: Surface,
        width: Int,
        height: Int,
        fps: Int,
    ): Boolean {
        attachedSurface = surface
        resize.decoderLost()
        val targetMime = negotiatedCodec ?: launchCodec
        val pending = resize.target.takeIf { resize.switched }
        val targetW = pending?.width ?: negotiatedWidth.takeIf { it > 0 } ?: width
        val targetH = pending?.height ?: negotiatedHeight.takeIf { it > 0 } ?: height
        val targetFps = pending?.fps ?: negotiatedFps.takeIf { it > 0 } ?: fps
        val ok = configureHardwareVideoDecoder(surface, targetW, targetH, targetFps, targetMime)
        if (ok && sessionRunning) {
            AuroraNative.requestIdrFrame()
        }
        return ok
    }

    private fun configureHardwareVideoDecoder(
        surface: Surface,
        width: Int,
        height: Int,
        fps: Int,
        codecMime: VideoCodecMime,
    ): Boolean {
        releaseVideoDecoderOnly()
        var creating: MediaCodec? = null
        return runCatching {
            val format = MediaFormat.createVideoFormat(codecMime.mime, width, height).apply {
                setInteger(MediaFormat.KEY_FRAME_RATE, fps)
                setInteger(MediaFormat.KEY_PRIORITY, 0)
                setInteger(MediaFormat.KEY_OPERATING_RATE, Short.MAX_VALUE.toInt())
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                    setInteger(MediaFormat.KEY_LOW_LATENCY, 1)
                }
                setInteger("vendor.qti-ext-dec-low-latency.enable", 1)
                setInteger("vendor.hisi-ext-low-latency-video-dec.video-scene-for-low-latency-req", 1)
                setInteger("vendor.hisi-ext-low-latency-video-dec.video-scene-for-low-latency", -1)
                setInteger("vendor.rtc-ext-dec-low-latency.enable", 1)
                setInteger("vendor.mtk.venc.ull", 1)
            }
            val codec = MediaCodec.createDecoderByType(codecMime.mime)
            creating = codec
            codec.configure(format, surface, null, 0)
            // Queuing an output buffer does not prove the Surface displayed it.
            codec.setOnFrameRenderedListener({ source, ptsUs, _ ->
                synchronized(this@AuroraStreamEngine) {
                    if (sessionRunning && source === videoCodec) {
                        frameNumbers.remove(ptsUs)?.takeIf { it.releasedForRender }?.let { frame ->
                            val number = frame.number
                            val previous = lastPresentedNumber
                            if (previous == null || number - previous > 0) lastPresentedNumber = number
                            resize.presented(number) { generation, presented ->
                                AuroraNative.sendDisplayBarrier(generation, presented) == 0
                            }
                            checkDisplayBarrier()
                        }
                    }
                }
            }, Handler(Looper.getMainLooper()))
            codec.start()
            videoCodec = codec
            _stats.value = _stats.value.copy(
                codecName = codec.name,
                codecFamily = codecMime.label,
                active = true,
            )
            true
        }.getOrElse {
            videoCodec = null
            runCatching { creating?.release() }
            _stats.value = _stats.value.copy(active = false)
            false
        }
    }

    fun startRealMoonlightConnection(
        address: String,
        rtspUrl: String,
        appVersion: String = "7.1.431.-1",
        serverCodecSupport: Int = 0x30301,
        relayBasePort: Int = 0,
        width: Int,
        height: Int,
        fps: Int,
        bitrateKbps: Int,
        video: AuroraNative.VideoPlan,
        surround51: Boolean = false,
        watchOnly: Boolean = false,
        riAesKey16: ByteArray,
        riAesIv16: ByteArray,
        remoteStream: Boolean = relayBasePort > 0,
    ) {
        watchOnlySession = watchOnly
        val generation = synchronized(this) {
            lostPlaybackTransport = false
            sessionRunning = true
            resize = ResizeBarrier()
            presentedFrames.set(0L)
            frameNumbers.clear()
            lastPresentedNumber = null
            pendingDisplay = null
            ++launchGeneration
        }
        nativeStart = scope.launch {
            val result = AuroraNative.startMoonlightSession(
                address = address,
                appVersion = appVersion,
                rtspUrl = rtspUrl,
                serverCodecSupport = serverCodecSupport,
                relayBasePort = relayBasePort,
                width = width,
                height = height,
                fps = fps,
                bitrateKbps = bitrateKbps,
                supportedFormats = video.formats,
                hdrEnabled = video.hdr,
                yuv444Enabled = video.yuv444,
                surround51 = surround51,
                remoteStream = remoteStream,
                riAesKey16 = riAesKey16,
                riAesIv16 = riAesIv16,
                listener = this@AuroraStreamEngine,
            )
            // A failed start need not issue onTerminated. Retire only its own pollers.
            if (result != 0) synchronized(this@AuroraStreamEngine) {
                if (generation == launchGeneration) sessionRunning = false
            }
        }
    }

    /* --- MoonlightSessionListener Callbacks --- */

    @Synchronized
    override fun onVideoSetup(videoFormat: Int, width: Int, height: Int, fps: Int) {
        resize.decoderLost()
        val mime = when {
            (videoFormat and 0xF000) != 0 -> VideoCodecMime.AV1
            (videoFormat and 0x0F00) != 0 -> VideoCodecMime.HEVC
            else -> VideoCodecMime.AVC
        }
        negotiatedCodec = mime
        negotiatedWidth = width
        negotiatedHeight = height
        negotiatedFps = fps
        val surface = attachedSurface ?: return
        if (configureHardwareVideoDecoder(surface, width, height, fps, mime)) {
            AuroraNative.requestIdrFrame()
        }
    }

    @Synchronized
    override fun onVideoFrame(
        annexBData: ByteArray,
        frameNumber: Int,
        isIdr: Boolean,
        ptsMs: Long,
        hostLatencyTenthMs: Int,
        hdrActive: Boolean,
    ): Int {
        if (!sessionRunning) return -1
        if (attachedSurface == null && videoCodec == null) return -1
        when (resize.input(frameNumber, isIdr)) {
            ResizeBarrier.Input.DROP -> return 0
            ResizeBarrier.Input.NEED_IDR -> return -1
            ResizeBarrier.Input.RESTART -> {
                val target = checkNotNull(resize.target)
                if (!restartVideo(target)) {
                    resize.restartFailed()
                    restoreVideo()
                    return -1
                }
            }
            ResizeBarrier.Input.ACCEPT -> Unit
        }
        val codec = videoCodec ?: return -1
        val result = runCatching {
            val inIdx = codec.dequeueInputBuffer(3_000L)
            if (inIdx >= 0) {
                checkNotNull(codec.getInputBuffer(inIdx)).apply {
                    clear()
                    put(annexBData)
                }
                // The bridge supplies milliseconds. Never reuse a callback key for two inputs.
                val ptsUs = maxOf(ptsMs * 1000L, lastPtsUs + 1)
                lastPtsUs = ptsUs
                val frame = QueuedFrame(frameNumber, System.nanoTime(), hostLatencyTenthMs / 10f, hdrActive)
                codec.queueInputBuffer(inIdx, 0, annexBData.size, ptsUs, 0)
                frameNumbers[ptsUs] = frame
            }

            // Drain even on input starvation. An output may belong to an earlier input.
            val info = MediaCodec.BufferInfo()
            while (codec === videoCodec && sessionRunning) {
                val outIdx = codec.dequeueOutputBuffer(info, 0L)
                if (outIdx == MediaCodec.INFO_TRY_AGAIN_LATER) break
                if (outIdx < 0) continue // Format or output buffer change.
                val endNs = System.nanoTime()
                val render = info.size > 0 && (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0
                if (render) {
                    if (codec !== videoCodec || !sessionRunning) return@runCatching -1
                    val target = resize.target
                    if (resize.switched && target != null && !matchesOutput(codec, outIdx, target)) {
                        codec.releaseOutputBuffer(outIdx, false)
                        return@runCatching -1
                    }
                    // Keep the frame number until the Surface reports actual presentation.
                    frameNumbers[info.presentationTimeUs]?.let { frame ->
                        frame.releasedForRender = true
                        val us = ((endNs - frame.startNs) / 1_000L).coerceIn(0L, Int.MAX_VALUE.toLong()).toInt()
                        AuroraNative.videoDecoded(us)
                        _stats.value = _stats.value.copy(
                            decodedFrames = presentedFrames.incrementAndGet(),
                            lastDecodeMs = us / 1_000f,
                            hostLatencyMs = frame.hostMs,
                            hdrActive = frame.hdr,
                        )
                    }
                }
                codec.releaseOutputBuffer(outIdx, render)
            }
            if (inIdx >= 0) 0 else -1
        }.getOrDefault(-1)
        if (result != 0 && resize.switched) resize.decoderLost()
        return result
    }

    private fun matchesOutput(codec: MediaCodec, index: Int, size: VideoSize): Boolean = runCatching {
        val format = codec.getOutputFormat(index)
        val width = format.getInteger(MediaFormat.KEY_WIDTH)
        val height = format.getInteger(MediaFormat.KEY_HEIGHT)
        if (format.containsKey("crop-left") || format.containsKey("crop-top") ||
            format.containsKey("crop-right") || format.containsKey("crop-bottom")) {
            size.matches(width, height, format.getInteger("crop-left"), format.getInteger("crop-top"),
                format.getInteger("crop-right"), format.getInteger("crop-bottom"))
        } else size.matches(width, height)
    }.getOrDefault(false)

    override fun onAudioSetup(sampleRate: Int, channels: Int, samplesPerFrame: Int, opusHead19: ByteArray) {
        stopAudio()
        if (watchOnlySession) return
        runCatching {
            val channelMask = if (channels > 2) AudioFormat.CHANNEL_OUT_5POINT1 else AudioFormat.CHANNEL_OUT_STEREO
            val minBuf = AudioTrack.getMinBufferSize(
                sampleRate,
                channelMask,
                AudioFormat.ENCODING_PCM_16BIT,
            ).coerceAtLeast(samplesPerFrame * channels * 4)

            val trackBuilder = AudioTrack.Builder()
                .setAudioAttributes(
                    AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_GAME)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                        .build()
                )
                .setAudioFormat(
                    AudioFormat.Builder()
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .setSampleRate(sampleRate)
                        .setChannelMask(channelMask)
                        .build()
                )
                .setBufferSizeInBytes(minBuf)
                .setTransferMode(AudioTrack.MODE_STREAM)
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                trackBuilder.setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
            }
            val track = trackBuilder.build()
            audioTrack = track
            updatePlaybackGain()
            track.play()

            // Configure built-in Android MediaCodec Opus decoder with RFC 7845 OpusHead CSD-0
            val fmt = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_OPUS, sampleRate, channels).apply {
                setByteBuffer("csd-0", ByteBuffer.wrap(opusHead19))
                // 80ms pre-skip=0, seek pre-roll=80ms in nanoseconds (LE64)
                val zero8 = ByteBuffer.allocate(8)
                setByteBuffer("csd-1", zero8)
                setByteBuffer("csd-2", ByteBuffer.allocate(8))
            }
            opusCodec = MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_AUDIO_OPUS).apply {
                configure(fmt, null, null, 0)
                start()
            }
        }
    }

    override fun onAudioOpus(opusPacket: ByteArray) {
        if (audioMuted || watchOnlySession) return
        val decoder = opusCodec ?: return
        val track = audioTrack ?: return
        runCatching {
            val inIdx = decoder.dequeueInputBuffer(0L)
            if (inIdx >= 0) {
                decoder.getInputBuffer(inIdx)?.apply {
                    clear()
                    put(opusPacket)
                }
                decoder.queueInputBuffer(inIdx, 0, opusPacket.size, 0L, 0)
            }
            val info = MediaCodec.BufferInfo()
            var outIdx = decoder.dequeueOutputBuffer(info, 0L)
            while (outIdx >= 0) {
                val outBuf = decoder.getOutputBuffer(outIdx)
                if (outBuf != null && info.size > 0) {
                    track.write(outBuf, info.size, AudioTrack.WRITE_NON_BLOCKING)
                }
                decoder.releaseOutputBuffer(outIdx, false)
                outIdx = decoder.dequeueOutputBuffer(info, 0L)
            }
        }
    }

    override fun onStageEvent(stage: Int, stageName: String, errorCode: Int, completed: Boolean) {
        _stats.value = _stats.value.copy(
            stageText = if (errorCode != 0) "$stageName 失败 ($errorCode)" else stageName
        )
    }

    override fun onTerminated(errorCode: Int) {
        synchronized(this) {
            // Stop requests clear sessionRunning before entering native teardown.
            if (!sessionRunning) return
            lostPlaybackTransport = hasRenderedFrame && RoutePolicy.transportLost(errorCode)
            sessionRunning = false
        }
        _stats.value = _stats.value.copy(active = false, stageText = "连接已断开 ($errorCode)")
    }

    override fun onConnectionStatus(status: Int) {
        _stats.value = _stats.value.copy(poorConnection = status != 0)
    }

    override fun onRumble(controllerNum: Int, lowFreq: Int, highFreq: Int) {
        val ctx = appContext ?: return
        val intensity = ((lowFreq.coerceIn(0, 65535) * 0.65f + highFreq.coerceIn(0, 65535) * 0.35f) / 257f)
            .toInt().coerceIn(0, 255)
        runCatching {
            val vibrator: Vibrator? = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                (ctx.getSystemService(Context.VIBRATOR_MANAGER_SERVICE) as? VibratorManager)?.defaultVibrator
            } else {
                @Suppress("DEPRECATION")
                ctx.getSystemService(Context.VIBRATOR_SERVICE) as? Vibrator
            }
            if (intensity == 0) {
                vibrator?.cancel()
            } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                vibrator?.vibrate(VibrationEffect.createOneShot(60L, intensity))
            }
        }
    }

    override fun onHdrMode(enabled: Boolean) {
        _stats.value = _stats.value.copy(hdrActive = enabled)
    }

    override fun onMotionState(controllerNum: Int, motionType: Int, rateHz: Int) {
        updateGyroRegistration(rateHz > 0 || gyroManuallyEnabled)
    }

    fun setGyroAimingEnabled(enabled: Boolean) {
        gyroManuallyEnabled = enabled
        updateGyroRegistration(enabled)
    }

    private fun updateGyroRegistration(shouldEnable: Boolean) {
        val sm = sensorManager ?: return
        if (shouldEnable && !gyroRegistered) {
            sm.getDefaultSensor(Sensor.TYPE_GYROSCOPE)?.let {
                sm.registerListener(sensorListener, it, SensorManager.SENSOR_DELAY_GAME)
            }
            sm.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)?.let {
                sm.registerListener(sensorListener, it, SensorManager.SENSOR_DELAY_GAME)
            }
            gyroRegistered = true
        } else if (!shouldEnable && gyroRegistered) {
            sm.unregisterListener(sensorListener)
            gyroRegistered = false
        }
    }

    fun setAudioMuted(muted: Boolean) {
        audioMuted = muted
        updatePlaybackGain()
    }

    fun setStreamVolume(percent: Int) {
        streamGain = percent.coerceIn(0, 100) / 100f
        updatePlaybackGain()
    }

    private fun updatePlaybackGain() {
        audioTrack?.setVolume(if (audioMuted) 0f else streamGain)
    }

    fun setWatchOnly(watchOnly: Boolean) {
        watchOnlySession = watchOnly
    }

    @Synchronized
    fun confirmCadence(fps: Int) {
        negotiatedFps = fps
    }

    @Synchronized
    fun prepareResize(width: Int, height: Int, fps: Int): Boolean {
        val target = VideoSize(width, height, fps)
        val codec = videoCodec ?: return false
        val mime = negotiatedCodec ?: return false
        if (!sessionRunning || attachedSurface?.isValid != true || pendingDisplay != null ||
            resize.target != null || !target.valid()) return false
        // Probe the active decoder without taking the Surface away from the old stream.
        val supported = runCatching {
            codec.codecInfo.getCapabilitiesForType(mime.mime).videoCapabilities
                ?.areSizeAndRateSupported(width, height, fps.toDouble()) == true
        }.getOrDefault(false)
        return supported && resize.prepare(target)
    }

    @Synchronized
    fun armResize(generation: Int, firstFrame: Long, width: Int, height: Int, fps: Int) {
        if (sessionRunning && resize.arm(generation, firstFrame, VideoSize(width, height, fps))) {
            // The host's first IDR may already have passed while the control reply was in flight.
            AuroraNative.requestIdrFrame()
        }
    }

    private fun restartVideo(size: VideoSize): Boolean {
        val surface = attachedSurface?.takeIf { it.isValid } ?: return false
        val mime = negotiatedCodec ?: return false
        return configureHardwareVideoDecoder(surface, size.width, size.height, size.fps, mime)
    }

    private fun restoreVideo() = restartVideo(VideoSize(negotiatedWidth, negotiatedHeight, negotiatedFps))

    @Synchronized
    fun finishResize(applied: Boolean) {
        if (resize.target == null) return
        val switched = resize.switched
        val confirmed = resize.finish(applied)
        if (!sessionRunning) return
        if (confirmed != null) {
            negotiatedWidth = confirmed.width
            negotiatedHeight = confirmed.height
            negotiatedFps = confirmed.fps
        } else {
            if (switched || videoCodec == null) restoreVideo()
            AuroraNative.requestIdrFrame()
        }
    }

    fun armDisplaySwitchBarrier(generation: Int, firstFrame: Long) = synchronized(this) {
        if (resize.target != null) return@synchronized
        pendingDisplay = generation to firstFrame.toInt()
        checkDisplayBarrier()
    }

    private fun checkDisplayBarrier() {
        val (generation, firstFrame) = pendingDisplay ?: return
        val current = lastPresentedNumber ?: return
        if (current - firstFrame >= 0 && AuroraNative.sendDisplayBarrier(generation, current) == 0) {
            pendingDisplay = null
        }
    }

    /* --- Real Input Dispatchers to moonlight-common-c --- */

    fun sendRelativeMouse(dx: Int, dy: Int) {
        if (watchOnlySession || (dx == 0 && dy == 0)) return
        AuroraNative.sendMouseMove(dx, dy)
    }

    fun sendMouseButton(button: Int, pressed: Boolean) {
        if (watchOnlySession) return
        AuroraNative.sendMouseButton(pressed, button)
    }

    fun sendHighResScroll(verticalUnits: Int, horizontalUnits: Int = 0) {
        if (watchOnlySession || (verticalUnits == 0 && horizontalUnits == 0)) return
        AuroraNative.sendScrollHighRes(verticalUnits, horizontalUnits)
    }

    fun sendNativeTouch(
        eventType: Int,
        pointerId: Int,
        normX: Float,
        normY: Float,
        pressure: Float = 1f,
        areaMajor: Float = 0.015f,
    ) {
        if (watchOnlySession) return
        AuroraNative.sendTouch(eventType, pointerId, normX, normY, pressure, areaMajor, areaMajor)
    }

    fun sendStylusPen(
        eventType: Int,
        toolType: Int,
        penButtons: Int,
        normX: Float,
        normY: Float,
        pressure: Float,
        tiltDeg: Int,
    ) {
        if (watchOnlySession) return
        AuroraNative.sendPen(
            eventType = eventType,
            toolType = toolType,
            penButtons = penButtons,
            normX = normX,
            normY = normY,
            pressure = pressure,
            tilt = tiltDeg.coerceIn(0, 90),
        )
    }

    fun sendVirtualKey(vkCode: Int, pressed: Boolean, modifiers: Int = 0) {
        if (watchOnlySession) return
        AuroraNative.sendKey(vkCode, pressed, modifiers)
    }

    fun sendKeyCombo(vkCode: Int, modifiers: Int) {
        if (watchOnlySession) return
        AuroraNative.sendKey(vkCode, true, modifiers)
        AuroraNative.sendKey(vkCode, false, modifiers)
    }

    fun sendUtf8Text(text: String) {
        if (watchOnlySession || text.isEmpty()) return
        AuroraNative.sendUtf8(text)
    }

    // Moonlight keyboard packets use the high bit on Windows virtual-key codes.
    internal fun sendKey(vkCode: Int, pressed: Boolean): Boolean =
        sessionRunning && !watchOnlySession && AuroraNative.isJniLoaded &&
            AuroraNative.sendKey(0x8000 or vkCode, pressed) == 0

    internal fun sendUtf8Text(bytes: ByteArray): Boolean =
        sessionRunning && !watchOnlySession && AuroraNative.sendUnlockUtf8(bytes) == 0

    fun sendGamepadState(
        buttonFlags: Int,
        leftTrigger: Int,
        rightTrigger: Int,
        lx: Int,
        ly: Int,
        rx: Int,
        ry: Int,
    ) {
        if (watchOnlySession) return
        AuroraNative.sendGamepad(0, 1, buttonFlags, leftTrigger, rightTrigger, lx, ly, rx, ry)
    }

    private fun releaseVideoDecoderOnly() {
        val old = videoCodec
        videoCodec = null
        frameNumbers.clear()
        lastPresentedNumber = null
        runCatching { old?.stop() }
        runCatching { old?.release() }
    }

    @Synchronized
    fun releaseVideoDecoder() {
        resize.decoderLost()
        attachedSurface = null
        releaseVideoDecoderOnly()
        _stats.value = _stats.value.copy(active = false)
    }

    fun stopAudio() {
        runCatching { opusCodec?.stop() }
        runCatching { opusCodec?.release() }
        opusCodec = null
        runCatching { audioTrack?.stop() }
        runCatching { audioTrack?.release() }
        audioTrack = null
    }

    internal suspend fun stopForHandoff() = kotlinx.coroutines.withContext(Dispatchers.IO) {
        // LiStartConnection can still be negotiating after a first-frame timeout.
        // Drain it before stopping and reusing the process-wide Moonlight listener.
        val start = nativeStart
        if (start?.isActive == true) {
            AuroraNative.interruptMoonlightSession()
            start.join()
        }
        stopSession()
    }

    private val stopping = java.util.concurrent.atomic.AtomicBoolean()

    fun stopSession() {
        if (!stopping.compareAndSet(false, true)) return
        try {
            stopTransport()
        } finally {
            stopping.set(false)
        }
    }

    private fun stopTransport() {
        synchronized(this) {
            lostPlaybackTransport = false
            sessionRunning = false
            resize = ResizeBarrier()
            negotiatedCodec = null
            negotiatedWidth = 0
            negotiatedHeight = 0
            negotiatedFps = 0
        }
        updateGyroRegistration(false)
        AuroraNative.stopMoonlightSession()
        stopAudio()
        _stats.value = DecoderStats()
    }

    fun shutdown() {
        stopSession()
        releaseVideoDecoder()
        scope.cancel()
    }
}
