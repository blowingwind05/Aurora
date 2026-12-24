// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import android.graphics.PixelFormat
import android.media.ImageReader
import android.os.SystemClock
import androidx.test.platform.app.InstrumentationRegistry
import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.media.Software444
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class Software444SurfaceTest {
    @Test fun chromaSurvivesTwoDecoderLifetimesOnOneSurface() {
        assertTrue(AuroraNative.isJniLoaded)
        // Lossless IDR: Y=126, V=128, U alternates between 64 and 192 every pixel.
        val frame = InstrumentationRegistry.getInstrumentation().context.assets
            .open("chroma-444.265").use { it.readBytes() }
        ImageReader.newInstance(128, 96, PixelFormat.RGBA_8888, 3).use { reader ->
            repeat(2) { index ->
                val decoder = Software444.create(reader.surface, 128, 96)
                assertTrue(decoder != 0L)
                try {
                    val number = 10 + index
                    assertEquals(number.toLong(), Software444.decode(decoder, frame, number))
                    val deadline = SystemClock.elapsedRealtime() + 2000
                    var image = reader.acquireLatestImage()
                    while (image == null && SystemClock.elapsedRealtime() < deadline) {
                        SystemClock.sleep(10)
                        image = reader.acquireLatestImage()
                    }
                    checkNotNull(image).use { output ->
                        val plane = output.planes.first()
                        val bytes = plane.buffer
                        fun blue(x: Int) = bytes.get(48 * plane.rowStride + x * plane.pixelStride + 2).toInt() and 255
                        for (x in 16 until 112 step 2) {
                            assertTrue("Chroma lost at column $x", blue(x + 1) - blue(x) > 150)
                        }
                    }
                } finally {
                    Software444.destroy(decoder)
                }
            }
        }
    }
}
