// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.model.RemoteDisplay
import kotlinx.serialization.json.*

internal data class DisplayInventory(
    val displays: List<RemoteDisplay>,
    val activeId: String?,
    val canCreate: Boolean,
    val pendingId: String?,
    val generation: Int?,
    val firstFrame: Long?,
    val affectedId: String?,
) {
    companion object {
        fun parse(raw: String): DisplayInventory? = runCatching {
            val root = Json.parseToJsonElement(raw).jsonObject
            require(root["status"]?.jsonPrimitive?.content in setOf("ok", "pending"))
            fun JsonObject.id(key: String) = get(key)?.jsonPrimitive?.contentOrNull
                ?.toUIntOrNull()?.takeIf { it > 0u }?.toString()
            val canSelect = root["canSelect"]?.jsonPrimitive?.booleanOrNull == true
            val displays = root.getValue("displays").jsonArray.map { item ->
                val obj = item.jsonObject
                val ready = obj["ready"]?.jsonPrimitive?.booleanOrNull == true
                val virtual = obj["kind"]?.jsonPrimitive?.content == "virtual"
                val id = requireNotNull(obj.id("id"))
                RemoteDisplay(id = id, name = obj["name"]?.jsonPrimitive?.contentOrNull ?: "显示器 $id",
                    width = obj["width"]?.jsonPrimitive?.intOrNull ?: 0,
                    height = obj["height"]?.jsonPrimitive?.intOrNull ?: 0,
                    refreshRate = obj["refreshRate"]?.jsonPrimitive?.intOrNull ?: 0,
                    ready = ready, isVirtual = virtual,
                    selectable = ready && canSelect && obj["selectable"]?.jsonPrimitive?.booleanOrNull == true,
                    removable = virtual && obj["removable"]?.jsonPrimitive?.booleanOrNull == true)
            }
            require(displays.size in 1..32 && displays.distinctBy { it.id }.size == displays.size)
            DisplayInventory(displays, root.id("activeDisplayId"),
                root["canCreate"]?.jsonPrimitive?.booleanOrNull == true,
                root.id("pendingDisplayId"), root.id("switchGeneration")?.toUInt()?.toInt(),
                root["firstFrame"]?.jsonPrimitive?.longOrNull?.takeIf { it in 0..0xffffffffL },
                root.id("displayId"))
        }.getOrNull()
    }
}
