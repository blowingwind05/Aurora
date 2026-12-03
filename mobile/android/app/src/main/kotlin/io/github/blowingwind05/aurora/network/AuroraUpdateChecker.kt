// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.network

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import java.io.ByteArrayOutputStream
import java.io.IOException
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

    private val componentRegex = Regex("\\A[\\u0009-\\u000d ]*([+-]?[0-9]+)[\\u0009-\\u000d ]*\\u0000*\\z")

    data class AppVersion(
        val major: Int,
        val minor: Int,
        val patch: Int,
        val revision: Int = 0,
    ) : Comparable<AppVersion> {

        override fun compareTo(other: AppVersion): Int {
            if (major != other.major) return major.compareTo(other.major)
            if (minor != other.minor) return minor.compareTo(other.minor)
            if (patch != other.patch) return patch.compareTo(other.patch)
            return revision.compareTo(other.revision)
        }

        fun displayString(): String =
            if (revision > 0) "$major.$minor.$patch.$revision" else "$major.$minor.$patch"

        fun userAgent(): String = "Aurora/$major.$minor.$patch.$revision"
    }

    fun parseVersion(text: String): AppVersion? {
        val parts = text.split('.')
        if (parts.size < 2 || parts.size > 4) return null
        val values = IntArray(4)
        for (i in parts.indices) {
            val match = componentRegex.matchEntire(parts[i]) ?: return null
            val parsed = match.groupValues[1].toIntOrNull() ?: return null
            if (parsed < 0) return null
            values[i] = parsed
        }
        return AppVersion(values[0], values[1], values[2], values[3])
    }

    fun releaseMessage(body: ByteArray, current: AppVersion): String {
        val text = try {
            body.decodeToString(throwOnInvalidSequence = true)
        } catch (_: CharacterCodingException) {
            return INVALID_JSON_ERROR
        }

        val element = try {
            Json.parseToJsonElement(text)
        } catch (_: Exception) {
            return INVALID_JSON_ERROR
        }

        val obj = element as? JsonObject ?: return NO_STABLE_RELEASE
        val draft = obj["draft"] as? JsonPrimitive
        val prerelease = obj["prerelease"] as? JsonPrimitive
        val tagPrimitive = obj["tag_name"] as? JsonPrimitive

        if (draft == null || draft.isString || draft.booleanOrNull != false ||
            prerelease == null || prerelease.isString || prerelease.booleanOrNull != false ||
            tagPrimitive == null || !tagPrimitive.isString
        ) {
            return NO_STABLE_RELEASE
        }

        var tag = tagPrimitive.content.trim()
        if (tag.startsWith('v', ignoreCase = true)) {
            tag = tag.substring(1)
        }
        val latest = parseVersion(tag) ?: return UNRECOGNIZED_VERSION
        return when {
            latest > current -> "发现新版本 ${latest.displayString()}。"
            latest == current -> UP_TO_DATE
            else -> "当前版本高于已发布的正式版本 ${latest.displayString()}。"
        }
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
    ): String {
        val current = parseVersion(currentVersion) ?: return UNKNOWN_CURRENT_VERSION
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
                return@withContext NETWORK_ERROR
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
                        return@coroutineScope NETWORK_ERROR
                    }
                    if (status == 404) {
                        return@coroutineScope NOT_FOUND_RELEASE
                    }
                    if (status < 200 || status >= 300) {
                        return@coroutineScope "无法检查更新。GitHub 返回 HTTP $status。"
                    }

                    val out = ByteArrayOutputStream()
                    val buffer = ByteArray(8192)
                    val stream = connection.inputStream
                    stream.use { input ->
                        while (true) {
                            if (timedOut.get()) {
                                return@coroutineScope TIMEOUT_ERROR
                            }
                            val n = input.read(buffer)
                            if (n < 0) break
                            if (out.size() + n > RESPONSE_LIMIT) {
                                return@coroutineScope NETWORK_ERROR
                            }
                            out.write(buffer, 0, n)
                        }
                    }
                    if (timedOut.get()) {
                        return@coroutineScope TIMEOUT_ERROR
                    }
                    releaseMessage(out.toByteArray(), current)
                } catch (ce: CancellationException) {
                    throw ce
                } catch (_: SocketTimeoutException) {
                    TIMEOUT_ERROR
                } catch (_: IOException) {
                    if (timedOut.get()) TIMEOUT_ERROR else NETWORK_ERROR
                } catch (_: Exception) {
                    if (timedOut.get()) TIMEOUT_ERROR else NETWORK_ERROR
                } finally {
                    watchdog.cancel()
                    runCatching { connection.disconnect() }
                }
            }
        }
    }
}
