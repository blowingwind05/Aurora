// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.media

import io.github.blowingwind05.aurora.model.HostPlatform

internal sealed interface DockKey {
    data class Hold(val code: String, val down: Boolean, val selected: Int = 0) : DockKey
    data class Shortcut(val codes: List<String>) : DockKey
}

internal enum class DockResult { Sent, Failed, Lock, Security, Invalid }

internal fun modifierBit(code: String) = when (code) {
    "Ctrl" -> 2
    "Shift" -> 1
    "Alt", "Opt" -> 4
    "Win", "Cmd", "Meta" -> 8
    else -> 0
}

internal fun fnCode(code: String) = when (code) {
    "←" -> "Home"
    "→" -> "End"
    "↑" -> "PgUp"
    "↓" -> "PgDn"
    "Backspace" -> "Del"
    else -> code
}

private val namedKeys = mapOf(
    "Esc" to 27, "PrtSc" to 44, "ScrLk" to 145, "Pause" to 19,
    "Backspace" to 8, "Tab" to 9, "Caps" to 20, "Enter" to 13, "Return" to 13, "Space" to 32,
    "Ins" to 45, "Del" to 46, "Home" to 36, "End" to 35, "PgUp" to 33, "PgDn" to 34,
    "←" to 37, "↑" to 38, "→" to 39, "↓" to 40,
    "`" to 192, "-" to 189, "=" to 187, "[" to 219, "]" to 221, "\\" to 220,
    ";" to 186, "'" to 222, "," to 188, "." to 190, "/" to 191,
) + (1..12).associate { "F$it" to 111 + it }

internal fun dockVk(code: String): Int? =
    code.singleOrNull()?.takeIf { it in 'A'..'Z' || it in '0'..'9' }?.code ?: namedKeys[code]

// Key-up uses the value captured on down, even if Fn or Shift was lifted first.
internal class ComputerKeyState(
    private val mac: Boolean, private val send: (DockKey) -> Boolean, private val release: () -> Unit,
) {
    private data class Press(val code: String, val started: Long, var used: Boolean = false, var sent: Boolean = false)
    private val presses = linkedMapOf<String, Press>()
    private val latched = linkedSetOf<String>()
    var combining = false
        private set
    var caps = false
        private set
    val held get() = presses.keys.toSet()
    val selected get() = latched.toSet()

    fun reset() {
        presses.clear()
        latched.clear()
        combining = false
        caps = false
        release()
    }

    fun switchCombine() {
        val next = !combining
        val wasCaps = caps
        reset()
        combining = next
        caps = wasCaps
    }

    fun down(key: String, now: Long) {
        if (key in presses) return
        val code = if (mac && ("Fn" in latched || "Fn" in presses)) fnCode(key) else key
        val press = Press(code, now)
        presses[key] = press
        if (key == "Fn") return
        if (modifierBit(key) != 0) {
            if (!combining) {
                press.sent = send(DockKey.Hold(key, true))
                if (!press.sent) reset()
            }
            return
        }
        var flags = latched.fold(0) { value, mod -> value or modifierBit(mod) }
        latched.clear()
        for ((mod, held) in presses) {
            if (mod == "Fn") held.used = true
            val bit = modifierBit(mod)
            if (bit == 0) continue
            held.used = true
            flags = flags and bit.inv()
            if (!held.sent) {
                held.sent = send(DockKey.Hold(mod, true))
                if (!held.sent) { reset(); return }
            }
        }
        press.sent = send(DockKey.Hold(code, true, flags))
        if (!press.sent) reset()
        else if (key == "Caps") caps = !caps
    }

    fun up(key: String, now: Long, cancelled: Boolean = false) {
        val press = presses.remove(key) ?: return
        if (press.sent) send(DockKey.Hold(press.code, false))
        if (key != "Fn" && modifierBit(key) == 0) return
        if (cancelled || press.used || !combining && key != "Fn" || combining && now - press.started >= 420) {
            latched.remove(key)
        } else if (!latched.add(key)) latched.remove(key)
    }
}

// Dedicated operations never fall through to ordinary packets, including in an
// edited shortcut containing other keys. Reject invalid input before any down.
internal fun DesktopKeyboard.dispatchDock(event: DockKey, host: HostPlatform): DockResult {
    val codes = when (event) {
        is DockKey.Hold -> listOf(event.code)
        is DockKey.Shortcut -> event.codes
    }
    if (codes.isEmpty() || codes.distinct().size != codes.size) return DockResult.Invalid
    var flags = (event as? DockKey.Hold)?.selected ?: 0
    if (flags !in 0..15) return DockResult.Invalid
    val ordinary = mutableListOf<Int>()
    for (code in codes) {
        val bit = modifierBit(code)
        if (bit != 0) flags = flags or bit
        else ordinary += dockVk(code) ?: return DockResult.Invalid
    }
    if (ordinary.distinct().size != ordinary.size) return DockResult.Invalid
    fun result(ok: Boolean) = if (ok) DockResult.Sent else DockResult.Failed
    if (event is DockKey.Hold) {
        val bit = modifierBit(event.code)
        if (bit != 0) return result(holdModifier(bit, event.down))
        if (!event.down) return result(physicalKey(ordinary.single(), 0, false))
    }
    val mask = flags or activeMask
    val special = when {
        46 in ordinary && mask and 6 == 6 ->
            if (mask == 6 && host == HostPlatform.Windows) DockResult.Security else DockResult.Invalid
        76 in ordinary && mask and 8 != 0 && host != HostPlatform.Mac ->
            if (mask == 8 && host == HostPlatform.Windows) DockResult.Lock else DockResult.Invalid
        81 in ordinary && mask and 10 == 10 && host == HostPlatform.Mac ->
            if (mask == 10) DockResult.Lock else DockResult.Invalid
        else -> null
    }
    if (special != null) return if (ordinary.size == 1 && !pending && !hasMainKeys) special else DockResult.Invalid
    return result(if (event is DockKey.Hold) physicalKey(ordinary.single(), flags, true)
        else chord(ordinary, flags))
}
