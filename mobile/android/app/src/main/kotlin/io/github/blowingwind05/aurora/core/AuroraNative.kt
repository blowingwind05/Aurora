// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.core

import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.UUID
import kotlin.math.atan2
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.truncate

/**
 * Bridge to `libauroracore_jni.so` (which links C17 `libauroracore` + `moonlight-common-c-aurora` + `enet`
 * and dynamically binds Go `libauroratailnet.so`), with byte-identical pure-Kotlin fallbacks for JVM JUnit tests.
 */
object AuroraNative {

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

    private external fun nativeIsTailnetAvailable(): Boolean
    private external fun nativeTailnetInit(rootDir: String, deviceModel: String): String
    private external fun nativeTailnetCall(requestJson: String): String
    private external fun nativeTailnetShutdown()
    private external fun nativeEncodePresenceRequest(nonce16: ByteArray): ByteArray?
    private external fun nativeDecodePresenceReply(
        replyPacket: ByteArray,
        requestPacket: ByteArray,
        localUuidStr: String,
        fallbackAddress: String,
    ): String?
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
    private external fun nativeStartMoonlightSession(
        address: String,
        appVersion: String,
        gfeVersion: String,
        rtspUrl: String,
        serverCodecSupport: Int,
        relayBasePort: Int,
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
    private external fun nativeSendUtf8(text: String): Int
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
    )

    fun encodePresenceRequest(nonce16: ByteArray): ByteArray {
        require(nonce16.size == 16) { "Presence nonce must be 16 bytes" }
        if (jniLoaded) {
            nativeEncodePresenceRequest(nonce16)?.let { return it }
        }
        val pkt = ByteArray(PRESENCE_PACKET_SIZE)
        val magic = "AURORA/PRESENCE/1".encodeToByteArray()
        System.arraycopy(magic, 0, pkt, 0, magic.size)
        pkt[17] = 1
        System.arraycopy(nonce16, 0, pkt, 18, 16)
        return pkt
    }

    fun decodePresenceReply(
        replyPacket: ByteArray,
        requestPacket: ByteArray,
        localUuid: String,
        fallbackAddress: String,
    ): DecodedPresence? {
        if (replyPacket.size != PRESENCE_PACKET_SIZE || requestPacket.size != PRESENCE_PACKET_SIZE) {
            return null
        }
        if (jniLoaded) {
            val raw = nativeDecodePresenceReply(replyPacket, requestPacket, localUuid, fallbackAddress) ?: return null
            val parts = raw.split("|", limit = 4)
            if (parts.size != 4) return null
            return DecodedPresence(parts[0], parts[1], parts[2] == "1", parts[3])
        }
        val magic = "AURORA/PRESENCE/1".encodeToByteArray()
        for (i in magic.indices) {
            if (replyPacket[i] != magic[i] || requestPacket[i] != magic[i]) return null
        }
        if (replyPacket[17].toInt() != 2 || requestPacket[17].toInt() != 1) return null
        for (i in 18 until 34) {
            if (replyPacket[i] != requestPacket[i]) return null
        }
        val guid = replyPacket.copyOfRange(34, 50)
        guid.reverse(0, 4)
        val t4 = guid[4]; guid[4] = guid[5]; guid[5] = t4
        val t6 = guid[6]; guid[6] = guid[7]; guid[7] = t6
        if (guid.all { it.toInt() == 0 }) return null

        val bb = ByteBuffer.wrap(guid).order(ByteOrder.BIG_ENDIAN)
        val parsedUuid = UUID(bb.long, bb.long).toString().lowercase()
        if (parsedUuid == localUuid.lowercase()) return null

        val plat = when (replyPacket[50].toInt()) {
            1 -> "windows"
            2 -> "macOS"
            3 -> "android"
            4 -> "iOS"
            else -> ""
        }
        val hosting = replyPacket[51].toInt() == 1
        var nameLen = 140
        while (nameLen > 0 && replyPacket[52 + nameLen - 1].toInt() == 0) nameLen--
        val nameStr = if (nameLen == 0) fallbackAddress
        else String(replyPacket, 52, nameLen, Charsets.UTF_8).trim().ifEmpty { fallbackAddress }
        return DecodedPresence(parsedUuid, plat, hosting, nameStr)
    }

    fun buildClientProofTranscript(challenge96: ByteArray, clientCertSha256: ByteArray): ByteArray {
        require(challenge96.size == 96 && clientCertSha256.size == 32)
        if (jniLoaded) {
            nativeBuildClientProofTranscript(challenge96, clientCertSha256)?.let { return it }
        }
        val domain = "aurora-client-proof/1\u0000".encodeToByteArray()
        val out = ByteArray(22 + 96 + 32)
        System.arraycopy(domain, 0, out, 0, 22)
        System.arraycopy(challenge96, 0, out, 22, 96)
        System.arraycopy(clientCertSha256, 0, out, 118, 32)
        return out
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
        if (jniLoaded) {
            val r = nativeComputeViewport(stageW, stageH, remoteW, remoteH, zoomScale, panX, panY)
            return ViewportRect(r[0], r[1], r[2], r[3])
        }
        if (stageW <= 0f || stageH <= 0f || remoteW <= 0 || remoteH <= 0) {
            return ViewportRect(0f, 0f, 0f, 0f)
        }
        val z = zoomScale.coerceIn(1f, 4f)
        val remoteAspect = remoteW.toFloat() / remoteH.toFloat()
        val stageAspect = stageW / stageH
        val (baseW, baseH) = if (stageAspect > remoteAspect) {
            (stageH * remoteAspect) to stageH
        } else {
            stageW to (stageW / remoteAspect)
        }
        val w = baseW * z
        val h = baseH * z
        val maxPanX = max(0f, (w - stageW) * 0.5f)
        val maxPanY = max(0f, (h - stageH) * 0.5f)
        val cx = (stageW * 0.5f + panX).coerceIn(stageW * 0.5f - maxPanX, stageW * 0.5f + maxPanX)
        val cy = (stageH * 0.5f + panY).coerceIn(stageH * 0.5f - maxPanY, stageH * 0.5f + maxPanY)
        return ViewportRect(cx - w * 0.5f, cy - h * 0.5f, w, h)
    }

    fun mapDirectTouch(vp: ViewportRect, touchX: Float, touchY: Float): MappedTouch {
        if (jniLoaded) {
            val r = nativeMapDirectTouch(vp.x, vp.y, vp.width, vp.height, touchX, touchY)
            return MappedTouch(r[0] != 0, r[1], r[2])
        }
        if (vp.width <= 0f || vp.height <= 0f) return MappedTouch(false, 0, 0)
        val inside = touchX in vp.x..(vp.x + vp.width) && touchY in vp.y..(vp.y + vp.height)
        val u = ((touchX - vp.x) / vp.width).coerceIn(0f, 1f)
        val v = ((touchY - vp.y) / vp.height).coerceIn(0f, 1f)
        return MappedTouch(inside, (u * 65535f).roundToInt(), (v * 65535f).roundToInt())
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
        if (jniLoaded) nativeGetLaunchQueryParams() else "&corever=1"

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
        listener: MoonlightSessionListener,
    ): Int {
        if (!jniLoaded) return -1
        return nativeStartMoonlightSession(
            address, appVersion, gfeVersion, rtspUrl, serverCodecSupport, relayBasePort,
            width, height, fps, bitrateKbps, clientRefreshX100, supportedFormats,
            hdrEnabled, yuv444Enabled, fullColorRange, surround51, remoteStream,
            riAesKey16, riAesIv16, listener
        )
    }

    fun stopMoonlightSession() {
        if (jniLoaded) nativeStopMoonlightSession()
    }

    fun interruptMoonlightSession() {
        if (jniLoaded) nativeInterruptMoonlightSession()
    }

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
        if (jniLoaded) nativeSendUtf8(text) else 0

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
}
