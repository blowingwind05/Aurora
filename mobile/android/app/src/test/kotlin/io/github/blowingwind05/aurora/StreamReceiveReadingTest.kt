// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.ui.screens.receiveReading
import org.junit.Assert.assertEquals
import org.junit.Test

class StreamReceiveReadingTest {
    @Test fun formatsMeasuredUnits() {
        assertEquals("59.9 FPS · 12.35 Mbps", receiveReading(AuroraNative.ReceiveStats(5994, 12345)))
        assertEquals("60.0 FPS · 0.75 Mbps", receiveReading(AuroraNative.ReceiveStats(5999, 750)))
    }

    @Test fun distinguishesMissingFromZero() {
        assertEquals("0.0 FPS · 0.00 Mbps", receiveReading(AuroraNative.ReceiveStats(0, 0)))
        assertEquals("— FPS · — Mbps", receiveReading(null))
        if (!AuroraNative.isJniLoaded) assertEquals(null, AuroraNative.getReceiveStats())
    }
}
