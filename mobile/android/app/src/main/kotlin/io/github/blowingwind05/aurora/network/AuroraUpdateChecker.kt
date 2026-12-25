// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.network

import io.github.blowingwind05.aurora.core.AuroraNative
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.launch
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withTimeoutOrNull
import kotlin.coroutines.resume
import okhttp3.Call
import okhttp3.Callback
import okhttp3.HttpUrl
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import java.io.IOException
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull

object AuroraUpdateChecker {
    const val CNB_RELEASE_URL = "https://cnb.cool/Aurora_CNB/Aurora/-/git/raw/main/updates/latest.json"
    internal const val CNB_DOWNLOAD = "https://cnb.cool/Aurora_CNB/Aurora/-/releases/download/"
    internal const val GITHUB_DOWNLOAD = "https://github.com/blowingwind05/Aurora/releases/download/"
    const val LATEST_RELEASE_URL = "https://raw.githubusercontent.com/blowingwind05/Aurora/main/updates/latest.json"
    const val RESPONSE_LIMIT = 1024 * 1024
    const val TIMEOUT_MS = 8000

    const val NETWORK_ERROR = "无法连接更新源，请检查网络后重试。"
    const val TIMEOUT_ERROR = "检查更新超时，请重试。"
    const val UNKNOWN_CURRENT_VERSION = "无法读取当前版本。"
    const val INVALID_JSON_ERROR = "无法读取版本信息。"
    const val NO_STABLE_RELEASE = "更新源未返回可用的正式版本。"
    const val NOT_FOUND_RELEASE = "更新源未返回可用的正式版本（HTTP 404）。"
    const val UNRECOGNIZED_VERSION = "无法识别正式版本号。"
    const val UP_TO_DATE = "当前已是最新版本"

    data class UpdateResult(
        val message: String,
        val release: ReleaseInfo? = null,
        internal val valid: Boolean = release != null,
        internal val source: String? = null,
        internal val elapsedMs: Long = 0,
    )

    @kotlinx.serialization.Serializable
    data class ReleaseInfo(
        val version: String,
        val notes: String,
        val size: Long,
        val url: String,
        val sha256: String,
        val patch: PatchInfo? = null,
    )

    @kotlinx.serialization.Serializable
    data class PatchInfo(
        val from: String,
        val size: Long,
        val url: String,
        val sha256: String,
        val baseSha256: String,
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

    private fun JsonObject.digest(key: String): String? = string(key)
        ?.takeIf { it.matches(Regex("sha256:[0-9a-fA-F]{64}")) }?.drop(7)?.lowercase()

    private fun JsonObject.assetSize(): Long? = (get("size") as? JsonPrimitive)
        ?.takeUnless { it.isString }?.content?.toLongOrNull()?.takeIf { it > 0 }

    private fun androidRelease(
        obj: JsonObject, tag: String, version: String, message: String, cnb: Boolean, from: String,
    ): UpdateResult {
        val name = "Aurora-Android-$version.apk"
        val assets = (obj["assets"] as? JsonArray)?.filterIsInstance<JsonObject>().orEmpty()
        val asset = assets.singleOrNull { it.string("name") == name }
            ?: return UpdateResult("无法找到唯一的正式版 Android 安装包 $name。")
        val prefix = (if (cnb) CNB_DOWNLOAD else GITHUB_DOWNLOAD) + "$tag/"
        val url = prefix + name
        if (!tag.matches(Regex("""[vV]?\d+(?:\.\d+){1,3}""")) || asset.string("browser_download_url") != url) {
            return UpdateResult("Android 安装包的下载地址无效。")
        }
        val digest = asset.digest("digest") ?: return UpdateResult("Android 安装包缺少有效的 SHA-256 校验值。")
        val size = asset.assetSize() ?: return UpdateResult("Android 安装包大小无效。")
        val patchName = "Aurora-Android-$from-to-$version.apk.zst"
        val matches = assets.filter { it.string("name") == patchName }
        val patch = if (matches.isEmpty()) null else {
            val invalid = UpdateResult("Android 增量包信息无效。")
            val delta = matches.singleOrNull() ?: return invalid
            if (delta.string("browser_download_url") != prefix + patchName) return invalid
            PatchInfo(from, delta.assetSize() ?: return invalid, prefix + patchName,
                delta.digest("digest") ?: return invalid, delta.digest("base_digest") ?: return invalid)
        }
        val notes = plainNotes(obj.string("body").orEmpty())
        return UpdateResult(message, ReleaseInfo(version, notes, size, url, digest, patch))
    }

    fun releaseMessage(body: ByteArray, current: AppVersion): String =
        parseRelease(body, current, requireApk = false).message

    private fun parseRelease(body: ByteArray, current: AppVersion, requireApk: Boolean, cnb: Boolean = false): UpdateResult {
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
        val status = Release.entries.getOrNull(result[4])
        val message = when (status) {
            Release.INVALID_TAG -> UNRECOGNIZED_VERSION
            Release.AVAILABLE -> {
                val version = latest.displayString()
                val available = "发现新版本 $version。"
                if (requireApk) return androidRelease(obj, tag, version, available, cnb, current.displayString())
                available
            }
            Release.CURRENT -> UP_TO_DATE
            Release.AHEAD -> "当前版本高于已发布的正式版本 ${latest.displayString()}。"
            Release.NO_STABLE, null -> NO_STABLE_RELEASE
        }
        return UpdateResult(message, valid = status in listOf(Release.AVAILABLE, Release.CURRENT, Release.AHEAD))
    }

    fun evaluateHttpResponse(status: Int, body: ByteArray, currentVersion: String): String {
        if (status == 0) return NETWORK_ERROR
        if (status == 404) return NOT_FOUND_RELEASE
        if (status < 200 || status >= 300) return "无法检查更新。更新源返回 HTTP $status。"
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

    internal fun trustedRedirect(url: HttpUrl, cnb: Boolean, apk: Boolean): Boolean {
        if (!url.isHttps || url.port != 443 || url.username.isNotEmpty() ||
            url.password.isNotEmpty() || url.fragment != null) return false
        return when {
            cnb -> url.host == "asset.cnb.cool" ||
                (url.host == "cnb.cool" && url.encodedPath.startsWith("/Aurora_CNB/Aurora/-/"))
            apk -> url.host in setOf("release-assets.githubusercontent.com", "objects.githubusercontent.com")
            else -> false
        }
    }

    internal fun updateClient(apk: Boolean) = OkHttpClient.Builder()
        .followRedirects(false)
        .addInterceptor { chain ->
            var request = chain.request()
            val cnb = request.url.host == "cnb.cool"
            var response = chain.proceed(request)
            repeat(3) {
                if (!response.isRedirect) return@addInterceptor response
                val next = response.header("Location")?.let { request.url.resolve(it) }
                if (next == null || !trustedRedirect(next, cnb, apk)) return@addInterceptor response
                response.close()
                request = request.newBuilder().url(next).build()
                response = chain.proceed(request)
            }
            response
        }

    private val client by lazy { updateClient(apk = false).build() }

    internal suspend fun request(
        currentVersion: String, endpoint: String, timeoutMs: Int, requireApk: Boolean,
        http: OkHttpClient = client,
    ): UpdateResult {
        val current = parseVersion(currentVersion) ?: return UpdateResult(UNKNOWN_CURRENT_VERSION)
        val start = System.nanoTime()
        val result = withTimeoutOrNull(timeoutMs.toLong()) {
            if (endpoint != LATEST_RELEASE_URL) return@withTimeoutOrNull fetch(http, endpoint, current, requireApk)
            val results = Channel<UpdateResult>(2)
            val requests = listOf(endpoint, CNB_RELEASE_URL).map { url ->
                launch(start = CoroutineStart.UNDISPATCHED) {
                    val candidate = fetch(http, url, current, requireApk)
                    results.send(candidate.copy(source = if (url == CNB_RELEASE_URL) "cnb" else "github"))
                }
            }
            try {
                repeat(requests.size) {
                    val result = results.receive()
                    if (result.valid) return@withTimeoutOrNull result
                }
                UpdateResult("暂时无法检查更新，请稍后重试。")
            } finally {
                requests.forEach { it.cancel() }
            }
        } ?: UpdateResult(TIMEOUT_ERROR)
        return if (endpoint == LATEST_RELEASE_URL) result.copy(elapsedMs = (System.nanoTime() - start) / 1_000_000)
            else result
    }

    private suspend fun fetch(
        http: OkHttpClient, endpoint: String, current: AppVersion, requireApk: Boolean,
    ): UpdateResult =
        suspendCancellableCoroutine<UpdateResult> { continuation ->
            val request = Request.Builder().url(endpoint)
                .header("User-Agent", current.userAgent())
                .header("Accept", "application/json")
                .header("Accept-Encoding", "identity").build()
            val call = http.newCall(request)
            continuation.invokeOnCancellation { call.cancel() }
            call.enqueue(object : Callback {
                override fun onFailure(call: Call, e: IOException) {
                    continuation.resume(UpdateResult(NETWORK_ERROR))
                }

                override fun onResponse(call: Call, response: Response) {
                    val result = try {
                        response.use {
                            if (it.code == 404) return@use UpdateResult(NOT_FOUND_RELEASE)
                            if (!it.isSuccessful) return@use UpdateResult("无法检查更新。更新源返回 HTTP ${it.code}。")
                            val body = it.body ?: return@use UpdateResult(NETWORK_ERROR)
                            if (body.contentLength() > RESPONSE_LIMIT) return@use UpdateResult(NETWORK_ERROR)
                            val source = body.source()
                            if (source.request(RESPONSE_LIMIT + 1L)) return@use UpdateResult(NETWORK_ERROR)
                            parseRelease(source.readByteArray(), current, requireApk, endpoint == CNB_RELEASE_URL)
                        }
                    } catch (_: IOException) {
                        UpdateResult(NETWORK_ERROR)
                    }
                    continuation.resume(result)
                }
            })
        }
}
