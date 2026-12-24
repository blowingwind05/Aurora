// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import com.sun.net.httpserver.HttpServer
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker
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
            assertEquals(AuroraUpdateChecker.UpdateResult(AuroraUpdateChecker.UP_TO_DATE), query(release(""), "0.8.1"))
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
            Triple(ByteArray(0), 429, "无法检查更新。GitHub 返回 HTTP 429。"),
            Triple(releaseJson("99.9"), 302, "无法检查更新。GitHub 返回 HTTP 302。"),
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

            assertEquals("无法检查更新。GitHub 返回 HTTP 302。", AuroraUpdateChecker.checkLatestRelease("0.8.0", "$base/redirect"))
            assertEquals(AuroraUpdateChecker.NOT_FOUND_RELEASE, AuroraUpdateChecker.checkLatestRelease("0.8.0", "$base/not-found"))
            assertEquals(AuroraUpdateChecker.NETWORK_ERROR, AuroraUpdateChecker.checkLatestRelease("0.8.0", "$base/too-large"))
            assertEquals(AuroraUpdateChecker.TIMEOUT_ERROR, AuroraUpdateChecker.checkLatestRelease("0.8.0", "$base/slow", timeoutMs = 300))
            assertEquals(AuroraUpdateChecker.UNKNOWN_CURRENT_VERSION, AuroraUpdateChecker.checkLatestRelease("", "$base/latest"))
        } finally {
            server.stop(0)
        }
    }
}
