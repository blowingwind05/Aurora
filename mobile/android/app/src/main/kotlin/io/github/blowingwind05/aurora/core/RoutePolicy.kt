// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.core

internal object RoutePolicy {
    init { AuroraNative.isJniLoaded } // Also loads the portable JVM bindings.

    external fun hasIpv6Route(literal: String): Boolean
    external fun checkFlags(active: Int, hasTailnet: Boolean, hasPublic: Boolean,
                            networkChanged: Boolean, sinceLastMs: Long, recovery: Boolean, cooling: Boolean): Int
    external fun pick(samples: IntArray, recovering: Boolean): Int
    external fun timeoutMs(round: Boolean): Int
    external fun transportLost(errorCode: Int): Boolean
}
