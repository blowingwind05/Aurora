// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.update

import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.security.MessageDigest

internal const val CHECK_INTERVAL = 60 * 60 * 1000L

internal fun untilNextCheck(last: Long, now: Long): Long =
    if (last <= 0L || now < last) 0L else (CHECK_INTERVAL - (now - last)).coerceAtLeast(0L)

internal fun shouldPresent(version: String, seen: Set<String>, manual: Boolean) =
    version.isNotBlank() && (manual || version !in seen)

internal class InvalidApk : IOException("APK size or SHA-256 mismatch")

// 100% denotes a verified session, never just the end of the network transfer.
internal fun transferApk(
    input: InputStream, output: OutputStream, size: Long, sha256: String,
    checkActive: () -> Unit = {}, progress: (Int) -> Unit,
) {
    ApkTransfer(size, sha256).copy(input, output, checkActive, progress)
}

internal val InputStream.resumeOffset get() = (this as? DownloadInput)?.offset ?: 0L

// One digest per logical asset. Only an accepted partial response preserves the prefix.
internal class ApkTransfer(private val size: Long, private val sha256: String) {
    private val hash = MessageDigest.getInstance("SHA-256")
    private var total = 0L
    private var last = -1

    fun copy(input: InputStream, output: OutputStream, checkActive: () -> Unit, progress: (Int) -> Unit) {
        if (input.resumeOffset == 0L) {
            hash.reset()
            total = 0
            last = -1
        }
        if (input.resumeOffset != total) throw InvalidApk()
        if (size <= 0 || sha256.length != 64) throw InvalidApk()
        val buffer = ByteArray(128 * 1024)
        while (true) {
            checkActive()
            val n = input.read(buffer)
            if (n < 0) break
            total += n
            if (total > size) throw InvalidApk()
            output.write(buffer, 0, n)
            hash.update(buffer, 0, n)
            val percent = (total * 100 / size).toInt().coerceAtMost(99)
            if (last != percent) {
                last = percent
                progress(percent)
            }
        }
        val actual = hash.hexDigest()
        if (total != size || !actual.equals(sha256, ignoreCase = true)) throw InvalidApk()
    }
}

internal fun MessageDigest.hexDigest() = digest().joinToString("") { "%02x".format(it) }
