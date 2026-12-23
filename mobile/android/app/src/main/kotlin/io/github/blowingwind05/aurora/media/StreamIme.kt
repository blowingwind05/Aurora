// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.media

/** One InputConnection. Keep only uncommitted composition, never remote text/history. */
internal class StreamIme(private val output: (String) -> Boolean) {
    var composing = ""
        private set
    private var closed = false

    fun compose(value: String): Boolean {
        if (closed) return false
        composing = value
        return true
    }

    // finishComposingText may also be sent on cancellation, switching or focus loss.
    // Only commitText carries confirmed content. Never flush a spelling/candidate.
    fun finish() = compose("")

    fun commit(value: String): Boolean {
        if (!finish()) return false
        return value.isEmpty() || output(value)
    }

    fun delete(before: Int, after: Int, codePoints: Boolean): Boolean {
        if (closed || before < 0 || after < 0) return false
        if (composing.isNotEmpty()) {
            val text = composing
            val end = if (codePoints) {
                text.offsetByCodePoints(text.length, -before.coerceAtMost(text.codePointCount(0, text.length)))
            } else {
                val index = (text.length - before).coerceAtLeast(0)
                if (index in 1 until text.length && text[index].isLowSurrogate()) index - 1 else index
            }
            composing = text.substring(0, end)
            return true
        }
        // Reject unbounded delete-all requests from an editor with no local history.
        if (before > 64 || after != 0) return false
        return before == 0 || output("\b".repeat(before))
    }

    fun action(value: String): Boolean {
        if (closed) return false
        // During conversion the IME owns the space/enter used to select a candidate.
        return composing.isNotEmpty() || output(value)
    }

    fun close() {
        closed = true
        composing = ""
    }
}
