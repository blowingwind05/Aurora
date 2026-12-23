// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.model

import android.content.Context
import kotlinx.serialization.Serializable
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json

/**
 * JSON-driven Virtual Keymap (`vkplan`) & Multi-System Extended Keyboard Engine,
 * inspired by UU Remote's `vkplan` + `keyboard` schema and adapted for Aurora Mobile.
 */
@Serializable
data class VkPlanCatalog(
    val schemaVersion: Int = 2,
    val presets: List<VkPlanPreset> = emptyList(),
)

@Serializable
data class VkPlanPreset(
    val id: String,
    val name: String,
    val subtitle: String = "",
    val category: String = "gaming",
    val controls: List<VkControlSpec> = emptyList(),
)

@Serializable
data class VkControlSpec(
    val id: String,
    val type: String, // "direction_wheel" | "mouse_button" | "single_key" | "combo_key" | "scroll_strip"
    val label: String,
    val vkCode: Int = 0,
    val modifiers: Int = 0, // 1=Shift, 2=Ctrl, 4=Alt, 8=Meta
    val mouseButton: Int = 1, // 1=Left, 2=Middle, 3=Right
    val relX: Float, // 0..100 percentage across stage width
    val relY: Float, // 0..100 percentage across stage height
    val radiusDp: Int = 24,
    val sprintLock: Boolean = false,
    val draggableAim: Boolean = false,
    val pressAndLock: Boolean = false,
)

@Serializable
data class KeyboardCatalog(
    val layouts: Map<String, ExtendedKeyboardLayout> = emptyMap(),
)

@Serializable
data class ExtendedKeyboardLayout(
    val title: String,
    val rows: List<List<ExtendedKeySpec>> = emptyList(),
)

@Serializable
data class ExtendedKeySpec(
    val label: String,
    val vk: Int = 0,
    val mod: Int = 0,
    val sticky: Boolean = false,
    val modBit: Int = 0,
    val text: String? = null,
    val weight: Float = 1.0f,
)

object AuroraVkPlanRepository {

    private val json = Json {
        ignoreUnknownKeys = true
        prettyPrint = true
        encodeDefaults = true
    }

    fun loadBuiltInPresets(context: Context?): List<VkPlanPreset> {
        if (context != null) {
            runCatching {
                val raw = context.assets.open("vkplan/default_vk_plans.json")
                    .bufferedReader(Charsets.UTF_8)
                    .use { it.readText() }
                val parsed = json.decodeFromString<VkPlanCatalog>(raw)
                if (parsed.presets.isNotEmpty()) return parsed.presets
            }
        }
        return fallbackPresets()
    }

    fun loadKeyboards(context: Context?): Map<String, ExtendedKeyboardLayout> {
        if (context != null) {
            runCatching {
                val raw = context.assets.open("keyboard/aurora_keyboards.json")
                    .bufferedReader(Charsets.UTF_8)
                    .use { it.readText() }
                return keyboardLayouts(raw)
            }
        }
        return fallbackKeyboards()
    }

    internal fun keyboardLayouts(raw: String): Map<String, ExtendedKeyboardLayout> {
        val layouts = json.decodeFromString<KeyboardCatalog>(raw).layouts
        return fallbackKeyboards() + layouts.filterValues { layout -> layout.rows.any { it.isNotEmpty() } }
    }

    fun exportPresetJson(preset: VkPlanPreset): String =
        json.encodeToString(preset)

    fun importPresetJson(rawJson: String): VkPlanPreset? =
        runCatching { json.decodeFromString<VkPlanPreset>(rawJson) }.getOrNull()

    fun fallbackPresets(): List<VkPlanPreset> = listOf(
        VkPlanPreset(
            id = "fps-pro",
            name = "FPS 战术竞技",
            subtitle = "WASD 疾跑轮盘 + 开火/开镜 + 滚轮切枪",
            controls = listOf(
                VkControlSpec(id = "move_wheel", type = "direction_wheel", label = "WASD", relX = 18f, relY = 68f, radiusDp = 68, sprintLock = true),
                VkControlSpec(id = "mouse_left", type = "mouse_button", label = "开火", mouseButton = 1, relX = 82f, relY = 68f, radiusDp = 36, draggableAim = true),
                VkControlSpec(id = "mouse_right", type = "mouse_button", label = "开镜", mouseButton = 3, relX = 90f, relY = 44f, radiusDp = 26),
                VkControlSpec(id = "key_space", type = "single_key", label = "跳跃", vkCode = 32, relX = 73f, relY = 82f, radiusDp = 24),
                VkControlSpec(id = "key_r", type = "single_key", label = "换弹", vkCode = 82, relX = 74f, relY = 48f, radiusDp = 22),
                VkControlSpec(id = "key_f", type = "single_key", label = "F", vkCode = 70, relX = 66f, relY = 62f, radiusDp = 22),
                VkControlSpec(id = "key_esc", type = "single_key", label = "Esc", vkCode = 27, relX = 7f, relY = 15f, radiusDp = 20),
                VkControlSpec(id = "wheel_scroll", type = "scroll_strip", label = "滚轮", relX = 94f, relY = 68f, radiusDp = 24),
            )
        ),
        VkPlanPreset(
            id = "arpg-moba",
            name = "ARPG / 动作开放世界",
            subtitle = "WASD 轮盘 + 战技/爆发/闪避快捷盘",
            controls = listOf(
                VkControlSpec(id = "move_wheel", type = "direction_wheel", label = "WASD", relX = 18f, relY = 70f, radiusDp = 66, sprintLock = true),
                VkControlSpec(id = "mouse_left", type = "mouse_button", label = "普攻", mouseButton = 1, relX = 82f, relY = 74f, radiusDp = 34, draggableAim = true),
                VkControlSpec(id = "key_shift", type = "single_key", label = "闪避", vkCode = 16, relX = 71f, relY = 84f, radiusDp = 25),
                VkControlSpec(id = "key_e", type = "single_key", label = "战技 E", vkCode = 69, relX = 73f, relY = 58f, radiusDp = 25),
                VkControlSpec(id = "key_q", type = "single_key", label = "爆发 Q", vkCode = 81, relX = 81f, relY = 44f, radiusDp = 26),
            )
        ),
    )

    fun fallbackKeyboards(): Map<String, ExtendedKeyboardLayout> = mapOf(
        "windows" to ExtendedKeyboardLayout(
            title = "Windows 专业全键盘",
            rows = listOf(
                listOf(
                    ExtendedKeySpec("Esc", vk = 27),
                    ExtendedKeySpec("Tab", vk = 9),
                    ExtendedKeySpec("Win", vk = 91, sticky = true, modBit = 8),
                    ExtendedKeySpec("Ctrl", vk = 17, sticky = true, modBit = 2),
                    ExtendedKeySpec("Alt", vk = 18, sticky = true, modBit = 4),
                    ExtendedKeySpec("Shift", vk = 16, sticky = true, modBit = 1),
                    ExtendedKeySpec("Del", vk = 46),
                    ExtendedKeySpec("Enter", vk = 13, weight = 1.4f),
                )
            )
        ),
        "macos" to ExtendedKeyboardLayout(
            title = "macOS 原生快捷键键盘",
            rows = listOf(
                listOf(
                    ExtendedKeySpec("Esc", 27), ExtendedKeySpec("聚焦 ⌘Space", 32, 8, weight = 1.6f),
                    ExtendedKeySpec("复制 ⌘C", 67, 8, weight = 1.3f),
                    ExtendedKeySpec("粘贴 ⌘V", 86, 8, weight = 1.3f),
                    ExtendedKeySpec("撤销 ⌘Z", 90, 8, weight = 1.3f),
                    ExtendedKeySpec("切应用 ⌘Tab", 9, 8, weight = 1.5f), ExtendedKeySpec("⌫", 8),
                ),
                listOf(
                    ExtendedKeySpec("⌃ Ctrl", 17, sticky = true, modBit = 2),
                    ExtendedKeySpec("⌥ Opt", 18, sticky = true, modBit = 4),
                    ExtendedKeySpec("⇧ Shift", 16, sticky = true, modBit = 1),
                    ExtendedKeySpec("⌘ Cmd", 91, sticky = true, modBit = 8),
                    ExtendedKeySpec("Space", 32, weight = 2.2f), ExtendedKeySpec("Return", 13),
                    ExtendedKeySpec("←", 37), ExtendedKeySpec("↑", 38),
                    ExtendedKeySpec("↓", 40), ExtendedKeySpec("→", 39),
                ),
            ),
        ),
        "terminal" to ExtendedKeyboardLayout(
            title = "极客终端扩展键盘",
            rows = listOf(
                listOf(
                    ExtendedKeySpec("Esc", vk = 27),
                    ExtendedKeySpec("Tab", vk = 9),
                    ExtendedKeySpec("Ctrl+C", vk = 67, mod = 2),
                    ExtendedKeySpec("tmux ^B", vk = 66, mod = 2),
                    ExtendedKeySpec("|", text = "|"),
                    ExtendedKeySpec("~", text = "~"),
                    ExtendedKeySpec("↑", vk = 38),
                    ExtendedKeySpec("↓", vk = 40),
                )
            )
        ),
    )
}
