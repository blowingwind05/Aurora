// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.core

import io.github.blowingwind05.aurora.network.DirectSockets

internal object RoutePolicy {
    init { AuroraNative.isJniLoaded } // Also loads the portable JVM bindings.

    private external fun hasSystemIpv6Route(literal: String): Boolean
    fun hasIpv6Route(literal: String): Boolean =
        (':' in literal && DirectSockets.streamHandle(literal, 0) != 0L) || hasSystemIpv6Route(literal)
    external fun checkFlags(active: Int, hasTailnet: Boolean, hasPublic: Boolean,
                            networkChanged: Boolean, sinceLastMs: Long, recovery: Boolean, cooling: Boolean): Int
    external fun pick(samples: IntArray, recovering: Boolean): Int
    external fun timeoutMs(round: Boolean): Int
    external fun transportLost(errorCode: Int): Boolean
}
