// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.network

import io.github.blowingwind05.aurora.core.AuroraNative
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import java.io.ByteArrayOutputStream
import java.net.HttpURLConnection
import java.net.SocketTimeoutException
import java.net.URI
import java.util.concurrent.atomic.AtomicBoolean

/**
 * GitHub Releases update checker aligned with desktop's `AuroraMore.cpp`:
 * - Queries `https://api.github.com/repos/blowingwind05/Aurora/releases/latest`
 * - Enforces 1 MiB response ceiling, 8 s total deadline, no automatic redirects, no cookies
 * - Validates strict JSON schema (`draft == false`, `prerelease == false`, string `tag_name`)
 */
object AuroraUpdateChecker {

    const val LATEST_RELEASE_URL = "https://api.github.com/repos/blowingwind05/Aurora/releases/latest"
    const val RESPONSE_LIMIT = 1024 * 1024
    const val TIMEOUT_MS = 8000

    const val NETWORK_ERROR = "无法连接 GitHub，请检查网络后重试。"
    const val TIMEOUT_ERROR = "检查更新超时，请重试。"
    const val UNKNOWN_CURRENT_VERSION = "无法读取当前版本。"
    const val INVALID_JSON_ERROR = "无法读取 GitHub 的版本信息。"
    const val NO_STABLE_RELEASE = "GitHub 未返回可用的正式版本。"
    const val NOT_FOUND_RELEASE = "GitHub 未返回可用的正式版本（HTTP 404）。"
    const val UNRECOGNIZED_VERSION = "无法识别 GitHub 的正式版本号。"
    const val UP_TO_DATE = "当前已是最新版本"

    data class UpdateResult(val message: String, val release: ReleaseInfo? = null)

    @kotlinx.serialization.Serializable
    data class ReleaseInfo(
        val version: String,
        val notes: String,
        val size: Long,
        val url: String,
        val sha256: String,
    )

    data class AppVersion(
        val major: Int,
        val minor: Int,
        val patch: Int,
        val revision: Int = 0,
    ) : Comparable<AppVersion> {

        override fun compareTo(other: AppVersion): Int = AuroraNative.compareVersions(
            major, minor, patch, revision, other.major, other.minor, other.patch, other.revision,
        )

        fun displayString(): String =
            if (revision > 0) "$major.$minor.$patch.$revision" else "$major.$minor.$patch"

        fun userAgent(): String = "Aurora/$major.$minor.$patch.$revision"
    }

    fun parseVersion(text: String): AppVersion? {
        val values = AuroraNative.parseVersion(text.encodeToByteArray()) ?: return null
        return AppVersion(values[0], values[1], values[2], values[3])
    }

    // Same order as AURORA_UPDATE_* in aurora_session.h.
    private enum class Release { NO_STABLE, INVALID_TAG, AVAILABLE, CURRENT, AHEAD }

    private fun flag(value: JsonPrimitive?): Int = when (value?.takeUnless { it.isString }?.booleanOrNull) {
        false -> 0
        true -> 1
        null -> -1
    }

    private fun JsonObject.string(key: String): String? =
        (get(key) as? JsonPrimitive)?.takeIf { it.isString }?.content

    private val blockPrefix = Regex("""^(?:>\s*)*(?:#{1,6}\s+|[-*+]\s+|\d+[.)]\s+)?(?:\[[ xX]]\s+)?""")
    private val separator = Regex("""^(?:```|~~~).*|^(?:---+|\*\*\*+|___+)$""")
    private val link = Regex("""!?\[([^\[\]]*)]\([^()]*\)""")
    private val emphasis = Regex("""(\*\*?|~~|(?<!\w)__?)([^*_~]+)\1""")

    private fun plainNotes(body: String): String = body.lineSequence().map { line ->
        line.trim().replace(blockPrefix, "").replace(separator, "")
            .replace(link, "$1").replace(emphasis, "$2").replace("`", "").trim()
    }.joinToString("\n").replace(Regex("\n{3,}"), "\n\n").trim()

    private fun androidRelease(obj: JsonObject, tag: String, version: String, message: String): UpdateResult {
        val name = "Aurora-Android-$version.apk"
        val asset = (obj["assets"] as? JsonArray)?.filterIsInstance<JsonObject>()
            ?.singleOrNull { it.string("name") == name }
            ?: return UpdateResult("无法找到唯一的正式版 Android 安装包 $name。")
        val url = "https://github.com/blowingwind05/Aurora/releases/download/$tag/$name"
        if (!tag.matches(Regex("""[vV]?\d+(?:\.\d+){1,3}""")) || asset.string("browser_download_url") != url) {
            return UpdateResult("Android 安装包的 GitHub 下载地址无效。")
        }
        val digest = asset.string("digest")
        if (digest == null || !digest.matches(Regex("sha256:[0-9a-fA-F]{64}"))) {
            return UpdateResult("Android 安装包缺少有效的 SHA-256 校验值。")
        }
        val size = (asset["size"] as? JsonPrimitive)?.takeUnless { it.isString }?.content?.toLongOrNull()
        if (size == null || size <= 0) return UpdateResult("Android 安装包大小无效。")
        val notes = plainNotes(obj.string("body").orEmpty())
        return UpdateResult(message, ReleaseInfo(version, notes, size, url, digest.substringAfter(':').lowercase()))
    }

    fun releaseMessage(body: ByteArray, current: AppVersion): String =
        parseRelease(body, current, requireApk = false).message

    private fun parseRelease(body: ByteArray, current: AppVersion, requireApk: Boolean): UpdateResult {
        val text = try {
            body.decodeToString(throwOnInvalidSequence = true)
        } catch (_: CharacterCodingException) {
            return UpdateResult(INVALID_JSON_ERROR)
        }

        val element = try {
            Json.parseToJsonElement(text)
        } catch (_: Exception) {
            return UpdateResult(INVALID_JSON_ERROR)
        }

        val obj = element as? JsonObject
        val tag = obj?.string("tag_name") ?: return UpdateResult(NO_STABLE_RELEASE)
        val result = AuroraNative.parseVersion(
            tag.encodeToByteArray(),
            intArrayOf(current.major, current.minor, current.patch, current.revision),
            flag(obj.get("draft") as? JsonPrimitive), flag(obj.get("prerelease") as? JsonPrimitive),
        ) ?: return UpdateResult(NO_STABLE_RELEASE)
        val latest = AppVersion(result[0], result[1], result[2], result[3])
        val message = when (Release.entries.getOrNull(result[4])) {
            Release.INVALID_TAG -> UNRECOGNIZED_VERSION
            Release.AVAILABLE -> {
                val version = latest.displayString()
                val available = "发现新版本 $version。"
                if (requireApk) return androidRelease(obj, tag, version, available)
                available
            }
            Release.CURRENT -> UP_TO_DATE
            Release.AHEAD -> "当前版本高于已发布的正式版本 ${latest.displayString()}。"
            Release.NO_STABLE, null -> NO_STABLE_RELEASE
        }
        return UpdateResult(message)
    }

    fun evaluateHttpResponse(status: Int, body: ByteArray, currentVersion: String): String {
        if (status == 0) return NETWORK_ERROR
        if (status == 404) return NOT_FOUND_RELEASE
        if (status < 200 || status >= 300) return "无法检查更新。GitHub 返回 HTTP $status。"
        val current = parseVersion(currentVersion) ?: return UNKNOWN_CURRENT_VERSION
        return releaseMessage(body, current)
    }

    suspend fun checkLatestRelease(
        currentVersion: String,
        endpoint: String = LATEST_RELEASE_URL,
        timeoutMs: Int = TIMEOUT_MS,
    ): String = request(currentVersion, endpoint, timeoutMs, requireApk = false).message

    suspend fun query(currentVersion: String): UpdateResult = query(currentVersion, LATEST_RELEASE_URL)

    internal suspend fun query(currentVersion: String, endpoint: String): UpdateResult =
        request(currentVersion, endpoint, TIMEOUT_MS, requireApk = true)

    private suspend fun request(
        currentVersion: String, endpoint: String, timeoutMs: Int, requireApk: Boolean,
    ): UpdateResult {
        val current = parseVersion(currentVersion) ?: return UpdateResult(UNKNOWN_CURRENT_VERSION)
        return withContext(Dispatchers.IO) {
            val connection = try {
                (URI(endpoint).toURL().openConnection() as HttpURLConnection).apply {
                    requestMethod = "GET"
                    connectTimeout = timeoutMs
                    readTimeout = timeoutMs
                    instanceFollowRedirects = false
                    useCaches = false
                    setRequestProperty("User-Agent", current.userAgent())
                    setRequestProperty("Accept", "application/vnd.github+json")
                    setRequestProperty("X-GitHub-Api-Version", "2022-11-28")
                    setRequestProperty("Accept-Encoding", "identity")
                }
            } catch (_: Exception) {
                return@withContext UpdateResult(NETWORK_ERROR)
            }

            val timedOut = AtomicBoolean(false)
            coroutineScope {
                val watchdog = launch {
                    delay(timeoutMs.toLong())
                    timedOut.set(true)
                    runCatching { connection.disconnect() }
                }
                try {
                    val status = connection.responseCode
                    if (connection.contentLengthLong > RESPONSE_LIMIT) {
                        return@coroutineScope UpdateResult(NETWORK_ERROR)
                    }
                    if (status == 404) {
                        return@coroutineScope UpdateResult(NOT_FOUND_RELEASE)
                    }
                    if (status < 200 || status >= 300) {
                        return@coroutineScope UpdateResult("无法检查更新。GitHub 返回 HTTP $status。")
                    }

                    val out = ByteArrayOutputStream()
                    val buffer = ByteArray(8192)
                    val stream = connection.inputStream
                    stream.use { input ->
                        while (true) {
                            if (timedOut.get()) {
                                return@coroutineScope UpdateResult(TIMEOUT_ERROR)
                            }
                            val n = input.read(buffer)
                            if (n < 0) break
                            if (out.size() + n > RESPONSE_LIMIT) {
                                return@coroutineScope UpdateResult(NETWORK_ERROR)
                            }
                            out.write(buffer, 0, n)
                        }
                    }
                    if (timedOut.get()) {
                        return@coroutineScope UpdateResult(TIMEOUT_ERROR)
                    }
                    parseRelease(out.toByteArray(), current, requireApk)
                } catch (ce: CancellationException) {
                    throw ce
                } catch (_: SocketTimeoutException) {
                    UpdateResult(TIMEOUT_ERROR)
                } catch (_: Exception) {
                    UpdateResult(if (timedOut.get()) TIMEOUT_ERROR else NETWORK_ERROR)
                } finally {
                    watchdog.cancel()
                    runCatching { connection.disconnect() }
                }
            }
        }
    }
}
