// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.media

import android.media.MediaCodecInfo
import android.media.MediaCodecInfo.CodecProfileLevel as Profile
import android.media.MediaCodecList
import android.os.Build
import android.view.Display
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.media.AuroraStreamEngine.VideoCodecMime

// MediaCodec consumes a codec family. Both setup and decode units carry the
// full VF; base is the cached result of aurora_video_base_format(full VF).
internal val VideoFormat.mime get() = when (base) {
    AuroraNative.VF_AV1_MAIN8, AuroraNative.VF_AV1_MAIN10 -> VideoCodecMime.AV1
    AuroraNative.VF_H265_MAIN, AuroraNative.VF_H265_MAIN10 -> VideoCodecMime.HEVC
    AuroraNative.VF_H264_MAIN -> VideoCodecMime.AVC
    else -> error("Unsupported base video format")
}

@Suppress("DEPRECATION")
internal fun Display?.supportsHdr10(): Boolean? = runCatching {
    val output = this?.takeIf { it.isValid } ?: return@runCatching null
    val types = if (Build.VERSION.SDK_INT >= 34) output.mode.supportedHdrTypes
        else output.hdrCapabilities?.supportedHdrTypes ?: return@runCatching null
    types.any { it == Display.HdrCapabilities.HDR_TYPE_HDR10 || it == Display.HdrCapabilities.HDR_TYPE_HDR10_PLUS }
}.getOrNull()

// Limit the cache to the last geometry. Never persist failed attempts across devices/sessions.
internal class DecoderCatalog {
    private data class Candidate(val name: String, val hardware: Boolean, val known: Boolean,
                                 val rate: Boolean, val adaptive: Boolean)
    private var size: VideoSize? = null
    private var choices = emptyMap<Int, List<Candidate>>()

    private fun profiles(bit: Int): Set<Int>? = when (bit) {
        AuroraNative.VF_H264_MAIN -> setOf(Profile.AVCProfileMain, Profile.AVCProfileHigh, Profile.AVCProfileHigh444)
        AuroraNative.VF_H264_HIGH8_444 -> setOf(Profile.AVCProfileHigh444)
        AuroraNative.VF_H265_MAIN -> setOf(Profile.HEVCProfileMain, Profile.HEVCProfileMain10)
        AuroraNative.VF_H265_MAIN10 -> setOf(Profile.HEVCProfileMain10, Profile.HEVCProfileMain10HDR10,
            Profile.HEVCProfileMain10HDR10Plus)
        AuroraNative.VF_H265_REXT8_444 -> if (Build.VERSION.SDK_INT >= 37) setOf(Profile.HEVCProfileMain444) else null
        AuroraNative.VF_AV1_MAIN8 -> setOf(Profile.AV1ProfileMain8, Profile.AV1ProfileMain10)
        AuroraNative.VF_AV1_MAIN10 -> setOf(Profile.AV1ProfileMain10, Profile.AV1ProfileMain10HDR10,
            Profile.AV1ProfileMain10HDR10Plus)
        // Android has no public profile constant for every RExt / High variant.
        else -> null
    }

    @Synchronized private fun candidates(target: VideoSize): Map<Int, List<Candidate>> {
        if (target == size) return choices
        val infos = runCatching { MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos.filterNot { it.isEncoder } }
            .getOrNull() ?: return emptyMap()
        val result = mutableMapOf<Int, MutableList<Candidate>>()
        for (info in infos) for (mime in VideoCodecMime.entries) {
            if (info.supportedTypes.none { it.equals(mime.mime, true) }) continue
            val caps = runCatching { info.getCapabilitiesForType(mime.mime) }.getOrNull()
            val fits = runCatching { caps?.videoCapabilities?.isSizeSupported(target.width, target.height) }.getOrNull()
            if (fits == false) continue
            // A published throughput ceiling (often 60/120 fps) is not a format limit.
            val rate = runCatching { caps?.videoCapabilities?.areSizeAndRateSupported(
                target.width, target.height, target.fps.toDouble()) }.getOrNull()
            val hardware = Build.VERSION.SDK_INT < 29 || info.isHardwareAccelerated
            val adaptive = caps?.isFeatureSupported(MediaCodecInfo.CodecCapabilities.FEATURE_AdaptivePlayback) == true
            val reported = caps?.profileLevels.orEmpty()
            for (format in VideoFormat.all.filter { it.mime == mime }) {
                val expected = profiles(format.bit)
                val known = expected != null && reported.isNotEmpty()
                if (known && reported.none { it.profile in expected }) continue
                result.getOrPut(format.bit) { mutableListOf() }.add(
                    Candidate(info.name, hardware, known && fits == true, rate == true, adaptive))
            }
        }
        choices = result.mapValues { (_, list) ->
            list.sortedWith(compareByDescending<Candidate> { it.known }
                .thenByDescending { it.rate }.thenByDescending { it.hardware })
        }
        size = target
        return choices
    }

    fun formats(target: VideoSize): DecoderFormats {
        val options = candidates(target)
        var confirmed = 0
        var possible = 0
        var preferred = 0
        for ((bit, list) in options) {
            possible = possible or bit
            if (list.any { it.known }) confirmed = confirmed or bit
            if (list.any { it.known && it.rate }) preferred = preferred or bit
        }
        return DecoderFormats(possible, confirmed, preferred)
    }

    fun names(target: VideoSize, format: VideoFormat) = candidates(target)[format.bit].orEmpty().map { it.name }
    fun adaptive(target: VideoSize, format: VideoFormat, name: String) =
        candidates(target)[format.bit].orEmpty().any { it.name == name && it.adaptive }
}
