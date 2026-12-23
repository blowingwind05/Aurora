// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonPrimitive

internal enum class ShortcutHost(val storageKey: String) {
    Windows("windows"), Mac("mac"), Other("other");

    private val modifiers get() = when (this) {
        Mac -> listOf("Ctrl", "Shift", "Opt", "Cmd")
        Windows -> listOf("Ctrl", "Shift", "Alt", "Win")
        Other -> listOf("Ctrl", "Shift", "Alt", "Meta")
    }

    fun ordered(keys: Collection<String>): List<String> {
        val (mods, regular) = keys.distinct().partition { it in modifiers }
        return mods + regular
    }

    fun accepts(keys: List<String>): Boolean {
        if (keys.isEmpty() || keys.size != keys.distinct().size) return false
        if (this != Windows && keys.containsAll(listOf("Ctrl", if (this == Mac) "Opt" else "Alt", "Del"))) return false
        return keys.all { code ->
            code in modifiers || code in common || when (this) {
                Mac -> code == "Return"
                else -> code in pcOnly
            }
        }
    }

    fun defaults(): List<ShortcutSlot> {
        val command = if (this == Mac) "Cmd" else "Ctrl"
        return buildList {
            fun slot(name: String, vararg keys: String) {
                add(ShortcutSlot(size, name, keys.toList()))
            }
            slot("复制", command, "C")
            slot("粘贴", command, "V")
            slot("剪切", command, "X")
            slot("撤销", command, "Z")
            if (this@ShortcutHost == Mac) slot("重做", "Cmd", "Shift", "Z") else slot("重做", "Ctrl", "Y")
            slot("全选", command, "A")
            slot("保存", command, "S")
            slot("查找", command, "F")
            when (this@ShortcutHost) {
                Windows -> {
                    slot("切换窗口", "Alt", "Tab")
                    slot("截屏", "PrtSc")
                    slot("区域截屏", "Win", "Shift", "S")
                    slot("任务视图", "Win", "Tab")
                    slot("显示桌面", "Win", "D")
                    slot("安全选项", "Ctrl", "Alt", "Del")
                    slot("锁屏", "Win", "L")
                }
                Mac -> {
                    slot("切换应用", "Cmd", "Tab")
                    slot("截屏", "Cmd", "Shift", "3")
                    slot("区域截屏", "Cmd", "Shift", "4")
                    slot("聚焦搜索", "Cmd", "Space")
                    slot("强制退出", "Cmd", "Opt", "Esc")
                    slot("锁屏", "Ctrl", "Cmd", "Q")
                    slot("隐藏应用", "Cmd", "H")
                }
                Other -> slot("切换窗口", "Alt", "Tab")
            }
        }
    }

    // Keep keys as a list, not an executable string or a sequence of macros.
    fun encode(slots: List<ShortcutSlot>): String = JsonArray(slots.map { slot ->
        require(accepts(slot.keys))
        JsonArray(listOf(JsonPrimitive(slot.name), JsonArray(slot.keys.map { JsonPrimitive(it) })))
    }).toString()

    fun decode(raw: String?): List<ShortcutSlot> {
        if (raw == null) return defaults()
        return runCatching {
            Json.parseToJsonElement(raw).jsonArray.mapIndexed { index, item ->
                val fields = item.jsonArray
                require(fields.size == 2)
                val name = fields[0].jsonPrimitive.also { require(it.isString) }.content
                require(name == shortcutName(name) && name.none(Char::isISOControl))
                val keys = fields[1].jsonArray.map { it.jsonPrimitive.also { key -> require(key.isString) }.content }
                require(accepts(keys))
                ShortcutSlot(index, name, ordered(keys))
            }
        }.getOrElse { defaults() }
    }

    companion object {
        private val common = buildSet {
            addAll(listOf("Esc", "Tab", "Caps", "Backspace", "Space", "Home", "End", "PgUp", "PgDn", "Del", "←", "↑", "↓", "→"))
            (1..12).forEach { add("F$it") }
            ("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789`-=[]\\;',./").forEach { add(it.toString()) }
        }
        private val pcOnly = setOf("Enter", "Ins", "PrtSc", "ScrLk", "Pause")
    }
}

internal fun shortcutName(value: String): String {
    val count = value.codePointCount(0, value.length)
    return if (count <= 6) value else value.substring(0, value.offsetByCodePoints(0, 6))
}

internal data class ShortcutSlot(val id: Int, val name: String, val keys: List<String>) {
    val chord get() = keys.joinToString("+")
    val title get() = name.ifEmpty { chord }
}

internal data class ShortcutEdit(val index: Int, val name: String, val keys: List<String>) {
    fun toggle(code: String) = copy(keys = if (code in keys) keys - code else keys + code)
    fun clear() = copy(keys = emptyList())
}

// A gesture previews one swap against its initial layout. Only release changes the draft.
internal data class ShortcutDraft(val slots: List<ShortcutSlot>) {
    fun edit(index: Int): ShortcutEdit {
        val slot = slots.getOrNull(index)
        return ShortcutEdit(index, slot?.name.orEmpty(), slot?.keys.orEmpty())
    }

    fun accept(edit: ShortcutEdit, host: ShortcutHost): ShortcutDraft {
        if (edit.index !in 0..slots.size || !host.accepts(edit.keys)) return this
        val id = slots.getOrNull(edit.index)?.id ?: ((slots.maxOfOrNull { it.id } ?: -1) + 1)
        val item = ShortcutSlot(id, shortcutName(edit.name.filterNot(Char::isISOControl).trim()), host.ordered(edit.keys))
        return copy(slots = slots.toMutableList().apply {
            if (edit.index == size) add(item) else this[edit.index] = item
        })
    }

    fun swap(from: Int, to: Int): ShortcutDraft {
        if (from == to || from !in slots.indices || to !in slots.indices) return this
        return copy(slots = slots.toMutableList().apply { this[from] = slots[to]; this[to] = slots[from] })
    }

    fun remove(index: Int) = copy(slots = slots.filterIndexed { i, _ -> i != index })
}
