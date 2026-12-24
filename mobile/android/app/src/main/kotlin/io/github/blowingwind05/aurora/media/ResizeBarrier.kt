// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.media

internal data class VideoSize(val width: Int, val height: Int, val fps: Int) {
    fun valid() = width in 2..7680 && width % 2 == 0 &&
        height in 2..4320 && height % 2 == 0 && fps in 30..240

    // MediaCodec crop bounds are inclusive. Coded height may include macroblock padding.
    fun matches(codedWidth: Int, codedHeight: Int, left: Int = 0, top: Int = 0,
                right: Int = codedWidth - 1, bottom: Int = codedHeight - 1) =
        left in 0 until codedWidth && right in left until codedWidth &&
            top in 0 until codedHeight && bottom in top until codedHeight &&
            right - left + 1 == width && bottom - top + 1 == height
}

/** Serialized with the decoder. Signed Int subtraction compares wrapping uint32 serials. */
internal class ResizeBarrier {
    enum class Input { ACCEPT, DROP, NEED_IDR, RESTART }

    var target: VideoSize? = null
        private set
    var format: VideoFormat? = null
        private set
    val rejected get() = failed
    private var generation = 0
    private var first: Int? = null
    private var firstIdr: Int? = null
    private var latest: Int? = null
    private var sent = false
    private var failed = false
    private val failedDecoders = mutableSetOf<String>()
    private var failedAdaptive: String? = null
    var switched = false
        private set

    fun remaining(names: List<String>) = names.filterNot { it in failedDecoders }
        .sortedBy { it == failedAdaptive }

    // An adaptive switch can fail even when the same component works from
    // a clean start. Try that component last, once, from a clean start.
    fun decoderFailed(name: String, inPlace: Boolean, names: List<String>) {
        if (inPlace) failedAdaptive = name else failedDecoders.add(name)
        if (remaining(names).isEmpty()) restartFailed() else decoderLost()
    }

    fun startFailed(name: String) {
        failedDecoders.add(name)
    }

    fun failedNames(): Set<String> = failedDecoders.toSet()

    fun prepare(size: VideoSize, nextFormat: VideoFormat? = null): Boolean {
        if (target != null || !size.valid()) return false
        target = size
        format = nextFormat
        return true
    }

    fun arm(id: Int, frame: Long, size: VideoSize): Boolean {
        if (target != size || failed || first != null || id == 0 || frame !in 0..0xffffffffL ||
            (generation != 0 && id - generation <= 0)) return false
        generation = id
        first = frame.toInt()
        return true
    }

    fun input(number: Int, idr: Boolean, actual: Int = 0, current: Boolean = false): Input {
        // A tagged IDR can beat the authenticated HTTP reply. Do not feed it
        // to the old decoder, or let a later old-format frame cross the fence.
        if (format != null) {
            if (failed) return Input.DROP
            if (first == null) return if (current) Input.ACCEPT else Input.DROP
            if (actual != format?.bit) return Input.DROP
        }
        val boundary = first ?: return Input.ACCEPT
        val previous = latest
        if (number - boundary < 0 || (previous != null && number - previous <= 0)) return Input.DROP
        if (previous == null && !idr) return Input.NEED_IDR
        latest = number
        if (previous != null) return Input.ACCEPT
        firstIdr = number
        switched = true
        return Input.RESTART
    }

    // An adaptive codec may consume the new SPS without producing a frame.
    // Bound each attempt by incoming video, not a sleep on the control path.
    fun stalled(number: Int): Boolean {
        val start = firstIdr ?: return false
        val size = target ?: return false
        return format != null && !sent && number - start >= size.fps
    }

    fun decoderLost() {
        firstIdr = null
        latest = null
    }

    // Keep the transaction reserved until the owner retires it. Subsequent IDRs
    // must not tear down the restored decoder to retry an unsupported configuration.
    fun restartFailed() {
        decoderLost()
        first = null
        switched = false
        failed = true
    }

    // Only called for a matched, size-checked output from the current decoder.
    fun presented(number: Int, send: (Int, Int) -> Boolean) {
        val start = firstIdr ?: return
        val end = latest ?: return
        if (!sent && number - start >= 0 && end - number >= 0) sent = send(generation, number)
    }

    fun finish(applied: Boolean): VideoSize? {
        val confirmed = target.takeIf { applied && sent && !failed }
        target = null
        format = null
        first = null
        decoderLost()
        switched = false
        sent = false
        failed = false
        failedDecoders.clear()
        failedAdaptive = null
        return confirmed
    }
}
