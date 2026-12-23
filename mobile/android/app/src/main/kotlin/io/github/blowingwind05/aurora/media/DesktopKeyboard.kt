// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.media

import io.github.blowingwind05.aurora.model.ActiveStreamSession

internal fun ActiveStreamSession.canType(epoch: Long, hardware: Boolean = false) =
    streamEpoch == epoch && extendedKeyboardVisible != hardware && !watchOnly && !remoteLocked && !unlockBusy &&
        connectionError == null && pendingResolution == null

internal fun isSecurityShortcut(vk: Int, flags: Int) = vk == 0x2E && flags and 6 == 6

/** Main-thread owner for one authorized stream. A zero return means queued, not delivered. */
internal class DesktopKeyboard(
    val epoch: Long,
    private val send: (vk: Int, down: Boolean, mask: Int) -> Int,
    private val failure: (stage: String, error: Int) -> Unit,
    private val sendText: (String) -> Int = { -2 },
) {
    private companion object {
        // Same left-side VKs and modifier flags as the desktop client.
        val modifiers = linkedMapOf(2 to 0xA2, 1 to 0xA0, 4 to 0xA4, 8 to 0x5B)
    }

    private data class Held(val bit: Int, var sticky: Boolean, var releasing: Boolean = false)
    private val held = linkedMapOf<Int, Held>()
    private val physical = mutableMapOf<Int, Int>()
    private val mask get() = held.values.fold(0) { bits, key -> bits or key.bit }
    val stickyMask get() = held.values.fold(0) { bits, key -> if (key.sticky) bits or key.bit else bits }
    val activeMask get() = mask
    val hasMainKeys get() = physical.isNotEmpty()
    val pending get() = held.values.any { it.releasing }

    private fun event(vk: Int, down: Boolean, flags: Int, stage: String): Boolean {
        val result = try {
            send(0x8000 or vk, down, flags)
        } catch (_: Exception) {
            -3
        } catch (_: LinkageError) {
            -3
        }
        if (result != 0) failure(stage, result)
        return result == 0
    }

    private fun press(vk: Int, bit: Int, sticky: Boolean): Boolean {
        if (!event(vk, true, mask or bit, if (bit == 0) "main_down" else "modifier_down")) return false
        held[vk] = Held(bit, sticky)
        return true
    }

    // Always attempt the remaining releases. Retry only failed key-ups, never a press.
    fun drain(): Boolean {
        for (vk in held.keys.toList().asReversed()) {
            val key = held.getValue(vk)
            if (!key.releasing) continue
            if (event(vk, false, mask and key.bit.inv(), if (key.bit == 0) "main_up" else "modifier_up"))
                held.remove(vk)
        }
        return !pending
    }

    fun releaseAll(): Boolean {
        physical.clear()
        held.values.forEach { it.releasing = true }
        return drain()
    }

    // Preserve whitespace exactly. Only editing keys use VK packets; text, including
    // Chinese candidates and supplementary code points, uses Moonlight UTF-8.
    fun commitIme(text: String): Boolean {
        if (physical.isNotEmpty() || !drain() || held.isNotEmpty()) return false
        if (text.isEmpty()) return true
        if (text == " ") return tap(0x20, 0)
        fun write(start: Int, end: Int): Boolean {
            if (end <= start) return true
            val status = try {
                sendText(text.substring(start, end))
            } catch (_: Exception) {
                -3
            } catch (_: LinkageError) {
                -3
            }
            if (status != 0) failure("ime_commit", status)
            return status == 0
        }
        var start = 0
        for (i in text.indices) {
            val vk = when (text[i]) {
                '\b' -> 0x08
                '\r', '\n' -> 0x0D
                else -> continue
            }
            val crlf = text[i] == '\n' && i > 0 && text[i - 1] == '\r'
            if (!write(start, i) || (!crlf && !tap(vk, 0))) return false
            start = i + 1
        }
        return write(start, text.length)
    }

    fun holdModifier(bit: Int, down: Boolean): Boolean {
        val vk = modifiers[bit] ?: return false
        if (down && !drain()) return false
        val key = held[vk]
        if (key == null) return !down || press(vk, bit, sticky = true)
        key.sticky = down
        return down || releaseUnused()
    }

    // Press every ordinary key before the first key-up. Held insertion order
    // makes drain unwind an interrupted chord in reverse without replaying it.
    fun chord(keys: List<Int>, flags: Int): Boolean {
        if (flags !in 0..15 || physical.isNotEmpty() || !drain() || held.isNotEmpty()) return false
        if (keys.isEmpty() && flags == 0 || keys.distinct().size != keys.size ||
            keys.any { !validMain(it) || isSecurityShortcut(it, flags) }) return false
        val accepted = modifiers.all { (bit, vk) -> flags and bit == 0 || press(vk, bit, sticky = false) } &&
            keys.all { press(it, 0, sticky = false) }
        return releaseUnused() && accepted
    }

    private fun validMain(vk: Int) = vk in 1..255 && vk !in modifiers.values &&
        vk !in 0x10..0x12 && vk !in 0xA0..0xA5 && vk != 0x5C

    private fun begin(vk: Int, requested: Int): Boolean {
        if (!validMain(vk) || requested !in 0..15) return false
        // The dedicated secure-attention action is not a regular shortcut.
        if (isSecurityShortcut(vk, requested or mask)) return false
        var accepted = true
        for ((bit, code) in modifiers) {
            if (requested and bit == 0 || mask and bit != 0) continue
            if (!press(code, bit, sticky = false)) {
                accepted = false
                break
            }
        }
        if (accepted) accepted = press(vk, 0, sticky = false)
        return accepted
    }

    private fun releaseUnused(): Boolean {
        val required = physical.values.fold(0) { bits, flags -> bits or flags }
        held.forEach { (code, key) ->
            if (!key.sticky && code !in physical && required and key.bit == 0) key.releasing = true
        }
        return drain()
    }

    fun tap(vk: Int, requested: Int): Boolean {
        if (physical.isNotEmpty() || !drain()) return false
        val accepted = begin(vk, requested)
        return releaseUnused() && accepted
    }

    // Modifier-only events stay local until an ordinary main key identifies the
    // shortcut. Overlapping physical keys share the modifiers they still need.
    fun physicalKey(vk: Int, flags: Int, down: Boolean): Boolean {
        if (!down) {
            if (physical.remove(vk) == null) return true
            return releaseUnused()
        }
        if (vk in physical) return true
        if (!drain()) return false
        if (!begin(vk, flags)) {
            releaseUnused()
            return false
        }
        physical[vk] = flags
        return true
    }
}
