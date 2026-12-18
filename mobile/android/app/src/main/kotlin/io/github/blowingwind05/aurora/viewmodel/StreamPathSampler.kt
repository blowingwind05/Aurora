// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import kotlinx.coroutines.delay

// Only the RPC leaves the session owner dispatcher. A restart may reuse the
// lease, so check the epoch again before touching the shared receive window.
internal suspend fun sampleStreamPath(
    lease: String,
    current: () -> Boolean,
    query: suspend (String) -> String,
    clock: () -> Long,
    observe: (String, Long, Long) -> Unit,
) {
    while (current()) {
        val requested = clock()
        val raw = query(lease)
        if (!current()) return
        val now = clock()
        observe(raw, requested, now)
        delay((3000L - (now - requested)).coerceAtLeast(1L))
    }
}
