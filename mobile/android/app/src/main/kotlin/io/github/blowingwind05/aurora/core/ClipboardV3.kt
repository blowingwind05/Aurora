// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.core

import io.github.blowingwind05.aurora.core.AuroraNative.Clipboard
import java.util.UUID
import kotlinx.serialization.json.*

internal const val MAX_PNG = 32 shl 20

internal fun clipId(value: String): String {
    require(value.length == 36)
    val id = UUID.fromString(value)
    require(id.toString().equals(value, ignoreCase = true) && id != UUID(0, 0))
    return value
}

internal sealed interface ClipContent {
    class Text(val value: String) : ClipContent
    class Png(val bytes: ByteArray) : ClipContent
}

// A null text denotes a deferred PNG. File manifests are never accepted on mobile.
internal class ClipOffer private constructor(val id: String, val size: Int, val text: String?) {
    fun params() = buildJsonObject {
        putJsonObject("offer") {
            put("id", id)
            put("kind", if (text == null) "png" else "text")
            put("size", size)
            if (text != null) put("text", text)
        }
    }

    companion object {
        private fun checked(id: String, kind: String, size: Long?, text: String?): ClipOffer {
            val code = when (kind) {
                "text" -> 1
                "png" -> 2
                else -> 0
            }
            val length = text?.let {
                require(Clipboard.validText(it))
                it.encodeToByteArray(throwOnInvalidSequence = true).size.toLong()
            } ?: -1L
            val bytes = size ?: length
            require(Clipboard.validOffer(code, bytes, length))
            return ClipOffer(clipId(id), bytes.toInt(), text)
        }

        fun local(content: ClipContent): ClipOffer {
            val id = UUID.randomUUID().toString()
            return when (content) {
                is ClipContent.Text -> checked(id, "text", null, content.value)
                is ClipContent.Png -> checked(id, "png", content.bytes.size.toLong(), null)
            }
        }

        fun remote(offer: JsonObject): ClipOffer {
            require(offer.keys.all { it in setOf("id", "kind", "size", "text") })
            val size = offer.getValue("size").jsonPrimitive
            require(!size.isString)
            val text = offer["text"]?.jsonPrimitive?.also { require(it.isString) }?.content
            return checked(offer.getValue("id").jsonPrimitive.content,
                offer.getValue("kind").jsonPrimitive.content, size.long, text)
        }
    }
}
