// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import android.content.SharedPreferences
import io.github.blowingwind05.aurora.model.HostResolutionMode
import io.github.blowingwind05.aurora.model.HostStreamProfile
import io.github.blowingwind05.aurora.model.StreamPreferences

internal fun SharedPreferences.savedChroma(hostKey: String): Int? {
    val key = "hp_${hostKey}_yuv444"
    return if (!contains(key)) null else if (getBoolean(key, false)) 444 else 420
}

internal fun SharedPreferences.readHostPicture(hostKey: String): HostStreamProfile {
    val prefix = "hp_${hostKey}_"
    val bitrateKey = "${prefix}bitrate_kbps"
    return HostStreamProfile(
        hostKey = hostKey,
        resolutionMode = HostResolutionMode.fromKey(getString("${prefix}res", StreamPreferences.defaultResolution.wireKey))
            .takeIf { it in StreamPreferences.controlResolutions } ?: HostResolutionMode.FollowHost,
        fps = StreamPreferences.restoreFps(getInt("${prefix}fps", StreamPreferences.defaultFps)),
        bitrateOverrideKbps = if (contains(bitrateKey))
            getInt(bitrateKey, 0).coerceIn(StreamPreferences.bitrateRange) else null,
        yuv444Enabled = savedChroma(hostKey) == 444,
        adaptiveBitrate = getBoolean("${prefix}adaptive_bitrate", true),
    )
}

internal fun SharedPreferences.Editor.writeHostPicture(profile: HostStreamProfile, confirmedChroma: Int?) = apply {
    val prefix = "hp_${profile.hostKey}_"
    putString("${prefix}res", profile.resolutionMode.wireKey)
    putInt("${prefix}fps", profile.fps)
    val bitrateKey = "${prefix}bitrate_kbps"
    profile.bitrateOverrideKbps?.let { putInt(bitrateKey, it) } ?: remove(bitrateKey)
    putBoolean("${prefix}adaptive_bitrate", profile.adaptiveBitrate)
    if (confirmedChroma != null) {
        require(confirmedChroma in StreamPreferences.chromaOptions)
        putBoolean("${prefix}yuv444", confirmedChroma == 444)
    }
}
