package io.github.blowingwind05.aurora.media

import io.github.blowingwind05.aurora.core.AuroraNative
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlin.math.roundToInt

/** UI binding and Moonlight negotiation can finish in either order. */
internal class StreamPointerInput(
    private val mouse: (Int, Int) -> Unit = { x, y -> AuroraNative.sendMousePosition(x, y, 32767, 32767) },
    private val left: (Boolean) -> Unit = { AuroraNative.sendMouseButton(it, 1) },
    private val touch: (Int, Int, Float, Float, Float) -> Unit = { type, id, x, y, pressure ->
        AuroraNative.sendTouch(type, id, x, y, pressure, 0.015f, 0.015f)
    },
    private val pen: (Int, Int, Int, Float, Float, Float, Int) -> Unit = { type, tool, buttons, x, y, pressure, tilt ->
        AuroraNative.sendPen(type, tool, buttons, x, y, pressure, tilt = tilt)
    },
) {
    data class Ready(val epoch: Long, val nativeAvailable: Boolean)
    private val state = MutableStateFlow<Ready?>(null)
    val ready = state.asStateFlow()
    private var bound: Long? = null
    private var negotiated: Boolean? = null
    private var drag: Int? = null
    private val fingers = mutableSetOf<Int>()
    private var penTool = 0
    private var penDown = false

    @Synchronized fun bind(epoch: Long?) {
        cancel()
        bound = epoch
        state.value = epoch?.let { negotiated?.let { available -> Ready(epoch, available) } }
    }

    @Synchronized fun confirm(available: Boolean) {
        negotiated = available
        bind(bound)
    }

    @Synchronized fun reset() {
        negotiated = null
        bind(null)
    }

    @Synchronized fun cancel() {
        if (drag != null) left(false)
        drag = null
        if (fingers.isNotEmpty()) touch(AuroraNative.TOUCH_EVENT_CANCEL_ALL, 0, 0f, 0f, 0f)
        fingers.clear()
        if (penTool != 0) pen(AuroraNative.TOUCH_EVENT_CANCEL_ALL, penTool, 0, 0f, 0f, 0f, 0)
        penTool = 0
        penDown = false
    }

    // Moonlight transmits reference dimensions minus one. Use the video
    // coordinates of the rendered tip, independent of the host's previous position.
    private fun position(x: Float, y: Float) {
        mouse((x.coerceIn(0f, 1f) * 32766).roundToInt(), (y.coerceIn(0f, 1f) * 32766).roundToInt())
    }

    @Synchronized fun trackpad(epoch: Long, x: Float, y: Float): Boolean {
        if (state.value?.epoch != epoch || !x.isFinite() || !y.isFinite()) return false
        position(x, y)
        return true
    }

    @Synchronized fun direct(epoch: Long, type: Int, id: Int, x: Float, y: Float) {
        if (state.value?.epoch != epoch) return
        if (type == AuroraNative.TOUCH_EVENT_DOWN) {
            if (drag != null) return
            drag = id
        } else if (drag != id || type !in listOf(AuroraNative.TOUCH_EVENT_UP, AuroraNative.TOUCH_EVENT_MOVE)) return
        position(x, y)
        when (type) {
            AuroraNative.TOUCH_EVENT_DOWN -> left(true)
            AuroraNative.TOUCH_EVENT_UP -> {
                left(false)
                drag = null
            }
        }
    }

    @Synchronized fun nativeContact(
        epoch: Long, type: Int, id: Int, x: Float, y: Float, pressure: Float,
        tool: Int = 0, buttons: Int = 0, tilt: Int = 0,
    ) {
        val session = state.value ?: return
        if (session.epoch != epoch || !session.nativeAvailable) return
        if (tool == 0) {
            when (type) {
                AuroraNative.TOUCH_EVENT_DOWN -> if (!fingers.add(id)) return
                AuroraNative.TOUCH_EVENT_MOVE -> if (id !in fingers) return
                AuroraNative.TOUCH_EVENT_UP -> if (!fingers.remove(id)) return
                else -> return
            }
            touch(type, id, x, y, pressure)
        } else {
            when (type) {
                AuroraNative.TOUCH_EVENT_DOWN -> penDown = true
                AuroraNative.TOUCH_EVENT_MOVE -> if (!penDown) return
                AuroraNative.TOUCH_EVENT_UP -> if (!penDown) return else penDown = false
                AuroraNative.TOUCH_EVENT_HOVER_LEAVE -> if (penDown || penTool == 0) return
                AuroraNative.TOUCH_EVENT_HOVER -> if (penDown) return
                else -> return
            }
            penTool = if (type == AuroraNative.TOUCH_EVENT_HOVER_LEAVE || type == AuroraNative.TOUCH_EVENT_UP) 0 else tool
            pen(type, tool, buttons, x, y, pressure, tilt)
        }
    }
}
