// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.update

import java.io.ByteArrayOutputStream
import java.security.MessageDigest
import java.util.concurrent.CancellationException
import org.junit.Assert.*
import org.junit.Test

class AndroidUpdatePolicyTest {
    @Test fun firstPresentationPerReleaseAndManualReplay() {
        val seen = setOf("0.8.1", "0.8.2")
        assertFalse(shouldPresent("0.8.2", seen, manual = false))
        assertTrue(shouldPresent("0.8.2", seen, manual = true))
        assertTrue(shouldPresent("0.8.3", seen, manual = false))
        assertFalse(shouldPresent("0.8.1", seen, manual = false))
        assertFalse(shouldPresent("", seen, manual = true))
    }

    @Test fun hourlyCheckCanResumeAndRecoverFromClockChanges() {
        assertEquals(0L, untilNextCheck(0, 1))
        assertEquals(0L, untilNextCheck(9000, 1000))
        assertEquals(1L, untilNextCheck(1, 3600000L))
        assertEquals(0L, untilNextCheck(1, 3600001L))
        assertEquals(0L, untilNextCheck(1, 7200001L))
    }

    private val bytes = ByteArray(600000) { it.toByte() }
    private val size = bytes.size.toLong()
    private val digest = MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it) }

    @Test fun writesOnceAndDoesNotClaimSuccessBeforeSync() {
        val out = ByteArrayOutputStream()
        val progress = mutableListOf<Int>()
        transferApk(bytes.inputStream(), out, size, digest) { progress.add(it) }
        assertArrayEquals(bytes, out.toByteArray())
        assertEquals(progress.distinct().sorted(), progress)
        assertEquals(99, progress.last())
    }

    @Test fun invalidDownloadsNeverReachInstall() {
        for ((n, hash) in listOf(size + 1 to digest, size - 1 to digest, size to "0".repeat(64))) {
            assertThrows(InvalidApk::class.java) {
                transferApk(bytes.inputStream(), ByteArrayOutputStream(), n, hash) {}
            }
        }
    }

    @Test fun cancelledTransferStopsAtTheCurrentBuffer() {
        val out = ByteArrayOutputStream()
        assertThrows(CancellationException::class.java) {
            transferApk(bytes.inputStream(), out, size, digest) { throw CancellationException() }
        }
        assertTrue(out.size() in 1 until bytes.size)
    }
}
