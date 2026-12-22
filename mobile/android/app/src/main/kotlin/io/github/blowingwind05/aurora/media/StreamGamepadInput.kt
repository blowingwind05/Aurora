// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.media

import android.hardware.input.InputManager
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import kotlin.math.abs
import kotlin.math.roundToInt

internal data class PadState(
    val flags: Int = 0, val lt: Int = 0, val rt: Int = 0,
    val lx: Int = 0, val ly: Int = 0, val rx: Int = 0, val ry: Int = 0,
) {
    // One slot. Prefer a moving physical stick as a pair, retain independent virtual inputs.
    fun merge(other: PadState) = PadState(
        flags or other.flags, maxOf(lt, other.lt), maxOf(rt, other.rt),
        if (lx != 0 || ly != 0) lx else other.lx, if (lx != 0 || ly != 0) ly else other.ly,
        if (rx != 0 || ry != 0) rx else other.rx, if (rx != 0 || ry != 0) ry else other.ry,
    )
}

private val neutral = PadState()

// Limelight.h controller flags. L2/R2 are bytes, never paddle flags.
internal fun padButton(code: Int) = when (code) {
    KeyEvent.KEYCODE_DPAD_UP -> 1
    KeyEvent.KEYCODE_DPAD_DOWN -> 2
    KeyEvent.KEYCODE_DPAD_LEFT -> 4
    KeyEvent.KEYCODE_DPAD_RIGHT -> 8
    KeyEvent.KEYCODE_BUTTON_START -> 0x10
    KeyEvent.KEYCODE_BUTTON_SELECT -> 0x20
    KeyEvent.KEYCODE_BUTTON_THUMBL -> 0x40
    KeyEvent.KEYCODE_BUTTON_THUMBR -> 0x80
    KeyEvent.KEYCODE_BUTTON_L1 -> 0x100
    KeyEvent.KEYCODE_BUTTON_R1 -> 0x200
    KeyEvent.KEYCODE_BUTTON_MODE -> 0x400
    KeyEvent.KEYCODE_BUTTON_A -> 0x1000
    KeyEvent.KEYCODE_BUTTON_B -> 0x2000
    KeyEvent.KEYCODE_BUTTON_X -> 0x4000
    KeyEvent.KEYCODE_BUTTON_Y -> 0x8000
    else -> 0
}

internal fun stick(value: Float, flat: Float) =
    if (!value.isFinite() || abs(value) <= flat.coerceIn(0.08f, 0.5f)) 0
    else (value.coerceIn(-1f, 1f) * 32767).roundToInt()

internal fun hat(x: Float, y: Float) =
    (if (x < -0.5f) 4 else if (x > 0.5f) 8 else 0) or
        (if (y < -0.5f) 1 else if (y > 0.5f) 2 else 0)

internal fun pressure(primary: Float, fallback: Float): Int {
    val value = maxOf(primary, fallback)
    return if (value.isFinite() && value > 0.02f) (value.coerceAtMost(1f) * 255).roundToInt() else 0
}

private fun MotionEvent.readPad(device: InputDevice): PadState {
    fun range(axis: Int) = device.getMotionRange(axis, source) ?: device.getMotionRange(axis)
    fun axis(id: Int) = stick(getAxisValue(id), range(id)?.flat ?: 0f)
    val useZ = range(MotionEvent.AXIS_Z) != null && range(MotionEvent.AXIS_RZ) != null
    return PadState(
        hat(getAxisValue(MotionEvent.AXIS_HAT_X), getAxisValue(MotionEvent.AXIS_HAT_Y)),
        pressure(getAxisValue(MotionEvent.AXIS_LTRIGGER), getAxisValue(MotionEvent.AXIS_BRAKE)),
        pressure(getAxisValue(MotionEvent.AXIS_RTRIGGER), getAxisValue(MotionEvent.AXIS_GAS)),
        axis(MotionEvent.AXIS_X), -axis(MotionEvent.AXIS_Y),
        axis(if (useZ) MotionEvent.AXIS_Z else MotionEvent.AXIS_RX),
        -axis(if (useZ) MotionEvent.AXIS_RZ else MotionEvent.AXIS_RY),
    )
}

internal class StreamGamepadInput(
    private val ready: () -> Boolean,
    private val send: (PadState) -> Unit,
) : InputManager.InputDeviceListener {
    private var transport: Long? = null
    private var screen: Long? = null
    private var focused = false
    private var owner: Int? = null
    private var keys = neutral
    private var axes = neutral
    private var virtual = neutral
    private var last = neutral

    // Transport teardown may run off the UI thread. Release before native stop.
    @Synchronized fun bind(epoch: Long?) {
        if (transport != epoch) reset()
        transport = epoch
    }

    @Synchronized fun show(epoch: Long?) {
        if (screen != epoch) reset()
        screen = epoch
    }

    @Synchronized fun focus(value: Boolean) {
        if (!value) reset()
        focused = value
    }

    private fun enabled() = focused && screen != null && screen == transport && ready()

    private fun reset() {
        owner = null
        keys = neutral
        axes = neutral
        virtual = neutral
        if (last != neutral && ready()) send(neutral)
        last = neutral
    }

    private fun publish() {
        val next = axes.copy(
            flags = axes.flags or keys.flags,
            lt = if (axes.lt > 0) axes.lt else keys.lt,
            rt = if (axes.rt > 0) axes.rt else keys.rt,
        ).merge(virtual)
        if (next != last) {
            send(next)
            last = next
        }
    }

    @Synchronized fun touch(epoch: Long, state: PadState) {
        if (epoch != screen || !enabled()) return
        virtual = state
        publish()
    }

    fun dispatch(event: KeyEvent): Boolean {
        if (!event.isFromSource(InputDevice.SOURCE_GAMEPAD) &&
            !event.isFromSource(InputDevice.SOURCE_JOYSTICK) &&
            !(event.isFromSource(InputDevice.SOURCE_DPAD) && event.device?.let {
                it.supportsSource(InputDevice.SOURCE_GAMEPAD) || it.supportsSource(InputDevice.SOURCE_JOYSTICK)
            } == true)) return false
        if (event.action != KeyEvent.ACTION_DOWN && event.action != KeyEvent.ACTION_UP) return false
        return key(event.deviceId, event.keyCode, event.action == KeyEvent.ACTION_DOWN, event.repeatCount)
    }

    @Synchronized fun key(id: Int, code: Int, down: Boolean, repeats: Int = 0): Boolean {
        val bit = padButton(code)
        if (bit == 0 && code != KeyEvent.KEYCODE_BUTTON_L2 && code != KeyEvent.KEYCODE_BUTTON_R2) return false
        if (!enabled()) return false
        if ((owner != null && owner != id) || (down && repeats > 0) || (!down && owner == null)) return true
        owner = id
        val value = if (down) 255 else 0
        keys = when (code) {
            KeyEvent.KEYCODE_BUTTON_L2 -> keys.copy(lt = value)
            KeyEvent.KEYCODE_BUTTON_R2 -> keys.copy(rt = value)
            else -> keys.copy(flags = if (down) keys.flags or bit else keys.flags and bit.inv())
        }
        publish()
        return true
    }

    fun dispatch(event: MotionEvent): Boolean {
        if (!event.isFromSource(InputDevice.SOURCE_JOYSTICK)) return false
        return when (event.actionMasked) {
            MotionEvent.ACTION_MOVE -> motion(event.deviceId, event.readPad(event.device ?: return false))
            MotionEvent.ACTION_CANCEL -> {
                onInputDeviceRemoved(event.deviceId)
                true
            }
            else -> false
        }
    }

    @Synchronized fun motion(id: Int, state: PadState): Boolean {
        if (!enabled()) return false
        if ((owner != null && owner != id) || (owner == null && state == neutral)) return true
        owner = id
        axes = state
        publish()
        return true
    }

    override fun onInputDeviceAdded(deviceId: Int) = Unit
    override fun onInputDeviceChanged(deviceId: Int) = onInputDeviceRemoved(deviceId)
    @Synchronized override fun onInputDeviceRemoved(deviceId: Int) {
        if (owner != deviceId) return
        owner = null
        keys = neutral
        axes = neutral
        if (enabled()) publish()
    }
}
