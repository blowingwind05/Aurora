// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import com.sun.net.httpserver.HttpServer
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import java.net.InetSocketAddress
import java.util.concurrent.atomic.AtomicReference

class AuroraUpdateCheckerTest {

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
            assertEquals("application/vnd.github+json", capturedAccept.get())
            assertEquals("2022-11-28", capturedApiVersion.get())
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
