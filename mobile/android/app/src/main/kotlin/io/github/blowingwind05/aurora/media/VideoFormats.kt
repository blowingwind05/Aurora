// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.media

import io.github.blowingwind05.aurora.core.AuroraNative

internal data class VideoFormat(val bit: Int, val base: Int, val codec: Int, val hdr: Boolean, val chroma: Int) {
    val plan get() = AuroraNative.VideoPlan(base, codec, hdr, chroma == 444)
    val label get() = when (codec) { 3 -> "AV1"; 2 -> "HEVC"; else -> "H.264" }

    companion object {
        val all by lazy {
            (0..15).mapNotNull { index ->
                val bit = 1 shl index
                AuroraNative.formatDetails(bit)?.let { VideoFormat(bit, it[0], it[1], it[2] != 0, it[3]) }
            }
        }
        val mask by lazy { all.fold(0) { value, f -> value or f.bit } }
        val baseMask by lazy { all.fold(0) { value, f -> value or f.base } }
        fun of(bit: Int) = all.firstOrNull { it.bit == bit }
        fun fromBase(base: Int, chroma: Int) = all.firstOrNull { it.base == base && it.chroma == chroma }
    }
}

// Unknown profiles may be tried, but never displace a confirmed exact match.
internal data class DecoderFormats(
    val possible: Int, val confirmed: Int = possible, val preferred: Int = confirmed,
) {
    // An unavailable display (e.g. while reattaching the Surface) is unknown.
    // Only an explicit lack of HDR10 on the current output rules out HDR.
    fun forDisplay(hdr10: Boolean?): DecoderFormats {
        if (hdr10 != false) return this
        val sdr = VideoFormat.all.filterNot { it.hdr }.fold(0) { bits, format -> bits or format.bit }
        return DecoderFormats(possible and sdr, confirmed and sdr, preferred and sdr)
    }

    fun pick(host: Int, current: Int, hdr: Boolean, chroma: Int, hdrLast: Boolean): VideoFormat? {
        fun choose(mask: Int) = VideoFormat.of(AuroraNative.pickVideoFormat(
            host and possible and mask, current, hdr, chroma, hdrLast))
        var fallback: VideoFormat? = null
        for (mask in intArrayOf(preferred, confirmed, possible)) {
            val candidate = choose(mask) ?: continue
            if (candidate.hdr == hdr && candidate.chroma == chroma) return candidate
            if (fallback == null) fallback = candidate
        }
        return fallback
    }

    fun launch(server: Int, hdr: Boolean, chroma: Int, hdrLast: Boolean): VideoFormat? {
        // No frame barrier exists before launch. Keep unverified 4:4:4 for
        // the reversible configure path once the base stream is visible.
        val remote = if (server == 0) AuroraNative.VF_H264_MAIN else AuroraNative.serverFormats(server)
        val host = remote and (VideoFormat.baseMask or preferred)
        return pick(host, 0, hdr, chroma, hdrLast)
            ?: pick(host, 0, hdr, 420, true)
            ?: pick(host, 0, false, chroma, false)
            ?: pick(host, 0, false, 420, false)
    }
}
