// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.model

import io.github.blowingwind05.aurora.core.AuroraNative

/** Immutable snapshot of the shared preference specs. UI order never determines defaults. */
internal object StreamPreferences {
    val chromaOptions get() = get("chroma").choices.map(String::toInt)
    data class Spec(val scope: Int, val launch: Boolean, val default: String?,
                    val range: IntRange, val choices: List<String>)

    private val rows = AuroraNative.streamPreferences()
    private val specs = rows.takeWhile { it.isNotEmpty() }.associate { row ->
        val fields = row.split('\t')
        fields.first() to Spec(fields[1].toInt(), fields[2] == "1", fields[3].ifEmpty { null },
            fields[4].toInt()..fields[5].toInt(), fields.drop(6))
    }
    operator fun get(key: String) = specs.getValue(key)

    val fpsOptions = get("fps").choices.map(String::toInt).sorted()
    val defaultFps = requireNotNull(get("fps").default).toInt()
    val bitrateRange = get("bitrate").range
    val bitrateSteps = bitrateRange step bitrateRange.first
    val codecs = get("video-codec").choices.map(VideoCodecOption::fromBadgeOrLabel).distinct()
    val defaultCodec = VideoCodecOption.fromBadgeOrLabel(get("video-codec").default)
    val defaultHdr = get("hdr").default == "on"

    fun sharedResolution(key: String?): HostResolutionMode? {
        if (key == null || key !in get("resolution").choices) return null
        val stored = if ('x' in key) key.substringAfter('x') + "p" else key
        return HostResolutionMode.entries.firstOrNull { it.wireKey == stored }
    }

    val resolutions = get("resolution").choices.mapNotNull(::sharedResolution)
    val defaultResolution = requireNotNull(sharedResolution(get("resolution").default))

    private val defaults = rows.drop(specs.size + 1).associate { row ->
        val (resolution, fps, kbps) = row.split('\t')
        (sharedResolution(resolution) to fps.toInt()) to kbps.toInt()
    }

    fun defaultBitrate(mode: HostResolutionMode, fps: Int): Int {
        val preset = mode.takeIf { it in resolutions } ?: defaultResolution
        return defaults.getValue(preset to restoreFps(fps))
    }

    fun restoreFps(saved: Int?) = saved?.takeIf { it in fpsOptions } ?: defaultFps
}

data class VideoDefaults(
    val codec: VideoCodecOption = StreamPreferences.defaultCodec,
    val hdr: Boolean = StreamPreferences.defaultHdr,
)

internal fun Int.chromaText() = when (this) {
    420 -> "4:2:0"
    444 -> "4:4:4"
    else -> error("Unsupported chroma")
}
