// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.core.AuroraNative
import org.junit.Assert.*
import org.junit.Test

class AuroraViewportTest {
    @Test fun desktopRoundingAndEdges() {
        val vp = AuroraNative.computeViewport(1001f, 801f, 1920, 1080)
        assertEquals(AuroraNative.ViewportRect(0f, 118f, 1001f, 564f), vp)
        assertArrayEquals(floatArrayOf(1f, 0f), AuroraNative.mapPointer(vp, 1001f, 118f), 0f)
        assertTrue(AuroraNative.mapDirectTouch(vp, 1001f, 118f).insideVideo)
        assertFalse(AuroraNative.mapDirectTouch(vp, 1002f, 117f).insideVideo)
        assertArrayEquals(floatArrayOf(1f, 0f), AuroraNative.mapPointer(vp, 1002f, 117f), 0f)
    }

    @Test fun zoomedPanAndFractionalPen() {
        val vp = AuroraNative.computeViewport(1001f, 800f, 1920, 1080, 2f, 9999f, -9999f)
        assertEquals(AuroraNative.ViewportRect(0f, -328f, 2002f, 1128f), vp)
        assertArrayEquals(floatArrayOf(0.25f, 0.5f), AuroraNative.mapPointer(vp, 500.5f, 236f), 0f)
        assertEquals(32768, AuroraNative.mapDirectTouch(vp, 500.5f, 236f).normY)
    }
}
