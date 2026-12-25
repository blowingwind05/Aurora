// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import com.sun.net.httpserver.HttpServer
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker
import io.github.blowingwind05.aurora.update.downloadUrls
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.Protocol
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import kotlinx.coroutines.async
import kotlinx.coroutines.runBlocking
import kotlinx.serialization.json.Json
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.net.InetSocketAddress
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicReference

class AuroraUpdateCheckerTest {

    @OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
    @Test
    fun bothManifestsStartImmediatelyAndShareDeadline() = kotlinx.coroutines.test.runTest {
        val checker = AuroraUpdateChecker
        val calls = mutableListOf<okhttp3.Call>()
        val client = checker.updateClient(false).eventListener(object : okhttp3.EventListener() {
            override fun callStart(call: okhttp3.Call) {
                calls.add(call)
            }
        }).addInterceptor { chain ->
            while (!chain.call().isCanceled()) Thread.sleep(5)
            throw java.io.IOException("cancelled")
        }.build()
        val request = async(start = kotlinx.coroutines.CoroutineStart.UNDISPATCHED) {
            checker.request("0.8.1", checker.LATEST_RELEASE_URL, 8000, true, client)
        }
        assertEquals(setOf(checker.LATEST_RELEASE_URL, checker.CNB_RELEASE_URL),
            calls.map { it.request().url.toString() }.toSet())
        assertEquals(checker.TIMEOUT_ERROR, request.await().message)
        assertEquals(8000L, testScheduler.currentTime)
        assertTrue(calls.all { it.isCanceled() })
    }

    @Test
    fun mirrorSelectionAndRedirects() = runBlocking {
        val checker = AuroraUpdateChecker
        val name = "Aurora-Android-0.8.2.apk"
        val suffix = "v0.8.2/$name"
        val github = checker.GITHUB_DOWNLOAD + suffix
        val cnb = checker.CNB_DOWNLOAD + suffix
        val cdn = "https://asset.cnb.cool/assets/t/example"
        suspend fun query(winner: String?, asset: String, version: String = "0.8.1"): AuroraUpdateChecker.UpdateResult {
            val started = java.util.concurrent.CountDownLatch(2)
            val loser = AtomicReference<okhttp3.Call>()
            val client = checker.updateClient(false).addInterceptor { chain ->
                val url = chain.request().url.toString()
                val response = Response.Builder().request(chain.request()).protocol(Protocol.HTTP_1_1).message("test")
                if (url != cdn) {
                    if (winner != null && url != winner) loser.set(chain.call())
                    started.countDown()
                    if (!started.await(2, java.util.concurrent.TimeUnit.SECONDS)) throw java.io.IOException("serial")
                    if (winner != null && url != winner) {
                        while (!chain.call().isCanceled()) Thread.sleep(5)
                        throw java.io.IOException("cancelled")
                    }
                    if (url == checker.CNB_RELEASE_URL) return@addInterceptor response.code(302)
                        .header("Location", cdn).body("".toResponseBody()).build()
                }
                val json = """{"draft":false,"prerelease":false,"tag_name":"v0.8.2","assets":[
                    {"name":"$name","size":123,"digest":"sha256:${"a".repeat(64)}","browser_download_url":"$asset"}]}"""
                response.code(200).body(json.toResponseBody()).build()
            }.build()
            val result = checker.request(version, checker.LATEST_RELEASE_URL, 3000, true, client)
            if (winner != null) assertTrue(loser.get().isCanceled())
            return result
        }
        for ((source, asset) in listOf(checker.CNB_RELEASE_URL to cnb, checker.LATEST_RELEASE_URL to github)) {
            val expected = if (source == checker.CNB_RELEASE_URL) "cnb" else "github"
            val available = query(source, asset)
            assertEquals(expected, available.source)
            val current = query(source, asset, "0.8.2")
            assertEquals(checker.UP_TO_DATE, current.message)
            assertNull(current.release)
            assertEquals(expected, current.source)
            assertTrue(current.elapsedMs in 0L..3000L)
            val release = requireNotNull(available.release)
            assertEquals(asset, release.url)
            assertEquals(listOf(github, cnb), downloadUrls(release))
        }
        assertNull(query(null, "https://invalid.example").release)
        assertEquals(cnb, query(null, cnb).release?.url)
        for (bad in listOf("http://asset.cnb.cool", "https://asset.cnb.cool.evil.org",
            "https://asset.cnb.cool:444", "https://user@asset.cnb.cool", "https://cnb.cool/other")) {
            assertTrue(!checker.trustedRedirect(bad.toHttpUrl(), true, true))
        }
        assertTrue(checker.trustedRedirect(cdn.toHttpUrl(), true, true))
        assertTrue(!checker.trustedRedirect(cdn.toHttpUrl(), false, true))
    }

    @Test
    fun query_validatesReleaseInOneRequestAndSupportsCaching() = runBlocking {
        val name = "Aurora-Android-0.8.1.apk"
        val url = "https://github.com/blowingwind05/Aurora/releases/download/v0.8.1/$name"
        val hash = "Ab09".repeat(16)
        val apk = """{"name":"$name","browser_download_url":"$url","size":12345,"digest":"sha256:$hash"}"""
        fun release(assets: String) = """
            {"draft":false,"prerelease":false,"tag_name":"v0.8.1",
             "body":"## 更新\n- **修复** [连接](https://example.org)\n> `版本` ~~旧~~",
             "assets":[$assets]}
        """.trimIndent()
        val requests = AtomicInteger()
        val response = AtomicReference<String>()
        val server = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        server.createContext("/latest") { ex ->
            requests.incrementAndGet()
            val body = response.get().toByteArray()
            ex.sendResponseHeaders(200, body.size.toLong())
            ex.responseBody.use { it.write(body) }
        }
        server.start()
        try {
            assertEquals("https://raw.githubusercontent.com/blowingwind05/Aurora/main/updates/latest.json", AuroraUpdateChecker.LATEST_RELEASE_URL)
            suspend fun query(json: String, current: String = "0.8.0"): AuroraUpdateChecker.UpdateResult {
                response.set(json)
                val before = requests.get()
                val result = AuroraUpdateChecker.query(current, "http://127.0.0.1:${server.address.port}/latest")
                assertEquals(before + 1, requests.get())
                return result
            }
            val patchName = "Aurora-Android-0.8.0-to-0.8.1.apk.zst"
            val patch = apk.replace(name, patchName).dropLast(1) + ""","base_digest":"sha256:$hash"}"""
            val patched = requireNotNull(query(release("$apk,$patch")).release)
            assertEquals(url.replace(name, patchName), patched.patch?.url)
            assertEquals(hash.lowercase(), patched.patch?.baseSha256)
            assertEquals(patched, Json.decodeFromString<AuroraUpdateChecker.ReleaseInfo>(Json.encodeToString(patched)))
            assertNull(query(release("$apk,$patch"), "0.7.0").release?.patch)
            val bases = listOf("0.8.4", "0.8.3", "0.8.2")
            val deltas = bases.mapIndexed { index, base ->
                val filename = "Aurora-Android-$base-to-0.8.5.apk.zst"
                apk.replace(name, filename).replace("v0.8.1/", "v0.8.5/").dropLast(1) +
                    ""","base_digest":"sha256:${index.toString().repeat(64)}"}"""
            }
            val full = apk.replace("0.8.1", "0.8.5")
            val window = release((deltas + full).joinToString(",")).replace("v0.8.1", "v0.8.5")
            val fullUrl = url.replace("0.8.1", "0.8.5")
            for ((index, base) in bases.withIndex()) {
                val selected = requireNotNull(query(window, base).release)
                assertEquals(fullUrl, selected.url)
                val direct = requireNotNull(selected.patch)
                assertEquals(base, direct.from)
                assertEquals(index.toString().repeat(64), direct.baseSha256)
                assertEquals(fullUrl.replace("0.8.5.apk", "$base-to-0.8.5.apk.zst"), direct.url)
            }
            val outside = requireNotNull(query(window, "0.8.1").release)
            assertEquals(fullUrl, outside.url)
            assertNull(outside.patch)
            for (bad in listOf("$patch,$patch", patch.replace("base_digest", "missing"),
                patch.replace("github.com", "github.com.invalid"), patch.replace("12345", "0"),
                patch.replace("sha256:", "sha1:"))) {
                assertNull(query(release("$apk,$bad")).release)
            }
            val temp = apk.replace(".apk", "-debug.apk")
            val result = query(release("$temp,$apk"))
            assertEquals("发现新版本 0.8.1。", result.message)
            val info = requireNotNull(result.release)
            assertEquals(AuroraUpdateChecker.ReleaseInfo(
                "0.8.1", "更新\n修复 连接\n版本 旧", 12345L, url, hash.lowercase(),
            ), info)
            assertEquals(info, Json.decodeFromString<AuroraUpdateChecker.ReleaseInfo>(Json.encodeToString(info)))
            for ((assets, reason) in listOf(
                "" to "正式版", temp to "正式版", "$apk,$apk" to "正式版",
                apk.replace("0.8.1.apk", "0.8.2.apk") to "正式版",
                apk.replace("https:", "http:") to "地址",
                apk.replace("github.com", "github.com.example.org") to "地址",
                apk.replace("blowingwind05", "another") to "地址",
                apk.replace("v0.8.1/", "v0.8.0/") to "地址",
                apk.replace(url, "$url?redirect=1") to "地址",
                apk.replace("sha256:", "sha1:") to "SHA-256",
                apk.replace(hash, hash.drop(1)) to "SHA-256",
                apk.replace(hash, "g".repeat(64)) to "SHA-256",
                apk.replace("digest", "missing") to "SHA-256",
                apk.replace("12345", "0") to "大小",
                apk.replace("12345", "-1") to "大小",
                apk.replace("12345", "1.5") to "大小",
                apk.replace("12345", "\"12345\"") to "大小",
                apk.replace("12345", "9223372036854775808") to "大小",
            )) {
                val error = query(release(assets))
                assertNull(error.release)
                assertTrue(error.message, error.message.contains(reason))
            }
            for (flag in listOf("draft", "prerelease")) {
                val blocked = query(release(apk).replace("\"$flag\":false", "\"$flag\":true"))
                assertEquals(AuroraUpdateChecker.UpdateResult(AuroraUpdateChecker.NO_STABLE_RELEASE), blocked)
            }
            assertEquals(AuroraUpdateChecker.UpdateResult(AuroraUpdateChecker.UP_TO_DATE, valid = true), query(release(""), "0.8.1"))
            assertNull(query(release(apk), "0.8.2").release)
        } finally {
            server.stop(0)
        }
    }

    private fun releaseJson(tag: String): ByteArray =
        """{"draft":false,"prerelease":false,"tag_name":"$tag"}""".toByteArray(Charsets.UTF_8)

    @Test
    fun parseVersion_andReleaseMessages_matchDesktopAuroraMore() {
        val current = AuroraUpdateChecker.parseVersion("0.8.0")!!
        assertEquals("0.8.0", current.displayString())
        assertEquals("Aurora/0.8.0.0", current.userAgent())
        assertEquals("0.8.0.1", AuroraUpdateChecker.parseVersion("0.8.0.1")!!.displayString())
        assertNull(AuroraUpdateChecker.parseVersion(""))
        assertNull(AuroraUpdateChecker.parseVersion("8"))
        assertNull(AuroraUpdateChecker.parseVersion("0.8.0.0.0"))
        assertNull(AuroraUpdateChecker.parseVersion("0.8-alpha"))
        assertNull(AuroraUpdateChecker.parseVersion("2147483648.0"))
        assertNull(AuroraUpdateChecker.parseVersion("0.-8"))

        val cases = listOf(
            Triple(releaseJson(" V0.8.0.1 "), 200, "发现新版本 0.8.0.1。"),
            Triple(releaseJson("v0.8"), 200, AuroraUpdateChecker.UP_TO_DATE),
            Triple(releaseJson("\u3000V0.8\u00a0"), 200, AuroraUpdateChecker.UP_TO_DATE),
            Triple(releaseJson(""), 200, AuroraUpdateChecker.UNRECOGNIZED_VERSION),
            Triple("""{"draft":"false","prerelease":false,"tag_name":"9.9"}""".toByteArray(), 200, AuroraUpdateChecker.NO_STABLE_RELEASE),
            Triple("""{"draft":true,"prerelease":false,"tag_name":"bad"}""".toByteArray(), 200, AuroraUpdateChecker.NO_STABLE_RELEASE),
            Triple(releaseJson("0.8.0.0"), 200, AuroraUpdateChecker.UP_TO_DATE),
            Triple(releaseJson("0.10"), 200, "发现新版本 0.10.0。"),
            Triple(releaseJson("0.7.9.1"), 200, "当前版本高于已发布的正式版本 0.7.9.1。"),
            Triple(releaseJson("v +0 . 08. -0"), 200, AuroraUpdateChecker.UP_TO_DATE),
            Triple(releaseJson("2147483648.0"), 200, AuroraUpdateChecker.UNRECOGNIZED_VERSION),
            Triple(releaseJson("0.-8"), 200, AuroraUpdateChecker.UNRECOGNIZED_VERSION),
            Triple(releaseJson("8"), 200, AuroraUpdateChecker.UNRECOGNIZED_VERSION),
            Triple(releaseJson("0.8.0.0.0"), 200, AuroraUpdateChecker.UNRECOGNIZED_VERSION),
            Triple(releaseJson("0.8-rc.1"), 200, AuroraUpdateChecker.UNRECOGNIZED_VERSION),
            Triple("""{"draft":true,"prerelease":false,"tag_name":"9.9"}""".toByteArray(), 200, AuroraUpdateChecker.NO_STABLE_RELEASE),
            Triple("""{"draft":false,"prerelease":true,"tag_name":"9.9"}""".toByteArray(), 200, AuroraUpdateChecker.NO_STABLE_RELEASE),
            Triple("""{"draft":false,"tag_name":"9.9"}""".toByteArray(), 200, AuroraUpdateChecker.NO_STABLE_RELEASE),
            Triple("""{"draft":false,"prerelease":0,"tag_name":"9.9"}""".toByteArray(), 200, AuroraUpdateChecker.NO_STABLE_RELEASE),
            Triple("""{"draft":false,"prerelease":false,"tag_name":8}""".toByteArray(), 200, AuroraUpdateChecker.NO_STABLE_RELEASE),
            Triple("true".toByteArray(), 200, AuroraUpdateChecker.NO_STABLE_RELEASE),
            Triple("{".toByteArray(), 200, AuroraUpdateChecker.INVALID_JSON_ERROR),
            Triple(ByteArray(0), 404, AuroraUpdateChecker.NOT_FOUND_RELEASE),
            Triple(ByteArray(0), 429, "无法检查更新。更新源返回 HTTP 429。"),
            Triple(releaseJson("99.9"), 302, "无法检查更新。更新源返回 HTTP 302。"),
            Triple(releaseJson("0.8"), 201, AuroraUpdateChecker.UP_TO_DATE),
        )

        for ((body, status, expected) in cases) {
            assertEquals(expected, AuroraUpdateChecker.evaluateHttpResponse(status, body, "0.8.0"))
        }
        assertEquals(
            AuroraUpdateChecker.UNKNOWN_CURRENT_VERSION,
            AuroraUpdateChecker.evaluateHttpResponse(200, releaseJson("0.8.0"), ""),
        )
    }

    @Test
    fun checkLatestRelease_enforcesHeadersNoRedirectSizeLimitAndTimeout() = runBlocking {
        val capturedUa = AtomicReference<String?>()
        val capturedAccept = AtomicReference<String?>()
        val capturedApiVersion = AtomicReference<String?>()
        val capturedEncoding = AtomicReference<String?>()

        val server = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        server.createContext("/latest") { ex ->
            capturedUa.set(ex.requestHeaders.getFirst("User-Agent"))
            capturedAccept.set(ex.requestHeaders.getFirst("Accept"))
            capturedApiVersion.set(ex.requestHeaders.getFirst("X-GitHub-Api-Version"))
            capturedEncoding.set(ex.requestHeaders.getFirst("Accept-Encoding"))
            val body = releaseJson("v0.9.0")
            ex.sendResponseHeaders(200, body.size.toLong())
            ex.responseBody.use { it.write(body) }
        }
        server.createContext("/redirect") { ex ->
            ex.responseHeaders.add("Location", "/latest")
            ex.sendResponseHeaders(302, -1)
            ex.close()
        }
        server.createContext("/not-found") { ex ->
            ex.sendResponseHeaders(404, -1)
            ex.close()
        }
        server.createContext("/too-large") { ex ->
            val oversized = ByteArray(AuroraUpdateChecker.RESPONSE_LIMIT + 1) { ' '.code.toByte() }
            ex.sendResponseHeaders(200, oversized.size.toLong())
            ex.responseBody.use { it.write(oversized) }
        }
        server.createContext("/slow") { ex ->
            ex.sendResponseHeaders(200, 0)
            runCatching {
                ex.responseBody.use { out ->
                    out.write("{".toByteArray())
                    out.flush()
                    Thread.sleep(1500)
                }
            }
        }
        server.start()
        try {
            val base = "http://127.0.0.1:${server.address.port}"
            assertEquals("发现新版本 0.9.0。", AuroraUpdateChecker.checkLatestRelease("0.8.0", "$base/latest"))
            assertEquals("Aurora/0.8.0.0", capturedUa.get())
            assertEquals("application/json", capturedAccept.get())
            assertNull(capturedApiVersion.get())
            assertEquals("identity", capturedEncoding.get())

            assertEquals("无法检查更新。更新源返回 HTTP 302。", AuroraUpdateChecker.checkLatestRelease("0.8.0", "$base/redirect"))
            assertEquals(AuroraUpdateChecker.NOT_FOUND_RELEASE, AuroraUpdateChecker.checkLatestRelease("0.8.0", "$base/not-found"))
            assertEquals(AuroraUpdateChecker.NETWORK_ERROR, AuroraUpdateChecker.checkLatestRelease("0.8.0", "$base/too-large"))
            assertEquals(AuroraUpdateChecker.TIMEOUT_ERROR, AuroraUpdateChecker.checkLatestRelease("0.8.0", "$base/slow", timeoutMs = 300))
            assertEquals(AuroraUpdateChecker.UNKNOWN_CURRENT_VERSION, AuroraUpdateChecker.checkLatestRelease("", "$base/latest"))
        } finally {
            server.stop(0)
        }
    }
}
