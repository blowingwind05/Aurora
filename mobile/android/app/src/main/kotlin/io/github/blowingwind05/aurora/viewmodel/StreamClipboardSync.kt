// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import android.content.ClipDescription

internal fun clipboardPreference(account: String, uuid: String, pin: String): String =
    "clipboard_${account.length}:$account:${uuid.lowercase()}:${pin.lowercase()}"

internal const val REMOTE_CLIP = "Aurora Remote Clipboard"

internal fun ClipDescription.shareable(): Boolean {
    val flags = extras
    return label?.toString() != REMOTE_CLIP &&
        flags?.getBoolean("android.content.extra.IS_SENSITIVE") != true &&
        flags?.getBoolean("android.content.extra.IS_PASSWORD") != true &&
        flags?.getBoolean("android.content.extra.PASSWORD") != true
}
