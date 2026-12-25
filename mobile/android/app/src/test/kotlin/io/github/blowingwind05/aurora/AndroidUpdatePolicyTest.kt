// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.update

import android.content.pm.PackageInstaller
import java.io.ByteArrayOutputStream
import java.security.MessageDigest
import java.util.concurrent.CancellationException
import org.junit.Assert.*
import org.junit.Test

class AndroidUpdatePolicyTest {
    @Test fun pendingActionOpensSystemConfirmationAndWaitsForFinalResult() {
        val events = mutableListOf<String>()
        fun receive(status: Int) = handleInstallStatus(
            status, { events.add("confirm") }, { events.add("success") }, { fail(it) },
        )
        receive(PackageInstaller.STATUS_PENDING_USER_ACTION)
        assertEquals(listOf("confirm"), events)
        receive(PackageInstaller.STATUS_SUCCESS)
        assertEquals(listOf("confirm", "success"), events)
    }

    @Test fun missingOrRejectedConfirmationEndsTheAttempt() {
        for (error in listOf(IllegalArgumentException(), SecurityException())) {
            val failures = mutableListOf<String>()
            handleInstallStatus(
                PackageInstaller.STATUS_PENDING_USER_ACTION,
                { throw error }, { fail() }, { failures.add(it) },
            )
            assertEquals(listOf("无法打开系统安装确认，请重试"), failures)
        }
    }

    @Test fun cancellationAndFailuresDoNotLaunchAnotherPrompt() {
        for ((status, expected) in mapOf(
            PackageInstaller.STATUS_FAILURE_ABORTED to "已取消安装",
            PackageInstaller.STATUS_FAILURE_BLOCKED to "系统阻止了安装，请检查安装权限",
            PackageInstaller.STATUS_FAILURE_STORAGE to "存储空间不足",
            PackageInstaller.STATUS_FAILURE_CONFLICT to "无法覆盖安装，请检查应用签名",
            PackageInstaller.STATUS_FAILURE to "安装失败（1），请重试",
        )) {
            val failures = mutableListOf<String>()
            handleInstallStatus(status, { fail() }, { fail() }, { failures.add(it) })
            assertEquals(listOf(expected), failures)
        }
    }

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
