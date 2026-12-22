// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.model.RemoteDisplay
import io.github.blowingwind05.aurora.media.VideoFormat
import io.github.blowingwind05.aurora.core.AuroraNative
import kotlinx.serialization.json.*

internal fun String?.displayBits() = this?.toUIntOrNull()?.toInt() ?: 0

/** Same six columns for capability validation and topology observations. */
internal fun List<RemoteDisplay>.outputRows(): IntArray {
    val rows = IntArray(size * 6)
    var i = 0
    for (display in this) {
        rows[i++] = display.id.displayBits()
        rows[i++] = display.width
        rows[i++] = display.height
        rows[i++] = if (display.isVirtual) 1 else 0
        rows[i++] = if (display.ready) 1 else 0
        rows[i++] = if (display.selectable) 1 else 0
    }
    return rows
}

internal data class DisplayInventory(
    val displays: List<RemoteDisplay>,
    val activeId: String?,
    val canCreate: Boolean,
    val canSelect: Boolean,
    val canConfigure: Boolean,
    val pendingId: String?,
    val generation: Int?,
    val firstFrame: Long?,
    val affectedId: String?,
    val settled: Boolean,
    val canSetFps: Boolean,
    val videoWidth: Int,
    val videoHeight: Int,
    val videoFps: Int,
    val failedId: String? = null,
    val videoChroma: Int? = null,
    val canConfigureChroma: Boolean = false,
    val videoFormat: Int = 0,
    val videoFormats: Int = 0,
) {
    val active get() = displays.firstOrNull { it.id == activeId && it.ready }
    val available get() = settled && pendingId == null

    val canResize get() = available && canConfigure && videoFps in 30..240 &&
        active?.let { it.width in 2..8192 && it.height in 2..8192 && it.width * it.height <= 7680 * 4320 } == true

    class Flow(operation: String, target: String?, retiring: String?, private val requestedFps: Int = 0,
        private val width: Int = 0, private val height: Int = 0) {
        private val fields = IntArray(11).also {
            it[0] = when (operation) {
                "list" -> 0
                "select" -> 1
                "create" -> 2
                "remove" -> 3
                "cadence" -> 4
                "configure" -> 5
                else -> error("Unsupported display operation")
            }
            it[1] = target.displayBits()
            it[2] = retiring.displayBits()
        }
        val selecting get() = fields[0] == 1
        val cadence get() = fields[0] == 4
        val delayMs get() = fields[6].toLong()
        val present get() = fields[7] != 0
        val removeId get() = if (fields[8] != 0) fields[1].toUInt().toString() else null
        val failed get() = fields[9] != 0
        val busy get() = fields[10] != 0

        fun advance(reply: DisplayInventory?) {
            val rows = reply?.displays.orEmpty()
            val target = fields[1].takeIf { it != 0 } ?: reply?.affectedId.displayBits()
            val row = rows.firstOrNull { it.id.displayBits() == target }
            AuroraNative.advanceDisplay(fields, reply?.active?.id.displayBits(), reply?.pendingId.displayBits(),
                reply?.generation ?: 0, reply?.affectedId.displayBits(), reply?.firstFrame != null,
                reply?.settled == true, row != null, row?.isVirtual == true, row?.ready == true,
                rows.any { it.id.displayBits() == fields[2] && it.isVirtual && it.removable },
                requestedFps, reply?.videoFps ?: 0, width, height, reply?.videoWidth ?: 0,
                reply?.videoHeight ?: 0, reply?.failedId.displayBits())
        }
    }

    companion object {
        fun parse(raw: String, modeRejection: Boolean = false): DisplayInventory? = runCatching {
            val root = Json.parseToJsonElement(raw).jsonObject
            val status = root.getValue("status").jsonPrimitive.content
            val notReady = status == "not-ready"
            if (modeRejection) require(status == "mode-unavailable")
            else require(status == "ok" || status == "pending" || notReady)
            fun JsonObject.id(key: String) = (get(key) as? JsonPrimitive)?.contentOrNull
                ?.toUIntOrNull()?.takeIf { it > 0u }?.toString()
            val canSelect = !notReady && root["canSelect"]?.jsonPrimitive?.booleanOrNull == true
            val items = root.getValue("displays").jsonArray
            require(items.size in 1..32)
            val displays = items.map { item ->
                val obj = item.jsonObject
                val ready = obj["ready"]?.jsonPrimitive?.booleanOrNull == true
                val kind = obj.getValue("kind").jsonPrimitive.content
                require(kind == "physical" || kind == "virtual")
                val virtual = kind == "virtual"
                val id = requireNotNull(obj.id("id"))
                val name = obj["name"]?.jsonPrimitive?.contentOrNull?.trim() ?: "显示器 $id"
                require(name.isNotEmpty() && name.length <= 128)
                RemoteDisplay(id = id, name = name,
                    width = obj["width"]?.jsonPrimitive?.intOrNull ?: 0,
                    height = obj["height"]?.jsonPrimitive?.intOrNull ?: 0,
                    refreshRate = obj["refreshRate"]?.jsonPrimitive?.doubleOrNull?.takeIf { it > 0 && it <= 1000 } ?: 0.0,
                    ready = ready, isVirtual = virtual,
                    selectable = ready && obj["selectable"]?.jsonPrimitive?.booleanOrNull == true,
                    removable = virtual && obj["removable"]?.jsonPrimitive?.booleanOrNull == true)
            }
            val generation = root.id("switchGeneration").displayBits().takeIf { it != 0 }
            val hasPending = root["pendingDisplayId"]?.let { it !is JsonNull } == true
            val pending = root.id("pendingDisplayId")
            val rawFrame = root["firstFrame"]?.takeUnless { it is JsonNull }
            val frame = (rawFrame as? JsonPrimitive)?.longOrNull?.takeIf { it in 0..0xffffffffL }
            val width = root["videoWidth"]?.jsonPrimitive?.intOrNull ?: 0
            val height = root["videoHeight"]?.jsonPrimitive?.intOrNull ?: 0
            val fps = root["videoFps"]?.jsonPrimitive?.intOrNull ?: 0
            val format = width > 0 && height > 0 && fps > 0
            val caps = requireNotNull(AuroraNative.displayCapabilities(displays.outputRows(),
                if (notReady) 0 else root.id("activeDisplayId").displayBits(), pending.displayBits(), generation ?: 0,
                hasPending, rawFrame != null && frame == null, canSelect,
                root["canConfigure"]?.jsonPrimitive?.booleanOrNull == true,
                root["canSetFps"]?.jsonPrimitive?.booleanOrNull == true, width, height, fps))
            fun positiveBits(key: String) = (root[key] as? JsonPrimitive)?.takeUnless { it.isString }
                ?.content?.takeIf { it.matches(Regex("[1-9][0-9]{0,9}")) }?.toUIntOrNull()?.toInt() ?: 0
            val confirmed = !notReady && caps[1] == 0
            // An incomplete switch still carries a useful inventory, but never a frame barrier.
            DisplayInventory(
                displays = displays.map { it.copy(selectable = it.selectable && caps[2] != 0,
                    removable = it.removable && confirmed) },
                activeId = caps[0].takeIf { it != 0 }?.toUInt()?.toString(),
                canCreate = confirmed && root["canCreate"]?.jsonPrimitive?.booleanOrNull == true,
                canSelect = caps[2] != 0, canConfigure = caps[3] != 0, canSetFps = caps[4] != 0,
                pendingId = pending.takeIf { confirmed }, generation = generation.takeIf { confirmed },
                firstFrame = frame.takeIf { confirmed && hasPending }, affectedId = root.id("displayId"),
                settled = confirmed && (status == "ok" || modeRejection), failedId = root.id("failedDisplayId"),
                videoFormat = VideoFormat.of(positiveBits("videoFormat"))?.bit ?: 0,
                videoFormats = positiveBits("videoFormats") and VideoFormat.mask,
                videoChroma = (root["videoChroma"] as? JsonPrimitive)?.takeUnless { it.isString }
                    ?.intOrNull?.takeIf { it == 420 || it == 444 },
                canConfigureChroma = (root["canConfigureChroma"] as? JsonPrimitive)
                    ?.takeUnless { it.isString }?.booleanOrNull == true,
                videoWidth = width, videoHeight = height, videoFps = if (format) fps else 0)
        }.getOrNull()
    }
}
