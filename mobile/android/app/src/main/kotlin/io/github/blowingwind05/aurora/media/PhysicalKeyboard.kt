// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.media

import android.view.InputDevice
import android.view.KeyEvent

// Forward only Android-delivered ordinary keys from a real keyboard. Do not
// capture the device or change how Android handles reserved shortcuts.
internal fun KeyEvent.isDesktopInput(): Boolean {
    if (isSystem || flags and KeyEvent.FLAG_SOFT_KEYBOARD != 0 || !isFromSource(InputDevice.SOURCE_KEYBOARD) ||
        (action != KeyEvent.ACTION_DOWN && action != KeyEvent.ACTION_UP)) return false
    val source = device ?: return false
    return !source.isVirtual && source.keyboardType == InputDevice.KEYBOARD_TYPE_ALPHABETIC &&
        !source.supportsSource(InputDevice.SOURCE_GAMEPAD) && !source.supportsSource(InputDevice.SOURCE_JOYSTICK)
}

internal fun KeyEvent.desktopFlags() =
    (if (isShiftPressed) 1 else 0) or (if (isCtrlPressed) 2 else 0) or
        (if (isAltPressed) 4 else 0) or (if (isMetaPressed) 8 else 0)

internal fun desktopVk(code: Int): Int? = when (code) {
    in KeyEvent.KEYCODE_A..KeyEvent.KEYCODE_Z -> 0x41 + code - KeyEvent.KEYCODE_A
    in KeyEvent.KEYCODE_0..KeyEvent.KEYCODE_9 -> 0x30 + code - KeyEvent.KEYCODE_0
    in KeyEvent.KEYCODE_F1..KeyEvent.KEYCODE_F12 -> 0x70 + code - KeyEvent.KEYCODE_F1
    KeyEvent.KEYCODE_DEL -> 0x08
    KeyEvent.KEYCODE_FORWARD_DEL -> 0x2E
    KeyEvent.KEYCODE_TAB -> 0x09
    KeyEvent.KEYCODE_ENTER, KeyEvent.KEYCODE_NUMPAD_ENTER -> 0x0D
    KeyEvent.KEYCODE_ESCAPE -> 0x1B
    KeyEvent.KEYCODE_SPACE -> 0x20
    KeyEvent.KEYCODE_PAGE_UP -> 0x21
    KeyEvent.KEYCODE_PAGE_DOWN -> 0x22
    KeyEvent.KEYCODE_MOVE_END -> 0x23
    KeyEvent.KEYCODE_MOVE_HOME -> 0x24
    KeyEvent.KEYCODE_DPAD_LEFT -> 0x25
    KeyEvent.KEYCODE_DPAD_UP -> 0x26
    KeyEvent.KEYCODE_DPAD_RIGHT -> 0x27
    KeyEvent.KEYCODE_DPAD_DOWN -> 0x28
    KeyEvent.KEYCODE_INSERT -> 0x2D
    KeyEvent.KEYCODE_SEMICOLON -> 0xBA
    KeyEvent.KEYCODE_EQUALS -> 0xBB
    KeyEvent.KEYCODE_COMMA -> 0xBC
    KeyEvent.KEYCODE_MINUS -> 0xBD
    KeyEvent.KEYCODE_PERIOD -> 0xBE
    KeyEvent.KEYCODE_SLASH -> 0xBF
    KeyEvent.KEYCODE_GRAVE -> 0xC0
    KeyEvent.KEYCODE_LEFT_BRACKET -> 0xDB
    KeyEvent.KEYCODE_BACKSLASH -> 0xDC
    KeyEvent.KEYCODE_RIGHT_BRACKET -> 0xDD
    KeyEvent.KEYCODE_APOSTROPHE -> 0xDE
    else -> null
}

// Match up events to accepted downs, even if the physical modifier was
// released first. Never let a late up from another keyboard release this one.
internal class PhysicalKeyboard(private val send: (Int, Int, Boolean) -> Boolean) {
    private val owners = mutableMapOf<Int, Int>()
    private var securityDevice: Int? = null

    fun handle(device: Int, code: Int, flags: Int, down: Boolean, repeat: Int,
               onSecurity: (() -> Unit)? = null): Boolean {
        val vk = desktopVk(code) ?: return false
        if (code == KeyEvent.KEYCODE_FORWARD_DEL && securityDevice == device) {
            if (!down) securityDevice = null
            return true
        }
        if (!down) {
            if (owners[vk] != device) return false
            owners.remove(vk)
            send(vk, 0, false)
            return true
        }
        if (repeat != 0 || vk in owners) return owners[vk] == device
        if (code == KeyEvent.KEYCODE_FORWARD_DEL && flags == 6 && onSecurity != null) {
            if (securityDevice == null) {
                securityDevice = device
                onSecurity()
            }
            return true
        }
        if (vk == 0x09 && flags and 12 != 0 || vk == 0x20 && flags and 14 != 0 ||
            isSecurityShortcut(vk, flags)) return false
        // Limit Meta to common application shortcuts. Leave OS navigation,
        // search, language selection and lock shortcuts to the system.
        if (flags and 8 != 0 && vk !in listOf(0x41, 0x43, 0x44, 0x46, 0x53, 0x56, 0x58, 0x59, 0x5A)) return false
        if (!send(vk, flags, true)) return false
        owners[vk] = device
        return true
    }

    fun reset(device: Int? = null) {
        if (device == null || device == securityDevice) securityDevice = null
        for (vk in owners.keys.toList().asReversed()) {
            if (device != null && owners[vk] != device) continue
            owners.remove(vk)
            send(vk, 0, false)
        }
    }
}
