// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.update

import com.github.luben.zstd.ZstdDictDecompress
import com.github.luben.zstd.ZstdInputStreamNoFinalizer
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker.ReleaseInfo
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.nio.channels.FileChannel
import java.security.MessageDigest

// Revalidate cached URLs. A mirrored retry must match the original size and digest.
internal fun downloadUrls(release: ReleaseInfo): List<String> {
    val github = AuroraUpdateChecker.GITHUB_DOWNLOAD
    val cnb = AuroraUpdateChecker.CNB_DOWNLOAD
    val base = listOf(github, cnb).firstOrNull { release.url.startsWith(it) } ?: throw InvalidApk()
    val suffix = release.url.removePrefix(base)
    if (!Regex("""[vV]?\d+(?:\.\d+){1,3}/Aurora-Android-\d+(?:\.\d+){2,3}\.apk""").matches(suffix) ||
        suffix.substringAfter('/') != "Aurora-Android-${release.version}.apk") throw InvalidApk()
    val patch = release.patch
    val selected = if (patch == null) suffix else {
        if (!patch.from.matches(Regex("""\d+(?:\.\d+){2,3}"""))) throw InvalidApk()
        val name = "Aurora-Android-${patch.from}-to-${release.version}.apk.zst"
        val path = suffix.substringBefore('/') + "/" + name
        if (patch.url != base + path) throw InvalidApk()
        path
    }
    return listOf(github + selected, cnb + selected)
}

// Select before starting any network transfer. Never change the asset during retry.
internal fun selectUpdate(release: ReleaseInfo, base: File?, active: () -> Unit): ReleaseInfo {
    val patch = release.patch ?: return release
    val full = release.copy(patch = null)
    if (base == null || base.length() !in 1..Int.MAX_VALUE.toLong()) return full
    val digest = MessageDigest.getInstance("SHA-256")
    val buffer = ByteArray(128 * 1024)
    try {
        base.inputStream().use { input ->
            while (true) {
                active()
                val n = input.read(buffer)
                if (n < 0) break
                digest.update(buffer, 0, n)
            }
        }
    } catch (_: IOException) {
        return full
    }
    return if (digest.hexDigest().equals(patch.baseSha256, true)) release else full
}

internal suspend fun withVerifiedPatch(
    directory: File, release: ReleaseInfo, active: () -> Unit, progress: (Int) -> Unit,
    fetch: suspend (ReleaseInfo, () -> Unit, (InputStream) -> Unit) -> Unit, apply: (File) -> Unit,
) {
    val patch = requireNotNull(release.patch)
    val file = File.createTempFile("aurora-update-", ".zst", directory)
    val transfer = ApkTransfer(patch.size, patch.sha256)
    try {
        fetch(release, active) { input ->
            if (input.resumeOffset > 0 && file.length() != input.resumeOffset) throw InvalidApk()
            java.io.FileOutputStream(file, input.resumeOffset > 0).use { output ->
                transfer.copy(input, output, active) { progress(it * 75 / 100) }
            }
        }
        active()
        progress(75)
        apply(file)
    } finally {
        file.delete()
    }
}

// --patch-from uses the original APK as a raw dictionary. Keep it file-backed
// and referenced by the decoder, without copying the entire APK onto the heap.
internal fun restoreApk(base: File, patch: File, consume: (InputStream) -> Unit) {
    val mapped = base.inputStream().channel.use {
        it.map(FileChannel.MapMode.READ_ONLY, 0, it.size())
    }
    try {
        // Keep the mapping strongly reachable through native dictionary teardown
        // even on older Android releases without Reference.reachabilityFence.
        synchronized(mapped) {
            ZstdDictDecompress(mapped, true).use { dictionary ->
                patch.inputStream().use { input ->
                    ZstdInputStreamNoFinalizer(input).use { decoder ->
                        decoder.setLongMax(27)
                        decoder.setDict(dictionary)
                        consume(decoder)
                    }
                }
            }
        }
    } catch (error: LinkageError) {
        throw IOException("Zstd decoder unavailable", error)
    }
}
