// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.core

internal object RoutePolicy {
    init { AuroraNative.isJniLoaded } // Also loads the portable JVM bindings.

    external fun checkFlags(active: Int, hasTailnet: Boolean, hasPublic: Boolean, publicCompared: Boolean,
                            weakMs: Long, sinceLastMs: Long, recovery: Boolean, first: Boolean): Int
    external fun pick(samples: IntArray, recovering: Boolean): Int
    external fun timeoutMs(round: Boolean): Int
    external fun transportLost(errorCode: Int): Boolean
    private external fun nativeWeakMs(): Long
    fun weakMs(): Long = if (AuroraNative.isJniLoaded) nativeWeakMs() else -1L
}
