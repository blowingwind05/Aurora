// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.media

import io.github.blowingwind05.aurora.diagnostics.TraceLog
import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.media.MediaCodec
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
 * - Surface video via MediaCodec or FFmpeg/EGL for SDR HEVC 4:4:4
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
    private var softwareHandle = 0L
    private val softwareFrames = SoftwareFrames()
    private val hasDecoder get() = videoCodec != null || softwareHandle != 0L
    private val active444Failures = mutableSetOf<String>()
    private var recover444 = false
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
    @Volatile private var gyroManuallyEnabled: Boolean = false

    private val presentedFrames = AtomicLong(0L)
    private var launchGeneration = 0L
    // Accessed under the engine monitor, reset once per transport start.
    private var traceStart = 0L
    private var tracedInput = false
    private var tracedOutput = false
    private var tracedPresentation = false
    private var firstRendered: (() -> Unit)? = null
    private var tracedDecodeFailure = false
    private var tracedStarvation = false
    private var statsLog: kotlinx.coroutines.Job? = null
    private var nativeStart: kotlinx.coroutines.Job? = null
    private var resize = ResizeBarrier()
    private var lastPtsUs = Long.MIN_VALUE
    private data class QueuedFrame(
        val number: Int, val startNs: Long, val hostMs: Float, val hdr: Boolean, val format: VideoFormat,
        var releasedForRender: Boolean = false,
    )
    private val frameNumbers = object : LinkedHashMap<Long, QueuedFrame>() {
        override fun removeEldestEntry(eldest: MutableMap.MutableEntry<Long, QueuedFrame>?): Boolean = size > 64
    }
    private var lastPresentedFormat: VideoFormat? = null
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

    private val catalog = DecoderCatalog()
    @Volatile internal var outputDisplay: android.view.Display? = null
    private var launchFormat: VideoFormat? = null
    private var activeFormat: VideoFormat? = null
    private var inPlace = false
    private var forceRebuild = false
    private var decoderMime: VideoCodecMime? = null
    private var decoderName = ""

    internal fun decoderFormats(width: Int, height: Int, fps: Int) =
        catalog.formats(VideoSize(width, height, fps)).forDisplay(outputDisplay.supportsHdr10())

    fun prepareVideo(plan: AuroraNative.VideoPlan) {
        launchFormat = VideoFormat.fromBase(plan.formats, if (plan.yuv444) 444 else 420)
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
        val targetMime = resize.format?.takeIf { resize.switched }?.mime ?: negotiatedCodec ?: launchFormat?.mime ?: VideoCodecMime.AVC
        val pending = resize.target.takeIf { resize.switched }
        val targetW = pending?.width ?: negotiatedWidth.takeIf { it > 0 } ?: width
        val targetH = pending?.height ?: negotiatedHeight.takeIf { it > 0 } ?: height
        val targetFps = pending?.fps ?: negotiatedFps.takeIf { it > 0 } ?: fps
        val ok = configureVideoDecoder(surface, targetW, targetH, targetFps, targetMime)
        if (ok && sessionRunning) {
            AuroraNative.requestIdrFrame()
        }
        return ok
    }

    private fun configureVideoDecoder(
        surface: Surface,
        width: Int,
        height: Int,
        fps: Int,
        codecMime: VideoCodecMime,
    ): Boolean {
        val target = resize.format?.takeIf { resize.switched } ?: activeFormat ?: launchFormat
        val switching = resize.switched && (resize.format != null || target?.bit == AuroraNative.VF_H265_REXT8_444)
        val candidates = target?.takeIf { it.mime == codecMime }?.let {
            catalog.names(VideoSize(width, height, fps), it)
        }.orEmpty()
        val names = when {
            switching && resize.format == null -> resize.remaining(candidates.filterNot { it in active444Failures })
            switching -> resize.remaining(decoderOrderForSwitch(activeFormat, checkNotNull(target), candidates))
            target?.bit == AuroraNative.VF_H265_REXT8_444 -> candidates.filterNot { it in active444Failures }
            else -> candidates
        }
        // Reserve a replacement before retiring the old instance when hardware
        // capacity permits. Single-instance decoders retry after release.
        val spare = if (videoCodec != null && resize.format != null)
            names.firstOrNull()?.takeUnless { it == SOFTWARE_444 }
                ?.let { runCatching { MediaCodec.createByCodecName(it) }.getOrNull() }
        else null
        releaseVideoDecoderOnly()
        for ((index, name) in names.withIndex()) {
            if (name == SOFTWARE_444) {
                TraceLog.event("video", "configure", "codec" to codecMime.name, "format" to target?.bit,
                    "width" to width, "height" to height, "fps" to fps, "decoder" to name)
                softwareHandle = runCatching { Software444.create(surface, width, height) }
                    .onFailure { TraceLog.fault("video", "configure", it) }.getOrDefault(0L)
                if (softwareHandle != 0L) {
                    decoderStarted(name, codecMime)
                    return true
                }
                TraceLog.event("video", "decoderFailed", "ok" to false, "decoder" to name,
                    "format" to target?.bit, "stage" to "create")
                if (switching) resize.startFailed(name)
                continue
            }
            val decoder = if (index == 0 && spare != null) spare
                else runCatching { MediaCodec.createByCodecName(name) }.getOrNull()
            if (decoder != null && startDecoder(surface, width, height, fps, codecMime, decoder)) return true
            if (switching) resize.startFailed(name)
        }
        if (switching || candidates.isNotEmpty()) return false
        val decoder = runCatching { MediaCodec.createDecoderByType(codecMime.mime) }.getOrNull() ?: return false
        return startDecoder(surface, width, height, fps, codecMime, decoder)
    }

    private fun startDecoder(surface: Surface, width: Int, height: Int, fps: Int,
                             codecMime: VideoCodecMime, codec: MediaCodec): Boolean {
        return runCatching {
            val target = resize.format?.takeIf { resize.switched } ?: activeFormat ?: launchFormat
            TraceLog.event("video", "configure", "codec" to codecMime.name, "format" to target?.bit,
                "width" to width, "height" to height, "fps" to fps,
                "decoder" to codec.name.replace('.', '_').take(48))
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
            codec.configure(format, surface, null, 0)
            // Queuing an output buffer does not prove the Surface displayed it.
            codec.setOnFrameRenderedListener({ source, ptsUs, _ ->
                synchronized(this@AuroraStreamEngine) {
                    if (sessionRunning && source === videoCodec) {
                        notifyFirstRendered()
                        frameNumbers.remove(ptsUs)?.takeIf { it.releasedForRender }?.let { frame ->
                            framePresented(frame.number, frame.format)
                        }
                    }
                }
            }, Handler(Looper.getMainLooper()))
            codec.start()
            videoCodec = codec
            decoderStarted(codec.name, codecMime)
            true
        }.getOrElse {
            TraceLog.fault("video", "configure", it)
            videoCodec = null
            runCatching { codec.release() }
            _stats.value = _stats.value.copy(active = false)
            false
        }
    }

    private fun decoderStarted(name: String, mime: VideoCodecMime) {
        TraceLog.event("video", "decoderStarted", "codec" to mime.name)
        decoderMime = mime
        decoderName = name
        _stats.value = _stats.value.copy(codecName = name, active = true,
            codecFamily = if (resize.format != null) _stats.value.codecFamily else mime.label)
    }

    private fun notifyFirstRendered() {
        if (tracedPresentation) return
        tracedPresentation = true
        val notify = firstRendered
        firstRendered = null
        notify?.invoke()
        TraceLog.event("video", "firstRendered", "ms" to (TraceLog.now() - traceStart))
    }

    private fun framePresented(number: Int, format: VideoFormat) {
        val previous = lastPresentedNumber
        if (previous == null || number - previous > 0) {
            lastPresentedFormat = format
            lastPresentedNumber = number
        }
        resize.presented(number) { generation, presented ->
            AuroraNative.sendDisplayBarrier(generation, presented) == 0
        }
        checkDisplayBarrier()
    }

    fun startRealMoonlightConnection(
        address: String,
        rtspUrl: String,
        platform: String,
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
        mediaPath: Long,
        remoteStream: Boolean = relayBasePort > 0,
        onFirstRendered: (() -> Unit)? = null,
    ) {
        watchOnlySession = watchOnly
        val generation = synchronized(this) {
            lostPlaybackTransport = false
            sessionRunning = true
            active444Failures.clear()
            recover444 = false
            resize = ResizeBarrier()
            prepareVideo(video)
            presentedFrames.set(0L)
            frameNumbers.clear()
            lastPresentedNumber = null
            lastPresentedFormat = null
            pendingDisplay = null
            traceStart = TraceLog.now()
            tracedInput = false
            tracedOutput = false
            tracedPresentation = false
            firstRendered = onFirstRendered
            tracedDecodeFailure = false
            tracedStarvation = false
            pointer.reset()
            ++launchGeneration
        }
        nativeStart = scope.launch {
            val started = TraceLog.now()
            TraceLog.event("stream", "nativeStart", "peer" to TraceLog.peer(address),
                "generation" to generation, "relayBridge" to (relayBasePort > 0), "remote" to remoteStream)
            val result = AuroraNative.startMoonlightSession(
                address = address,
                appVersion = appVersion,
                rtspUrl = rtspUrl,
                serverCodecSupport = serverCodecSupport,
                relayBasePort = relayBasePort,
                mediaPath = mediaPath,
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
            TraceLog.event("stream", "nativeResult", "generation" to generation,
                "code" to result, "ms" to (TraceLog.now() - started))
            // A failed start need not issue onTerminated. Retire only its own pollers.
            synchronized(this@AuroraStreamEngine) {
                if (generation == launchGeneration && sessionRunning) {
                    if (result == 0) {
                        statsLog?.cancel()
                        statsLog = scope.launch {
                            var hadSample = false
                            while (sessionRunning) {
                                kotlinx.coroutines.delay(1000)
                                val sample = AuroraNative.getReceiveStats()
                                if (sample == null) {
                                    if (hadSample) TraceLog.event("stream", "metrics", "error" to "stale")
                                    hadSample = false
                                    continue
                                }
                                hadSample = true
                                TraceLog.event("stream", "metrics", "rttMs" to sample.rttMs,
                                    "fps100" to sample.fpsHundredths, "kbps" to sample.receivedKbps,
                                    "loss100" to sample.lossHundredths, "decodeUs" to sample.decodeUs, "poor" to sample.poor)
                            }
                        }
                    }
                    if (result != 0) {
                        sessionRunning = false
                        releaseSoftware()
                    }
                    else if (!watchOnlySession) pointer.confirm(AuroraNative.nativeTouchAvailable(platform))
                }
            }
        }
    }

    /* --- MoonlightSessionListener Callbacks --- */

    @Synchronized
    override fun onVideoSetup(videoFormat: Int, width: Int, height: Int, fps: Int) {
        resize.decoderLost()
        val actual = VideoFormat.of(videoFormat)
        active444Failures.clear()
        recover444 = false
        activeFormat = actual
        if (actual == null) return
        val mime = actual.mime
        TraceLog.event("video", "negotiated", "codec" to mime.name, "format" to actual.bit,
            "surface" to (attachedSurface != null), "width" to width, "height" to height, "fps" to fps)
        negotiatedCodec = mime
        negotiatedWidth = width
        negotiatedHeight = height
        negotiatedFps = fps
        val surface = attachedSurface ?: return
        if (configureVideoDecoder(surface, width, height, fps, mime)) {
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
        videoFormat: Int,
    ): Int {
        if (!sessionRunning) return -1
        if (!tracedInput) {
            tracedInput = true
            TraceLog.event("video", "firstInput", "ms" to (TraceLog.now() - traceStart),
                "decoder" to hasDecoder, "surface" to (attachedSurface != null), "idr" to isIdr)
        }
        if (attachedSurface == null) return -1
        val next = resize.format
        val actual = VideoFormat.of(videoFormat) ?: return -1
        val current = activeFormat == actual
        if (next == null && !current) return 0
        when (resize.input(frameNumber, isIdr, actual.bit, current)) {
            ResizeBarrier.Input.DROP -> return 0
            ResizeBarrier.Input.NEED_IDR -> return -1
            ResizeBarrier.Input.RESTART -> {
                val target = checkNotNull(resize.target)
                val decoder = videoCodec
                inPlace = !forceRebuild && next != null && decoder != null && decoderMime == next.mime &&
                    catalog.adaptive(target, next, decoderName)
                frameNumbers.clear()
                if (!inPlace && !restartVideo(target, next?.mime ?: negotiatedCodec)) {
                    resize.restartFailed()
                    if (next == null) restoreVideo()
                    return -1
                }
            }
            ResizeBarrier.Input.ACCEPT -> Unit
        }
        if (recover444 && !resize.switched) {
            if (!isIdr) return -1
            recover444 = false
            if (!restoreVideo()) return -1
        }
        if (decoderMime != actual.mime) return -1
        if (resize.stalled(frameNumber)) {
            retryFormat(actual, "stall")
            return -1
        }
        if (softwareHandle != 0L) {
            return decodeSoftware(annexBData, frameNumber, hostLatencyTenthMs / 10f, actual)
        }
        val codec = videoCodec ?: return -1
        var failedOutput = false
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
                val frame = QueuedFrame(frameNumber, System.nanoTime(), hostLatencyTenthMs / 10f, hdrActive, actual)
                codec.queueInputBuffer(inIdx, 0, annexBData.size, ptsUs, 0)
                frameNumbers[ptsUs] = frame
            } else if (!tracedStarvation) {
                tracedStarvation = true
                TraceLog.event("video", "inputUnavailable", "ms" to (TraceLog.now() - traceStart))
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
                    if (resize.switched && info.presentationTimeUs !in frameNumbers) {
                        codec.releaseOutputBuffer(outIdx, false)
                        continue
                    }
                    if (resize.switched && target != null && !matchesOutput(codec, outIdx, target)) {
                        codec.releaseOutputBuffer(outIdx, false)
                        failedOutput = true
                        return@runCatching -1
                    }
                    // Keep the frame number until the Surface reports actual presentation.
                    frameNumbers[info.presentationTimeUs]?.let { frame ->
                        frame.releasedForRender = true
                        recordDecode(endNs - frame.startNs, frame.hostMs, frame.hdr)
                    }
                }
                if (render) traceOutput()
                codec.releaseOutputBuffer(outIdx, render)
            }
            if (inIdx >= 0) 0 else -1
        }.onFailure {
            failedOutput = true
            if (!tracedDecodeFailure) {
                tracedDecodeFailure = true
                TraceLog.fault("video", "decode", it)
            }
        }.getOrDefault(-1)
        // A busy input queue only needs another IDR.
        if (failedOutput) decoderError(actual)
        else if (result != 0 && resize.switched && next == null) resize.decoderLost()
        return result
    }

    private fun decodeSoftware(data: ByteArray, number: Int, hostMs: Float, format: VideoFormat): Int {
        if (format.bit != AuroraNative.VF_H265_REXT8_444) return -1
        softwareFrames.queue(number, hostMs)
        val output = try {
            Software444.decode(softwareHandle, data, number)
        } catch (error: Throwable) {
            TraceLog.fault("video", "decode", error)
            -2L
        }
        if (output == -1L) return 0
        if (!softwareFrames.consume(output)) {
            decoderError(format)
            return -1
        }
        recordDecode(System.nanoTime() - softwareFrames.startNs, softwareFrames.hostMs, false)
        traceOutput()
        notifyFirstRendered()
        framePresented(output.toInt(), format)
        return 0
    }

    private fun traceOutput() {
        if (tracedOutput) return
        tracedOutput = true
        TraceLog.event("video", "firstOutput", "ms" to (TraceLog.now() - traceStart))
    }

    private fun recordDecode(elapsedNs: Long, hostMs: Float, hdr: Boolean) {
        val us = (elapsedNs / 1_000L).coerceIn(0L, Int.MAX_VALUE.toLong()).toInt()
        AuroraNative.videoDecoded(us)
        _stats.value = _stats.value.copy(
            decodedFrames = presentedFrames.incrementAndGet(),
            lastDecodeMs = us / 1_000f,
            hostLatencyMs = hostMs,
            hdrActive = if (resize.format == null) hdr else _stats.value.hdrActive,
        )
    }

    private fun decoderError(format: VideoFormat) {
        when {
            resize.switched && (resize.format != null || format.bit == AuroraNative.VF_H265_REXT8_444) ->
                retryFormat(format, "decode")
            resize.switched -> resize.decoderLost()
            format.bit == AuroraNative.VF_H265_REXT8_444 -> {
                // Direct launch or failure after a committed switch. Rebuild
                // only at an IDR, retaining the negotiated wire format.
                active444Failures.add(decoderName)
                recover444 = true
                TraceLog.event("video", "decoderFailed", "ok" to false, "format" to format.bit,
                    "decoder" to decoderName.replace('.', '_').take(48), "stage" to "decode")
                releaseVideoDecoderOnly()
            }
        }
    }

    private fun retryFormat(format: VideoFormat, reason: String) {
        val name = decoderName
        forceRebuild = true
        frameNumbers.clear()
        val names = catalog.names(checkNotNull(resize.target), format)
        resize.decoderFailed(name, inPlace, if (resize.format == null) names.filterNot { it in active444Failures } else names)
        TraceLog.event("video", "decoderFailed", "ok" to false, "decoder" to name.replace('.', '_').take(48),
            "format" to format.bit, "stage" to reason, "adaptive" to inPlace, "retry" to !resize.rejected)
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
        }.onSuccess {
            TraceLog.event("audio", "ready", "rate" to sampleRate, "channels" to channels)
        }.onFailure { TraceLog.fault("audio", "setup", it) }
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
        TraceLog.event("stream", "stage", "stage" to stage, "code" to errorCode, "completed" to completed)
        _stats.value = _stats.value.copy(
            stageText = if (errorCode != 0) "$stageName 失败 ($errorCode)" else stageName
        )
    }

    override fun onTerminated(errorCode: Int) {
        synchronized(this) {
            // Stop requests clear sessionRunning before entering native teardown.
            if (!sessionRunning) return
            TraceLog.event("stream", "terminated", "code" to errorCode, "rendered" to tracedPresentation,
                "ms" to (TraceLog.now() - traceStart))
            lostPlaybackTransport = hasRenderedFrame && RoutePolicy.transportLost(errorCode)
            sessionRunning = false
            releaseSoftware()
            statsLog?.cancel()
            pointer.reset()
            gamepad.bind(null)
        }
        _stats.value = _stats.value.copy(active = false, stageText = "连接已断开 ($errorCode)")
    }

    override fun onConnectionStatus(status: Int) {
        TraceLog.event("stream", "status", "code" to status)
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

    @Synchronized
    override fun onHdrMode(enabled: Boolean) {
        if (resize.format == null) _stats.value = _stats.value.copy(hdrActive = enabled)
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

    private fun updatePlaybackGain() {
        audioTrack?.setVolume(if (audioMuted) 0f else 1f)
    }

    fun setWatchOnly(watchOnly: Boolean) {
        if (watchOnly) {
            pointer.reset()
            gamepad.bind(null)
        }
        watchOnlySession = watchOnly
    }

    @Synchronized
    fun confirmCadence(fps: Int) {
        negotiatedFps = fps
    }

    @Synchronized
    fun supports444(width: Int, height: Int, fps: Int): Boolean {
        val active = activeFormat ?: return false
        val bit = VideoFormat.fromBase(active.base, 444)?.bit ?: return false
        return decoderFormats(width, height, fps).confirmed and bit != 0
    }

    @Synchronized
    fun prepareFormat(width: Int, height: Int, fps: Int, bit: Int): Boolean {
        val target = VideoSize(width, height, fps)
        val format = VideoFormat.of(bit) ?: return false
        if (!sessionRunning || attachedSurface?.isValid != true || pendingDisplay != null ||
            catalog.names(target, format).isEmpty() || !resize.prepare(target, format)) return false
        forceRebuild = false
        inPlace = false
        if (AuroraNative.prepareVideoFormat(bit) == 0) return true
        resize.finish(false)
        return false
    }

    @Synchronized
    fun formatFailed() = resize.rejected

    @Synchronized
    fun hasPresentedFormat(bit: Int): Boolean {
        return hasRenderedFrame && activeFormat?.bit == bit && lastPresentedFormat?.bit == bit
    }

    @Synchronized
    fun prepareResize(width: Int, height: Int, fps: Int): Boolean {
        val target = VideoSize(width, height, fps)
        val mime = negotiatedCodec ?: return false
        if (!sessionRunning || attachedSurface?.isValid != true || pendingDisplay != null ||
            resize.target != null || !target.valid()) return false
        if (softwareHandle != 0L) return resize.prepare(target)
        val codec = videoCodec ?: return false
        // Probe the active decoder without taking the Surface away from the old stream.
        val supported = runCatching {
            codec.codecInfo.getCapabilitiesForType(mime.mime).videoCapabilities
                ?.isSizeSupported(width, height)
        }.getOrNull()
        return supported != false && resize.prepare(target)
    }

    @Synchronized
    fun armResize(generation: Int, firstFrame: Long, width: Int, height: Int, fps: Int) {
        if (sessionRunning && resize.arm(generation, firstFrame, VideoSize(width, height, fps))) {
            val target = resize.format
            if (target != null && AuroraNative.commitVideoFormat(target.bit, firstFrame.toInt()) != 0) {
                resize.restartFailed()
                return
            }
            // The host's first IDR may already have passed while the control reply was in flight.
            AuroraNative.requestIdrFrame()
        }
    }

    private fun restartVideo(size: VideoSize, target: VideoCodecMime? = negotiatedCodec): Boolean {
        val surface = attachedSurface?.takeIf { it.isValid } ?: return false
        val mime = target ?: return false
        return configureVideoDecoder(surface, size.width, size.height, size.fps, mime)
    }

    private fun restoreVideo() = restartVideo(VideoSize(negotiatedWidth, negotiatedHeight, negotiatedFps))

    @Synchronized
    fun finishResize(applied: Boolean): Boolean {
        if (resize.target == null) return false
        val switched = resize.switched || resize.rejected
        val format = resize.format
        val failed444 = if (applied && (format ?: activeFormat)?.bit == AuroraNative.VF_H265_REXT8_444)
            resize.failedNames() else emptySet()
        val confirmed = resize.finish(applied)
        if (!sessionRunning) return false
        if (format != null) AuroraNative.prepareVideoFormat(0)
        if (confirmed != null) {
            if (format != null) {
                active444Failures.clear()
                recover444 = false
                activeFormat = format
                negotiatedCodec = format.mime
                _stats.value = _stats.value.copy(codecFamily = format.label, hdrActive = format.hdr)
            }
            active444Failures.addAll(failed444)
            negotiatedWidth = confirmed.width
            negotiatedHeight = confirmed.height
            negotiatedFps = confirmed.fps
        } else {
            if (switched || !hasDecoder) restoreVideo()
            AuroraNative.requestIdrFrame()
        }
        return confirmed != null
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

    internal val pointer = StreamPointerInput()

    internal fun queueDesktopKey(wireVk: Int, pressed: Boolean, modifiers: Int): Int {
        if (!sessionRunning || watchOnlySession || !AuroraNative.isJniLoaded) return -2
        return AuroraNative.sendKey(wireVk, pressed, modifiers)
    }

    fun sendVirtualKey(vkCode: Int, pressed: Boolean, modifiers: Int = 0) {
        if (watchOnlySession) return
        AuroraNative.sendKey(vkCode, pressed, modifiers)
    }

    internal fun queueDesktopText(text: String): Int {
        if (!sessionRunning || watchOnlySession || !AuroraNative.isJniLoaded) return -2
        return AuroraNative.sendUtf8(text)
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

    internal val gamepad = StreamGamepadInput(
        ready = { sessionRunning && hasRenderedFrame && !watchOnlySession },
        send = { pad ->
            AuroraNative.sendGamepad(0, 1, pad.flags, pad.lt, pad.rt, pad.lx, pad.ly, pad.rx, pad.ry)
        },
    )

    private fun releaseSoftware() {
        val handle = softwareHandle
        if (handle == 0L) return
        softwareHandle = 0L
        softwareFrames.clear()
        runCatching { Software444.destroy(handle) }.onFailure { TraceLog.fault("video", "destroy", it) }
    }

    private fun releaseVideoDecoderOnly() {
        releaseSoftware()
        val old = videoCodec
        videoCodec = null
        frameNumbers.clear()
        lastPresentedNumber = null
        lastPresentedFormat = null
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
        gamepad.bind(null)
        synchronized(this) {
            lostPlaybackTransport = false
            firstRendered = null
            sessionRunning = false
            releaseSoftware()
            statsLog?.cancel()
            pointer.reset()
            resize = ResizeBarrier()
            negotiatedCodec = null
            activeFormat = null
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
