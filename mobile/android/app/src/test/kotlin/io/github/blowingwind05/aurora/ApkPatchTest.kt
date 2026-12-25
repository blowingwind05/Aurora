// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.update

import io.github.blowingwind05.aurora.network.AuroraUpdateChecker
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker.PatchInfo
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker.ReleaseInfo
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.security.MessageDigest
import java.util.Base64
import java.util.concurrent.CancellationException
import kotlinx.coroutines.runBlocking
import okhttp3.Protocol
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class ApkPatchTest {
    @get:Rule val temp = TemporaryFolder()

    private val old = ByteArray(256 * 1024) { it.toByte() }
    private val target = old.copyOfRange(0, 9987) + "new APK".toByteArray() + old.copyOfRange(10000, old.size)
    // zstd 1.5.5 -9 --long=27 --patch-from=old new
    private val delta = Base64.getDecoder().decode(
        "KLUv/aT6/wMAzAAAOG5ldyBBUEsDAADRA+ccwN9//g3gDICHQFUAAAABAPf/A9i5BgIarmIZ")
    private fun hash(data: ByteArray) = MessageDigest.getInstance("SHA-256").apply { update(data) }.hexDigest()
    private val prefix = AuroraUpdateChecker.GITHUB_DOWNLOAD + "v0.8.3/"
    private val patch = PatchInfo("0.8.2", delta.size.toLong(),
        prefix + "Aurora-Android-0.8.2-to-0.8.3.apk.zst", hash(delta), hash(old))
    private val release = ReleaseInfo("0.8.3", "", target.size.toLong(),
        prefix + "Aurora-Android-0.8.3.apk", hash(target), patch)

    @Test fun onlyExactSingleApkSelectsPatch() {
        val base = temp.newFile()
        base.writeBytes(old)
        assertEquals(release, selectUpdate(release, base) {})
        base.appendBytes(byteArrayOf(1))
        for (source in listOf(base, null)) {
            val selected = selectUpdate(release, source) {}
            assertNull(selected.patch)
            assertEquals(release.url, downloadUrls(selected).first())
        }
        assertThrows(CancellationException::class.java) {
            selectUpdate(release, base) { throw CancellationException() }
        }
    }

    private fun downloader(calls: MutableList<String>, offline: Boolean = false) =
        AssetDownloader(AuroraUpdateChecker.updateClient(true).eventListener(object : okhttp3.EventListener() {
            override fun callStart(call: okhttp3.Call) {
                calls.add(call.request().url.toString())
            }
        }).addInterceptor { chain ->
            val request = chain.request()
            if (offline || request.url.host == "github.com") throw IOException("offline")
            Response.Builder().request(request).protocol(Protocol.HTTP_1_1).message("test")
                .code(200).body(delta.toResponseBody()).build()
        }.build())

    @Test fun verifiesBothStagesAndRestoresCliPatch() = runBlocking {
        val base = temp.newFile().apply { writeBytes(old) }
        val output = ByteArrayOutputStream()
        val calls = mutableListOf<String>()
        withVerifiedPatch(temp.root, release, {}, {}, downloader(calls)::fetch) { file ->
            restoreApk(base, file) { input ->
                System.gc()
                transferApk(input, output, release.size, release.sha256) {}
            }
            assertThrows(InvalidApk::class.java) {
                restoreApk(base, file) { transferApk(it, ByteArrayOutputStream(), release.size, hash(old)) {} }
            }
        }
        assertEquals(setOf(patch.url, patch.url.replace(AuroraUpdateChecker.GITHUB_DOWNLOAD,
            AuroraUpdateChecker.CNB_DOWNLOAD)), calls.toSet())
        assertArrayEquals(target, output.toByteArray())
        assertEquals(listOf(base), temp.root.listFiles()!!.toList())
    }

    @Test fun failedDownloadsNeverRequestFullPackage() {
        val calls = mutableListOf<String>()
        assertThrows(IOException::class.java) {
            runBlocking {
                withVerifiedPatch(temp.root, release, {}, {}, downloader(calls, offline = true)::fetch) { fail() }
            }
        }
        assertEquals(2, calls.size)
        assertTrue(calls.all { it.endsWith(".apk.zst") })
        assertTrue(temp.root.listFiles()!!.isEmpty())
    }

    private fun verifyInTest(
        bytes: ByteArray, progress: (Int) -> Unit = {}, apply: (java.io.File) -> Unit = { fail() },
    ) = runBlocking {
        withVerifiedPatch(temp.root, release, {}, progress, { _, _, consume ->
            consume(bytes.inputStream())
        }, apply)
    }

    @Test fun corruptionCancellationAndDecoderFailureCleanUp() {
        for (bytes in listOf(delta.dropLast(1).toByteArray(), ByteArray(delta.size), delta + 1.toByte())) {
            assertThrows(InvalidApk::class.java) {
                verifyInTest(bytes)
            }
        }
        assertThrows(CancellationException::class.java) {
            verifyInTest(delta, progress = { throw CancellationException() })
        }
        assertThrows(IOException::class.java) {
            verifyInTest(delta) { throw IOException("decoder") }
        }
        assertTrue(temp.root.listFiles()!!.isEmpty())
    }
}
