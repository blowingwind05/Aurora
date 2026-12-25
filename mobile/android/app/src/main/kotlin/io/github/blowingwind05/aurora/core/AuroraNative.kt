// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.core

import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.network.DirectSockets
import io.github.blowingwind05.aurora.network.mediaBinding
import kotlin.math.atan2
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.truncate

/**
 * Bridge to `libauroracore_jni.so` (which links `AuroraMobileBridge`, `AuroraCore` + `moonlight-common-c-aurora` + `enet`
 * and dynamically binds Go `libauroratailnet.so`), with byte-identical pure-Kotlin fallbacks for JVM JUnit tests.
 */
object AuroraNative {
    private external fun unlockValidSecret(bytes: ByteArray): Boolean
    private external fun unlockCreate(verifyDelayMs: Int, focusPollMs: Int, maxFocusPolls: Int, remoteIsWindows: Boolean): Long
    private external fun unlockDestroy(handle: Long)
    private external fun unlockSetRemoteWindows(handle: Long, remoteIsWindows: Boolean)
    private external fun unlockIsIdle(handle: Long): Boolean
    private external fun unlockIsBusy(handle: Long): Boolean
    private external fun unlockStep(handle: Long, event: Int, locked: Boolean, supported: Boolean,
                                    focusSupported: Boolean, passwordFocused: Boolean, sessionStateKnown: Boolean,
                                    queryFailed: Boolean, delivered: Boolean): IntArray

    class Unlock(
        verifyDelayMs: Int = DEFAULT_VERIFY_DELAY_MS,
        focusPollMs: Int = DEFAULT_FOCUS_POLL_MS,
        maxFocusPolls: Int = DEFAULT_MAX_FOCUS_POLLS,
        remoteIsWindows: Boolean = true,
    ) : AutoCloseable {
        enum class Event { RESET, START_AUTO, START_MANUAL, PLAYBACK_LOST, DISABLED, LOCK_REPLY,
            WAKE_SENT, WAKE_ACK, SECRET_SENT, INPUT_ACK, TIMER }
        enum class Action { NONE, QUERY_LOCK, SEND_WAKE, SEND_SECRET, WAIT_TIMER }
        enum class Mode { GENERIC, DIRECT, WINDOWS_FALLBACK }
        enum class Status { NONE, UNLOCKED, NO_FOCUS, UNSUPPORTED, REJECTED, FAILED }
        data class Result(val action: Action, val mode: Mode, val status: Status,
                          val delayMs: Int, val deadlineMs: Int, val finished: Boolean)

        private var handle = unlockCreate(verifyDelayMs, focusPollMs, maxFocusPolls, remoteIsWindows)
        val isIdle get() = unlockIsIdle(checkedHandle())
        val isBusy get() = unlockIsBusy(checkedHandle())
        private fun checkedHandle() = handle.also { check(it != 0L) }

        fun setRemoteWindows(windows: Boolean) = unlockSetRemoteWindows(checkedHandle(), windows)

        fun step(event: Event, locked: Boolean = false, supported: Boolean = false,
                 focusSupported: Boolean = false, passwordFocused: Boolean = false,
                 sessionStateKnown: Boolean = false, queryFailed: Boolean = false,
                 delivered: Boolean = false): Result {
            val raw = unlockStep(checkedHandle(), event.ordinal, locked, supported, focusSupported,
                passwordFocused, sessionStateKnown, queryFailed, delivered)
            return Result(Action.entries[raw[0]], Mode.entries[raw[1]], Status.entries[raw[2]],
                raw[3], raw[4], raw[5] != 0)
        }

        override fun close() {
            if (handle != 0L) unlockDestroy(handle)
            handle = 0L
        }

        companion object {
            const val MAX_SECRET_BYTES = 512
            const val DEFAULT_VERIFY_DELAY_MS = 1600
            const val DEFAULT_FOCUS_POLL_MS = 120
            const val DEFAULT_MAX_FOCUS_POLLS = 20
            const val WAKE_SPACE_VK = 0x20
            const val WAKE_BACKSPACE_VK = 0x08
            const val CTRL_LEFT_VK = 0xA2
            const val KEY_A_VK = 0x41
            const val ENTER_VK = 0x0D
            const val WIN_CLEAR_DELAY_MS = 480L
            const val WIN_TEXT_DELAY_MS = 60L
            const val GENERIC_TEXT_DELAY_MS = 450L
            const val ENTER_DELAY_MS = 80L

            fun validSecret(bytes: ByteArray): Boolean =
                sharedLoaded && bytes.size in 1..MAX_SECRET_BYTES && unlockValidSecret(bytes)

            fun validSecret(text: String): Boolean {
                if (text.length !in 1..MAX_SECRET_BYTES) return false
                val bytes = runCatching { text.encodeToByteArray(throwOnInvalidSequence = true) }
                    .getOrNull() ?: return false
                return try { validSecret(bytes) } finally { bytes.fill(0) }
            }
        }
    }

    object Clipboard {
        const val MAX_BYTES = 256 * 1024

        @JvmStatic private external fun checkOffer(kind: Int, size: Long, textBytes: Long): Boolean
        @JvmStatic private external fun checkImage(width: Int, height: Int): Boolean
        fun validOffer(kind: Int, size: Long, textBytes: Long) = sharedLoaded && checkOffer(kind, size, textBytes)
        fun imageSize(width: Int, height: Int) = sharedLoaded && checkImage(width, height)

        @JvmStatic private external fun validTextBytes(bytes: ByteArray): Boolean

        fun validText(text: String): Boolean =
            text.length <= MAX_BYTES && sharedLoaded && validTextBytes(text.encodeToByteArray(throwOnInvalidSequence = true))
    }

    const val PRESENCE_PORT = 48988
    const val GAMESTREAM_HTTP_PORT = 48989
    const val GAMESTREAM_HTTPS_PORT = 48984
    const val GAMESTREAM_RTSP_PORT = 49010
    const val GAMESTREAM_VIDEO_PORT = 48998
    const val GAMESTREAM_CONTROL_PORT = 48999
    const val GAMESTREAM_AUDIO_PORT = 49000
    const val PAIRING_PORT = 43826
    const val PRESENCE_PACKET_SIZE = 192

    // Video format bitmasks aligned with Limelight.h & Sunshine YUV 4:4:4
    const val VF_H264_MAIN = 0x0001
    const val VF_H264_HIGH8_444 = 0x0004
    const val VF_H265_MAIN = 0x0100
    const val VF_H265_MAIN10 = 0x0200
    const val VF_H265_REXT8_444 = 0x0400
    const val VF_H265_REXT10_444 = 0x0800
    const val VF_AV1_MAIN8 = 0x1000
    const val VF_AV1_MAIN10 = 0x2000
    const val VF_AV1_HIGH8_444 = 0x4000
    const val VF_AV1_HIGH10_444 = 0x8000

    // Touch & Pen constants aligned with Limelight.h
    const val TOUCH_EVENT_HOVER = 0x00
    const val TOUCH_EVENT_DOWN = 0x01
    const val TOUCH_EVENT_UP = 0x02
    const val TOUCH_EVENT_MOVE = 0x03
    const val TOUCH_EVENT_CANCEL = 0x04
    const val TOUCH_EVENT_BUTTON_ONLY = 0x05
    const val TOUCH_EVENT_HOVER_LEAVE = 0x06
    const val TOUCH_EVENT_CANCEL_ALL = 0x07

    const val PEN_TOOL_PEN = 0x01
    const val PEN_TOOL_ERASER = 0x02

    const val MOTION_TYPE_ACCEL = 0x01
    const val MOTION_TYPE_GYRO = 0x02

    // vkplan wheel bitmask
    const val VK_WHEEL_NONE = 0x00
    const val VK_WHEEL_W = 0x01
    const val VK_WHEEL_A = 0x02
    const val VK_WHEEL_S = 0x04
    const val VK_WHEEL_D = 0x08
    const val VK_WHEEL_SPRINT = 0x10

    interface MoonlightSessionListener {
        fun onVideoSetup(videoFormat: Int, width: Int, height: Int, fps: Int)
        fun onVideoFrame(
            annexBData: ByteArray,
            frameNumber: Int,
            isIdr: Boolean,
            ptsMs: Long,
            hostLatencyTenthMs: Int,
            hdrActive: Boolean,
            videoFormat: Int,
        ): Int
        fun onAudioSetup(sampleRate: Int, channels: Int, samplesPerFrame: Int, opusHead19: ByteArray)
        fun onAudioOpus(opusPacket: ByteArray)
        fun onStageEvent(stage: Int, stageName: String, errorCode: Int, completed: Boolean)
        fun onTerminated(errorCode: Int)
        fun onConnectionStatus(status: Int)
        fun onRumble(controllerNum: Int, lowFreq: Int, highFreq: Int)
        fun onHdrMode(enabled: Boolean)
        fun onMotionState(controllerNum: Int, motionType: Int, rateHz: Int)
    }

    private val jniLoaded: Boolean = try {
        System.loadLibrary("auroracore_jni")
        true
    } catch (_: Throwable) {
        false
    }

    val isJniLoaded: Boolean get() = jniLoaded

    // JVM tests use only the portable protocol library, without Android media dependencies.
    private val sharedLoaded = jniLoaded || runCatching { System.loadLibrary("aurora_shared_jni") }.isSuccess

    external fun certificatePin(text: String): ByteArray?
    external fun reportedLockState(known: Boolean, locked: Boolean): Int
    external fun agentRpcVersion(): String
    external fun agentCapabilities(protocol: String, features: Array<String>): BooleanArray?
    external fun agentResult(version: String, matches: Boolean, hasResult: Boolean,
                             resultObject: Boolean, hasError: Boolean, errorObject: Boolean): Boolean
    external fun streamPreferences(): Array<String>
    external fun ratePreview(saved: Int, pending: Int, requested: Int): Int
    external fun rateFinish(pending: Int, requested: Int, confirmed: Int): Int
    external fun rateDebounceMs(): Int
    // Without current, parse the installed version. For a release, slot 4 is AURORA_UPDATE_*.
    external fun parseVersion(data: ByteArray?, current: IntArray? = null,
                              draft: Int = -1, prerelease: Int = -1): IntArray?
    external fun compareVersions(major: Int, minor: Int, patch: Int, revision: Int,
                                 otherMajor: Int, otherMinor: Int, otherPatch: Int, otherRevision: Int): Int
    external fun safetyPlan(snapshot: BooleanArray?, gain: Int, blocked: Int, option: Int,
                            target: Int, values: IntArray): String?
    external fun safetyResponse(option: Int, target: Int, mutation: Boolean, attempt: Int,
                                code: Int, data: ByteArray?): IntArray
    private external fun nativeWallpaperLimits(): IntArray
    val wallpaperLimits: IntArray by lazy { nativeWallpaperLimits() }
    external fun wallpaperQuery(revision: String): String?
    external fun wallpaperValid(bytes: ByteArray, width: Int, height: Int): Boolean
    external fun initialRoute(lan: Boolean, tailnet: Boolean, index: Int): Int
    external fun serverInfoLimit(): Int
    external fun serverInfoFields(): Array<String>
    external fun normalizeServerInfo(fields: Array<String?>, http: Int, https: Int,
                                     numbers: IntArray): Array<String?>?

    external fun grantRequest(): ByteArray?
    external fun grantAccepted(reply: Int): Boolean
    external fun grantTerminal(reply: Int): Boolean
    external fun grantDelayMs(granted: Boolean, elapsedMs: Long): Int
    external fun grantScope(owner: Long, network: ByteArray, host: ByteArray, client: ByteArray): ByteArray?
    external fun grantProof(certificate: ByteArray, signature: ByteArray): ByteArray?
    external fun grantAddresses(frame: ByteArray): ByteArray?
    external fun displayCapabilities(rows: IntArray, selected: Int, pending: Int, generation: Int,
        hasPending: Boolean, invalidFrame: Boolean, select: Boolean, configure: Boolean, fps: Boolean,
        width: Int, height: Int, rate: Int): IntArray?
    external fun beginTopology(state: ByteArray?, previous: Int, off: Boolean, timing: IntArray): ByteArray
    external fun observeTopology(state: ByteArray, rows: IntArray, active: Int, settled: Boolean, select: Boolean): Int
    external fun launchUrl(status: String, resume: Boolean, children: Array<String>): String?
    external fun pickVideoFormat(available: Int, current: Int, hdr: Boolean, chroma: Int, hdrLast: Boolean): Int
    external fun serverFormats(server: Int): Int
    external fun formatDetails(format: Int): IntArray?
    external fun displayQuery(operation: String, id: Int, width: Int, height: Int, fps: Int,
                              chroma: Int, format: Int = 0): Array<String>?
    external fun cadenceFollowup(requested: Int, actual: Int, supported: Boolean): Int
    external fun advanceDisplay(state: IntArray, active: Int, pending: Int, generation: Int, affected: Int,
        frame: Boolean, settled: Boolean, present: Boolean, virtual: Boolean, ready: Boolean, removable: Boolean,
        requestedFps: Int, videoFps: Int, width: Int, height: Int,
        reportedWidth: Int, reportedHeight: Int, failedId: Int)

    private external fun nativeBitratePlan(status: ByteArray, target: Int): String?
    private external fun nativeBitrateReconcile(status: ByteArray, target: Int, reply: ByteArray?, attempt: Int): Int
    private external fun nativeVideoSize(width: Int, height: Int, target: Int): IntArray?

    fun bitratePlan(status: ByteArray, target: Int): String? =
        if (sharedLoaded) nativeBitratePlan(status, target) else null

    fun bitrateReconcile(status: ByteArray, target: Int, reply: ByteArray?, attempt: Int): Int =
        if (sharedLoaded) nativeBitrateReconcile(status, target, reply, attempt) else 0

    fun videoSize(width: Int, height: Int, target: Int): Pair<Int, Int>? =
        if (sharedLoaded) nativeVideoSize(width, height, target)?.let { it[0] to it[1] } else null

    private external fun nativeIsTailnetAvailable(): Boolean
    private external fun nativeTailnetInit(rootDir: String, deviceModel: String): String
    private external fun nativeTailnetCall(requestJson: String): String
    private external fun nativeTailnetShutdown()
    const val LAN_V4 = 1
    const val NODE_STARTING = 1
    const val NODE_LOGIN = 3
    const val NODE_APPROVAL = 4
    const val NODE_CONNECTED = 5

    external fun addressKind(ip: ByteArray): Int
    external fun isPublicIpv6(literal: String): Boolean
    external fun tailnetState(state: String): Int
    external fun lanBroadcast(local: Int, mask: Int): Int
    external fun lanContains(local: Int, mask: Int, peer: Int): Boolean

    private external fun nativeEncodePresenceRequest(nonce16: ByteArray): ByteArray?
    private external fun nativeDecodePresenceReply(
        replyPacket: ByteArray,
        requestPacket: ByteArray,
        localUuidStr: String,
        fallbackAddress: String,
    ): ByteArray?
    private external fun nativeBuildClientProofTranscript(
        challenge96: ByteArray,
        clientCertSha256: ByteArray,
    ): ByteArray?
    private external fun nativeComputeViewport(
        stageW: Float,
        stageH: Float,
        remoteW: Int,
        remoteH: Int,
        zoomScale: Float,
        panX: Float,
        panY: Float,
    ): FloatArray
    private external fun nativeMapDirectTouch(
        vpX: Float,
        vpY: Float,
        vpW: Float,
        vpH: Float,
        touchX: Float,
        touchY: Float,
    ): IntArray
    private external fun nativeTouchpadReset(sensitivity: Float)
    private external fun nativeTouchpadStep(
        deltaDpX: Float,
        deltaDpY: Float,
        dtMs: Float,
        remoteWidth: Int,
        stageWidthDp: Float,
    ): IntArray
    private external fun nativeTouchpadScroll(deltaDpY: Float, naturalScroll: Boolean): Int

    // Moonlight + WOL + vkplan externals
    private external fun nativeGetLaunchQueryParams(): String
    private external fun nativeBuildVideoFormatMask(
        codecPref: Int,
        hdr10: Boolean,
        yuv444: Boolean,
        hwAv1: Boolean,
        hwHevc: Boolean,
    ): Int
    private external fun nativeBuildOpusHead(channels: Int, sampleRate: Int): ByteArray?
    external fun nativeAllowNetwork(path: Long, handle: Long)
    private external fun nativeStreamBindings(): Int
    private external fun nativeStartMoonlightSession(
        address: String,
        appVersion: String,
        gfeVersion: String,
        rtspUrl: String,
        serverCodecSupport: Int,
        relayBasePort: Int,
        mediaPath: Long,
        width: Int,
        height: Int,
        fps: Int,
        bitrateKbps: Int,
        clientRefreshX100: Int,
        supportedFormats: Int,
        hdrEnabled: Boolean,
        yuv444Enabled: Boolean,
        fullColorRange: Boolean,
        surround51: Boolean,
        remoteStream: Boolean,
        riAesKey16: ByteArray,
        riAesIv16: ByteArray,
        listener: MoonlightSessionListener,
    ): Int
    private external fun nativeStopMoonlightSession()
    private external fun nativeInterruptMoonlightSession()
    private external fun nativeRequestIdr()
    external fun nativeTouchAvailable(platform: String): Boolean
    private external fun nativeSendMouseMove(dx: Int, dy: Int): Int
    private external fun nativeSendMousePosition(x: Int, y: Int, refW: Int, refH: Int): Int
    private external fun nativeSendMouseButton(pressed: Boolean, button: Int): Int
    private external fun nativeSendScrollHighRes(vertical: Int, horizontal: Int): Int
    private external fun nativeSendTouch(
        eventType: Int,
        pointerId: Int,
        normX: Float,
        normY: Float,
        pressure: Float,
        areaMajor: Float,
        areaMinor: Float,
        rotation: Int,
    ): Int
    private external fun nativeSendPen(
        eventType: Int,
        toolType: Int,
        penButtons: Int,
        normX: Float,
        normY: Float,
        pressure: Float,
        areaMajor: Float,
        areaMinor: Float,
        rotation: Int,
        tilt: Int,
    ): Int
    private external fun nativeSendKey(vkCode: Int, pressed: Boolean, modifiers: Int, nonNormalized: Boolean): Int
    private external fun nativeSendUtf8(text: ByteArray): Int
    private external fun nativeSendUnlockUtf8(bytes: ByteArray): Int
    private external fun nativeSendGamepad(
        controllerNum: Int,
        activeMask: Int,
        buttonFlags: Int,
        leftTrigger: Int,
        rightTrigger: Int,
        lx: Int,
        ly: Int,
        rx: Int,
        ry: Int,
    ): Int
    private external fun nativeSendGamepadMotion(controllerNum: Int, motionType: Int, x: Float, y: Float, z: Float): Int
    private external fun nativeSendDisplayBarrier(generation: Int, presentedFrame: Int): Int
    private external fun nativeGetRttInfo(): IntArray?
    private external fun nativeAdaptiveTarget(status: ByteArray?, ceilingKbps: Int): Int
    private external fun nativeAdaptiveReset()
    private external fun nativeVideoDecoded(decodeUs: Int)
    private external fun nativePathLabel(value: String?, requestedMs: Long, nowMs: Long): String
    private external fun nativeGetReceiveStats(): IntArray?
    private external fun nativeBuildWolPacket(macStr: String): ByteArray?
    private external fun nativeResolveVkWheel(dxNorm: Float, dyNorm: Float, deadzone: Float, sprintThreshold: Float): Int

    // Pure-Kotlin fallback state for JVM unit tests
    private var fallbackRemX = 0f
    private var fallbackRemY = 0f
    private var fallbackScrollRemY = 0f
    private var fallbackSensitivity = 1.35f

    fun isTailnetAvailable(): Boolean = jniLoaded && runCatching { nativeIsTailnetAvailable() }.getOrDefault(false)

    fun tailnetInit(rootDir: String, deviceModel: String): String {
        if (!jniLoaded) return """{"ok":false,"error":"JNI not loaded"}"""
        return nativeTailnetInit(rootDir, deviceModel)
    }

    fun tailnetCall(requestJson: String): String {
        if (!jniLoaded) return """{"id":null,"ok":false,"result":null,"error":"JNI not loaded"}"""
        return nativeTailnetCall(requestJson)
    }

    fun tailnetShutdown() {
        if (jniLoaded) nativeTailnetShutdown()
    }

    data class DecodedPresence(
        val uuid: String,
        val platform: String,
        val hosting: Boolean,
        val name: String,
        val wallpaperRevision: String,
    )

    fun encodePresenceRequest(nonce16: ByteArray): ByteArray {
        require(nonce16.size == 16) { "Presence nonce must be 16 bytes" }
        return checkNotNull(nativeEncodePresenceRequest(nonce16))
    }

    fun decodePresenceReply(
        replyPacket: ByteArray,
        requestPacket: ByteArray,
        localUuid: String,
        fallbackAddress: String,
    ): DecodedPresence? {
        val raw = nativeDecodePresenceReply(replyPacket, requestPacket, localUuid, fallbackAddress) ?: return null
        // Name is last because it can itself contain '|'.
        val parts = raw.decodeToString().split('|', limit = 5)
        if (parts.size != 5) return null
        return DecodedPresence(parts[0], parts[1], parts[2] == "1", parts[4], parts[3])
    }

    external fun dialProofMessage(nonce: ByteArray): ByteArray?

    fun buildClientProofTranscript(challenge96: ByteArray, clientCertSha256: ByteArray): ByteArray {
        require(challenge96.size == 96 && clientCertSha256.size == 32)
        return checkNotNull(nativeBuildClientProofTranscript(challenge96, clientCertSha256))
    }

    data class ViewportRect(val x: Float, val y: Float, val width: Float, val height: Float)
    data class MappedTouch(val insideVideo: Boolean, val normX: Int, val normY: Int)
    data class MouseDelta(val dx: Int, val dy: Int)

    fun computeViewport(
        stageW: Float,
        stageH: Float,
        remoteW: Int,
        remoteH: Int,
        zoomScale: Float = 1f,
        panX: Float = 0f,
        panY: Float = 0f,
    ): ViewportRect {
        val r = nativeComputeViewport(stageW, stageH, remoteW, remoteH, zoomScale, panX, panY)
        return ViewportRect(r[0], r[1], r[2], r[3])
    }

    private external fun nativeMapPointer(
        x: Float, y: Float, width: Float, height: Float, px: Float, py: Float,
    ): FloatArray

    fun mapPointer(vp: ViewportRect, x: Float, y: Float): FloatArray =
        nativeMapPointer(vp.x, vp.y, vp.width, vp.height, x, y)

    fun mapDirectTouch(vp: ViewportRect, touchX: Float, touchY: Float): MappedTouch {
        val r = nativeMapDirectTouch(vp.x, vp.y, vp.width, vp.height, touchX, touchY)
        return MappedTouch(r[0] != 0, r[1], r[2])
    }

    fun touchpadReset(sensitivity: Float = 1.35f) {
        fallbackSensitivity = sensitivity
        fallbackRemX = 0f
        fallbackRemY = 0f
        fallbackScrollRemY = 0f
        if (jniLoaded) nativeTouchpadReset(sensitivity)
    }

    fun touchpadStep(
        deltaDpX: Float,
        deltaDpY: Float,
        dtMs: Float,
        remoteWidth: Int,
        stageWidthDp: Float,
    ): MouseDelta {
        if (jniLoaded) {
            val r = nativeTouchpadStep(deltaDpX, deltaDpY, dtMs, remoteWidth, stageWidthDp)
            return MouseDelta(r[0], r[1])
        }
        val clampedDt = dtMs.coerceIn(1f, 100f)
        val speed = hypot(deltaDpX, deltaDpY) / clampedDt
        val low = min(speed, 0.85f)
        val hi = max(0f, min(speed, 3.60f) - 0.85f)
        val resScale = if (remoteWidth > 0 && stageWidthDp > 100f) {
            ((remoteWidth / stageWidthDp) * 0.62f).coerceIn(1.15f, 3.2f)
        } else {
            1.6f
        }
        val gain = fallbackSensitivity * resScale * (1f + 0.28f * low + 0.52f * hi)
        val ex = deltaDpX * gain + fallbackRemX
        val ey = deltaDpY * gain + fallbackRemY
        val tx = truncate(ex)
        val ty = truncate(ey)
        fallbackRemX = ex - tx
        fallbackRemY = ey - ty
        return MouseDelta(tx.toInt().coerceIn(-4096, 4096), ty.toInt().coerceIn(-4096, 4096))
    }

    fun touchpadScroll(deltaDpY: Float, naturalScroll: Boolean = true): Int {
        if (jniLoaded) return nativeTouchpadScroll(deltaDpY, naturalScroll)
        val signed = if (naturalScroll) deltaDpY else -deltaDpY
        val exact = signed * 4.5f + fallbackScrollRemY
        val whole = truncate(exact)
        fallbackScrollRemY = exact - whole
        return whole.toInt().coerceIn(-1200, 1200)
    }

    /* --- Moonlight + Sunshine + WOL + vkplan High-Level Wrappers --- */

    fun getLaunchQueryParams(): String =
        if (jniLoaded) nativeGetLaunchQueryParams() else "&corever=1&auroraBatch=1"

    fun buildVideoFormatMask(
        codecPref: Int,
        hdr10: Boolean,
        yuv444: Boolean,
        hwAv1: Boolean,
        hwHevc: Boolean,
    ): Int {
        if (jniLoaded) return nativeBuildVideoFormatMask(codecPref, hdr10, yuv444, hwAv1, hwHevc)
        var mask = 0
        val allowAv1 = hwAv1 && (codecPref == 0 || codecPref == 3)
        val allowHevc = hwHevc && (codecPref == 0 || codecPref == 2 || (codecPref == 3 && !hwAv1))
        val allowH264 = (codecPref == 0 || codecPref == 1 || (!allowAv1 && !allowHevc))
        if (allowH264) {
            mask = mask or VF_H264_MAIN
            if (yuv444) mask = mask or VF_H264_HIGH8_444
        }
        if (allowHevc) {
            mask = mask or VF_H265_MAIN
            if (hdr10) mask = mask or VF_H265_MAIN10
            if (yuv444) {
                mask = mask or VF_H265_REXT8_444
                if (hdr10) mask = mask or VF_H265_REXT10_444
            }
        }
        if (allowAv1) {
            mask = mask or VF_AV1_MAIN8
            if (hdr10) mask = mask or VF_AV1_MAIN10
            if (yuv444) {
                mask = mask or VF_AV1_HIGH8_444
                if (hdr10) mask = mask or VF_AV1_HIGH10_444
            }
        }
        return if (mask != 0) mask else VF_H264_MAIN
    }

    fun buildOpusHead(channels: Int, sampleRate: Int = 48_000): ByteArray {
        if (jniLoaded) nativeBuildOpusHead(channels, sampleRate)?.let { return it }
        val out = ByteArray(19)
        "OpusHead".encodeToByteArray().copyInto(out, 0)
        out[8] = 1
        out[9] = channels.toByte()
        out[12] = (sampleRate and 0xFF).toByte()
        out[13] = ((sampleRate ushr 8) and 0xFF).toByte()
        out[14] = ((sampleRate ushr 16) and 0xFF).toByte()
        out[15] = ((sampleRate ushr 24) and 0xFF).toByte()
        out[18] = if (channels <= 2) 0 else 1
        return out
    }

    fun startMoonlightSession(
        address: String,
        appVersion: String = "7.1.431.-1",
        gfeVersion: String = "3.23.0.74",
        rtspUrl: String = "",
        serverCodecSupport: Int = 0x30301,
        relayBasePort: Int = 0,
        width: Int,
        height: Int,
        fps: Int,
        bitrateKbps: Int,
        clientRefreshX100: Int = fps * 100,
        supportedFormats: Int,
        hdrEnabled: Boolean,
        yuv444Enabled: Boolean,
        fullColorRange: Boolean = true,
        surround51: Boolean = false,
        remoteStream: Boolean = false,
        riAesKey16: ByteArray,
        riAesIv16: ByteArray,
        mediaPath: Long,
        listener: MoonlightSessionListener,
    ): Int {
        if (!jniLoaded) return -1
        val direct = if (relayBasePort == 0) mediaPath else 0L
        DirectSockets.prepareMedia(direct, address, relayBasePort)
        val result = nativeStartMoonlightSession(
            address, appVersion, gfeVersion, rtspUrl, serverCodecSupport, relayBasePort, direct,
            width, height, fps, bitrateKbps, clientRefreshX100, supportedFormats,
            hdrEnabled, yuv444Enabled, fullColorRange, surround51, remoteStream,
            riAesKey16, riAesIv16, listener
        )
        TraceLog.event("network", "media", "binding" to mediaBinding(direct != 0L, nativeStreamBindings()))
        return result
    }

    fun stopMoonlightSession() {
        if (jniLoaded) nativeStopMoonlightSession()
    }

    fun interruptMoonlightSession() {
        if (jniLoaded) nativeInterruptMoonlightSession()
    }

    external fun prepareVideoFormat(format: Int): Int
    external fun commitVideoFormat(format: Int, firstFrame: Int): Int

    fun requestIdrFrame() {
        if (jniLoaded) nativeRequestIdr()
    }

    fun sendMouseMove(dx: Int, dy: Int): Int =
        if (jniLoaded) nativeSendMouseMove(dx, dy) else 0

    fun sendMousePosition(x: Int, y: Int, refW: Int, refH: Int): Int =
        if (jniLoaded) nativeSendMousePosition(x, y, refW, refH) else 0

    fun sendMouseButton(pressed: Boolean, button: Int): Int =
        if (jniLoaded) nativeSendMouseButton(pressed, button) else 0

    fun sendScrollHighRes(vertical: Int, horizontal: Int = 0): Int =
        if (jniLoaded) nativeSendScrollHighRes(vertical, horizontal) else 0

    fun sendTouch(
        eventType: Int,
        pointerId: Int,
        normX: Float,
        normY: Float,
        pressure: Float = 1f,
        areaMajor: Float = 0.01f,
        areaMinor: Float = 0.01f,
        rotation: Int = 0xFFFF,
    ): Int = if (jniLoaded) {
        nativeSendTouch(eventType, pointerId, normX, normY, pressure, areaMajor, areaMinor, rotation)
    } else 0

    fun sendPen(
        eventType: Int,
        toolType: Int,
        penButtons: Int,
        normX: Float,
        normY: Float,
        pressure: Float,
        areaMajor: Float = 0.005f,
        areaMinor: Float = 0.005f,
        rotation: Int = 0xFFFF,
        tilt: Int = 0xFF,
    ): Int = if (jniLoaded) {
        nativeSendPen(eventType, toolType, penButtons, normX, normY, pressure, areaMajor, areaMinor, rotation, tilt)
    } else 0

    fun sendKey(vkCode: Int, pressed: Boolean, modifiers: Int = 0, nonNormalized: Boolean = false): Int =
        if (jniLoaded) nativeSendKey(vkCode, pressed, modifiers, nonNormalized) else 0

    fun sendUtf8(text: String): Int =
        if (jniLoaded) nativeSendUtf8(text.encodeToByteArray()) else -1

    fun sendUnlockUtf8(bytes: ByteArray): Int =
        if (jniLoaded) nativeSendUnlockUtf8(bytes) else -1

    fun sendGamepad(
        controllerNum: Int = 0,
        activeMask: Int = 1,
        buttonFlags: Int,
        leftTrigger: Int,
        rightTrigger: Int,
        lx: Int,
        ly: Int,
        rx: Int,
        ry: Int,
    ): Int = if (jniLoaded) {
        nativeSendGamepad(controllerNum, activeMask, buttonFlags, leftTrigger, rightTrigger, lx, ly, rx, ry)
    } else 0

    fun sendGamepadMotion(controllerNum: Int, motionType: Int, x: Float, y: Float, z: Float): Int =
        if (jniLoaded) nativeSendGamepadMotion(controllerNum, motionType, x, y, z) else 0

    fun sendDisplayBarrier(generation: Int, presentedFrame: Int): Int =
        if (jniLoaded) nativeSendDisplayBarrier(generation, presentedFrame) else 0

    // Portable protocol tests can load shared JNI without the Moonlight engine.
    fun adaptiveTarget(status: ByteArray?, ceilingKbps: Int): Int =
        if (jniLoaded) nativeAdaptiveTarget(status, ceilingKbps) else 0

    fun adaptiveReset() {
        if (jniLoaded) nativeAdaptiveReset()
    }

    fun videoDecoded(decodeUs: Int) {
        if (jniLoaded && decodeUs >= 0) nativeVideoDecoded(decodeUs)
    }

    fun pathLabel(value: String?, requestedMs: Long, nowMs: Long): String =
        if (jniLoaded) nativePathLabel(value, requestedMs, nowMs) else "Tailscale"

    data class ReceiveStats(
        val fpsHundredths: Int, val receivedKbps: Int, val rttMs: Int? = null,
        val lossHundredths: Int? = null, val decodeUs: Int? = null,
        val poor: Boolean = false, val history: List<Int> = emptyList(),
    )

    fun getReceiveStats(): ReceiveStats? {
        if (!jniLoaded) return null
        val sample = nativeGetReceiveStats() ?: return null
        return ReceiveStats(sample[0], sample[1], sample[2].takeIf { it >= 0 },
            sample[3].takeIf { it >= 0 }, sample[4].takeIf { it >= 0 }, sample[5] != 0, sample.drop(6))
    }

    fun getRttInfo(): Pair<Int, Int>? {
        if (!jniLoaded) return null
        val r = nativeGetRttInfo() ?: return null
        return r[0] to r[1]
    }

    fun buildWolMagicPacket(macStr: String): ByteArray? {
        if (jniLoaded) nativeBuildWolPacket(macStr)?.let { return it }
        val clean = macStr.replace(":", "").replace("-", "").replace(" ", "")
        if (clean.length != 12) return null
        val mac = ByteArray(6) { i ->
            clean.substring(i * 2, i * 2 + 2).toIntOrNull(16)?.toByte() ?: return null
        }
        if (mac.all { it.toInt() == 0 }) return null
        val pkt = ByteArray(102)
        for (i in 0 until 6) pkt[i] = 0xFF.toByte()
        for (rep in 0 until 16) mac.copyInto(pkt, 6 + rep * 6)
        return pkt
    }

    fun resolveVkWheel(dxNorm: Float, dyNorm: Float, deadzone: Float = 0.18f, sprintThreshold: Float = 1.15f): Int {
        if (jniLoaded) return nativeResolveVkWheel(dxNorm, dyNorm, deadzone, sprintThreshold)
        val mag = hypot(dxNorm, dyNorm)
        if (mag < deadzone) return VK_WHEEL_NONE
        val deg = atan2(dyNorm, dxNorm) * (180f / Math.PI.toFloat())
        var mask = 0
        if (deg in -157.5f..-22.5f) mask = mask or VK_WHEEL_W
        if (deg in 22.5f..157.5f) mask = mask or VK_WHEEL_S
        if (deg in -67.5f..67.5f) mask = mask or VK_WHEEL_D
        if (deg >= 112.5f || deg <= -112.5f) mask = mask or VK_WHEEL_A
        if (sprintThreshold > deadzone && mag >= sprintThreshold && (mask and VK_WHEEL_W) != 0) {
            mask = mask or VK_WHEEL_SPRINT
        }
        return mask
    }

    external fun privacyAction(mode: Int): String
    external fun privacyBegin(state: LongArray, action: Int, writable: Boolean, displayOff: Boolean): Long
    external fun privacyFinish(state: LongArray, ticket: Long, reply: Int, nowMs: Long): Boolean
    external fun privacyRevoke(state: LongArray)
    external fun privacyHttpMode(status: Int, data: ByteArray?, query: Boolean): Int
    external fun privacyHttpSave(status: Int, length: Int, apply: ByteArray?): Int
    external fun privacyMode(reply: ByteArray): Int
    external fun privacyStyleQuery(presetName: String?, digest: String?): String?
    external fun privacyCrop(width: Int, height: Int, scale: Double, x: Double, y: Double): IntArray?
    external fun privacyAppearanceAction(reset: Boolean): String
    external fun privacySaved(status: Int, length: Int): Boolean

    // Tokens are local to this snapshot. Never join a presence UUID to a server UUID.
    data class PresenceCandidate(
        val identity: String, val host: String?, val mesh: Boolean,
        val live: Boolean, val stream: Boolean,
    )
    data class PresenceRow(val primary: Int, val lan: Int, val mesh: Int, val online: Boolean, val canStream: Boolean)

    private external fun nativeMergePresence(batch: IntArray): IntArray
    private external fun nativeForgetPresence(batch: IntArray, selected: Int): IntArray

    private fun presenceTokens(batch: List<PresenceCandidate>): IntArray {
        val identities = HashMap<String, Int>()
        val hosts = HashMap<String, Int>()
        fun token(keys: MutableMap<String, Int>, value: String?): Int =
            if (value.isNullOrBlank()) 0 else keys.getOrPut(value.lowercase()) { keys.size + 1 }
        val input = IntArray(batch.size * 5)
        batch.forEachIndexed { i, item ->
            input[5 * i] = token(identities, item.identity)
            input[5 * i + 1] = token(hosts, item.host)
            input[5 * i + 2] = item.mesh.compareTo(false)
            input[5 * i + 3] = item.live.compareTo(false)
            input[5 * i + 4] = item.stream.compareTo(false)
        }
        return input
    }

    fun forgetPresence(batch: List<PresenceCandidate>, selected: Int): IntArray =
        nativeForgetPresence(presenceTokens(batch), selected)

    fun mergePresence(batch: List<PresenceCandidate>): List<PresenceRow> {
        if (batch.isEmpty()) return emptyList()
        val rows = nativeMergePresence(presenceTokens(batch))
        return List(rows.size / 5) { i ->
            val p = i * 5
            PresenceRow(rows[p], rows[p + 1], rows[p + 2], rows[p + 3] != 0, rows[p + 4] != 0)
        }
    }
    data class VideoPlan(val formats: Int, val codec: Int, val hdr: Boolean, val yuv444: Boolean)

    private external fun nativeVideoPlan(pref: Int, server: Int, av1: Boolean, hevc: Boolean,
                                         hdr: Boolean, chroma: Boolean): IntArray
    external fun videoFeatures(server: Int): Int
    external fun videoCapture(width: Int, height: Int, target: Int): IntArray?
    external fun launchFields(width: Int, height: Int, fps: Int, hdr: Boolean, chroma: Boolean,
                              muted: Boolean, surround51: Boolean): String?

    fun videoPlan(pref: Int, server: Int, av1: Boolean, hevc: Boolean, hdr: Boolean, chroma: Boolean): VideoPlan {
        val p = nativeVideoPlan(pref, server, av1, hevc, hdr, chroma)
        return VideoPlan(p[0], p[1], p[2] != 0, p[3] != 0)
    }
}
