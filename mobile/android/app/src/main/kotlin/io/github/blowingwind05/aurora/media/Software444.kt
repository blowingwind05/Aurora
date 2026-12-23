// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.media

import android.view.Surface

internal const val SOFTWARE_444 = "FFmpeg_HEVC_444"

// auroracore_jni is loaded by AuroraNative before video setup. Calls are
// serialized by AuroraStreamEngine, including Surface replacement and stop.
internal object Software444 {
    external fun create(surface: Surface, width: Int, height: Int): Long
    external fun decode(handle: Long, data: ByteArray, frameNumber: Int): Long
    external fun destroy(handle: Long)
}

// Keep only metadata, never the compressed access units. Output can lag
// input and unsigned 0xffffffff is a valid frame number, distinct from -1L.
internal class SoftwareFrames {
    private val numbers = LongArray(64) { -1L }
    private val starts = LongArray(64)
    private val latencies = FloatArray(64)

    fun queue(number: Int, hostMs: Float) {
        val index = number and 63
        numbers[index] = number.toLong() and 0xffffffffL
        starts[index] = System.nanoTime()
        latencies[index] = hostMs
    }

    var startNs = 0L
        private set
    var hostMs = 0f
        private set

    fun consume(number: Long): Boolean {
        val index = number.toInt() and 63
        if (number < 0 || numbers[index] != number) return false
        numbers[index] = -1L
        startNs = starts[index]
        hostMs = latencies[index]
        return true
    }

    fun clear() = numbers.fill(-1L)
}
