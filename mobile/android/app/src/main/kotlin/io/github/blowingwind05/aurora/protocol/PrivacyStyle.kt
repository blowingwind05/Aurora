// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import java.security.MessageDigest

internal sealed interface PrivacyStyle {
    data class Preset(val name: String) : PrivacyStyle

    class Image(val png: ByteArray) : PrivacyStyle {
        init { require(png.size in 1..MAX_BYTES) }
        val digest = MessageDigest.getInstance("SHA-256").digest(png).joinToString("") { "%02x".format(it) }
    }

    companion object {
        const val MAX_BYTES = 8 * 1024 * 1024
    }
}
