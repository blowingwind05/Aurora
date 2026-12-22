// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.viewmodel.clipboardPreference
import org.junit.Assert.*
import org.junit.Test

class ClipboardSyncTest {
    @Test fun preferenceIsolation() {
        val key = clipboardPreference("a", "b", "c")
        assertNotEquals(key, clipboardPreference("other", "b", "c"))
        assertNotEquals(key, clipboardPreference("a", "other", "c"))
        assertNotEquals(key, clipboardPreference("a", "b", "other"))
    }
}
