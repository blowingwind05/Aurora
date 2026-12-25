// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.diagnostics

import android.app.Application
import android.content.Context
import android.net.Uri
import android.os.Build
import io.github.blowingwind05.aurora.BuildConfig
import java.io.File
import java.time.Instant
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.withContext

class AuroraApplication : Application() {
    override fun attachBaseContext(base: Context) {
        super.attachBaseContext(base)
        TraceLog.start(this)
    }

    override fun onCreate() {
        super.onCreate()
        io.github.blowingwind05.aurora.network.AuroraTailnetClient.get(this).prewarm()
    }
}

internal object TraceLog {
    private val queue = ArrayDeque<String>()
    private val peers = mutableMapOf<String, String>()
    private val view = MutableStateFlow<List<String>>(emptyList())
    val lines = view.asStateFlow()
    private val writer by lazy { Executors.newSingleThreadScheduledExecutor { r -> Thread(r, "AuroraTrace").apply { isDaemon = true } } }
    private lateinit var archive: TraceArchive
    private var sequence = 0
    private val attempts = AtomicInteger()
    private var startMs = 0L
    private var dropped = 0
    private val history = PollHistory()
    private val failedPolls = mutableMapOf<String, Long>()
    private fun enqueue(line: String) {
        if (queue.size >= 2048) { dropped++; return }
        queue.addLast("${Instant.now()} +${now() - startMs}ms #${++sequence} A${attempts.get()} $line")
    }
    fun now() = System.nanoTime() / 1_000_000L

    fun start(app: Application) {
        startMs = now()
        archive = TraceArchive(File(app.noBackupFilesDir, "diagnostics"))
        event("app", "process_start", "version" to BuildConfig.VERSION_NAME,
            "sdk" to Build.VERSION.SDK_INT, "abi" to Build.SUPPORTED_ABIS.firstOrNull(),
            "pid" to android.os.Process.myPid())
        writer.scheduleWithFixedDelay({ flush() }, 0, if (BuildConfig.DIAGNOSTICS) 150L else 1000L, TimeUnit.MILLISECONDS)
        val previous = Thread.getDefaultUncaughtExceptionHandler()
        if (previous != null) Thread.setDefaultUncaughtExceptionHandler { thread, error ->
            try {
                fault("app", "uncaught", error)
                runCatching { writer.submit { flush() }.get(400, TimeUnit.MILLISECONDS) }
            } finally { previous.uncaughtException(thread, error) }
        }
    }

    fun beginAttempt() {
        synchronized(queue) {
            history.drain(::enqueue)
            history.clear()
            failedPolls.clear()
            attempts.incrementAndGet()
        }
    }

    @Synchronized fun peer(address: String): String {
        if (address == "127.0.0.1" || address == "::1") return "local"
        return peers.getOrPut(address) { "peer" + (peers.size + 1) }
    }

    fun fault(area: String, step: String, cause: Throwable) {
        val source = cause.stackTrace.firstOrNull { it.className.startsWith("io.github.blowingwind05.aurora.") }
        event(area, step, "error" to cause.javaClass.simpleName,
            "cause" to cause.cause?.javaClass?.simpleName, "source" to source?.fileName?.substringBefore('.'),
            "line" to source?.lineNumber)
    }

    fun event(area: String, step: String, vararg fields: Pair<String, Any?>) {
        if (!::archive.isInitialized) return
        val reason = TraceFields.reason(area, step, fields)
        val failure = reason != null
        if (!BuildConfig.DIAGNOSTICS && !failure && (area == "ui" || area == "http" || (area == "https" && step != "response") ||
            (area == "video" && step !in listOf("firstRendered", "configure", "negotiated", "decoderFailed")) ||
            (area == "discovery" && step !in listOf("publish", "refresh", "meshReply", "probe", "invalid_reply", "lan_ready", "lan_start")))) return
        val op = fields.firstOrNull { it.first == "op" }?.second as? String
        val poll = when {
            area == "login" && step in listOf("status", "poll_failed") -> "login"
            area == "discovery" && step == "publish" && fields.any { it.first == "complete" && it.second == true } -> "discovery"
            area == "discovery" && step == "meshReply" -> fields.firstOrNull { it.first == "peer" }?.second as? String
            area == "safety" && op in listOf("status", "gain-status") -> "safety.$op"
            area == "display" && (op == "list" || step == "request_failed") -> "display"
            area == "https" && step in listOf("response", "failed") && op in listOf("probe", "privacy", "bitrate") -> "https.$op"
            area == "stream" && step == "metrics" -> "metrics"
            else -> null
        }
        val ms = (fields.firstOrNull { it.first == "ms" }?.second as? Number)?.toLong()
        val name = "${TraceFields.tag(area)}.${TraceFields.tag(step)}"
        val details = TraceFields.encode(fields)
        val signature = if (poll == "metrics") name else if (poll != null)
            name + TraceFields.encode(fields.filterNot { it.first == "ms" || it.first == "scan" }.toTypedArray())
            else name
        synchronized(queue) {
            val at = now()
            val since = if (poll != null && !failure) failedPolls.remove(poll) else null
            if (poll != null && failure) failedPolls.putIfAbsent(poll, at)
            val level = if (failure) "ERROR" else if (since != null) "RECOVERED" else "INFO"
            val extra = if (reason != null) " reason=$reason" else if (since != null) " outageMs=${at-since}" else ""
            val line = "[$level] $name$details$extra"
            if (area == "stream" && step in listOf("close", "terminated", "nativeStart")) {
                history.drain(::enqueue)
                history.clear()
                failedPolls.remove("metrics")
            }
            if (BuildConfig.DIAGNOSTICS) enqueue(line)
            else history.record(at, poll, signature, line, ms, failure, since != null, ::enqueue)
        }
    }

    private fun flush() {
        val rows = synchronized(queue) {
            if (queue.isEmpty()) return
            val batch = queue.toMutableList()
            queue.clear()
            if (dropped > 0) batch.add("${Instant.now()} trace.dropped count=$dropped")
            dropped = 0
            batch
        }
        runCatching { archive.append(rows) }.onFailure { rows.add("${Instant.now()} trace.write_failed") }
        if (BuildConfig.DIAGNOSTICS) view.value = (view.value + rows).takeLast(1000)
    }

    fun clear() {
        writer.execute {
            synchronized(queue) { queue.clear(); history.clear(); failedPolls.clear(); dropped = 0 }
            runCatching { archive.clear() }.onSuccess { view.value = emptyList() }
                .onFailure { fault("trace", "clear_failed", it) }
        }
    }

    suspend fun export(context: Context, uri: Uri) = withContext(Dispatchers.IO) {
        val snapshot = File.createTempFile("trace-export-", ".txt", context.cacheDir)
        try {
            writer.submit {
                synchronized(queue) { history.drain(::enqueue) }
                flush()
                snapshot.outputStream().use {
                    val header = ("Aurora ${BuildConfig.VERSION_NAME}\n导出时间：${java.time.OffsetDateTime.now()}\n" +
                        "设备：${Build.MANUFACTURER} ${Build.MODEL}\n系统：Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})\n" +
                        "架构：${Build.SUPPORTED_ABIS.firstOrNull() ?: "未知"}\n" +
                        "构建：${BuildConfig.VERSION_CODE}，${if (BuildConfig.DIAGNOSTICS) "诊断版" else "普通版"}\n")
                    archive.export(it, header)
                }
            }.get()
            check(snapshot.length() > 0)
            checkNotNull(context.contentResolver.openOutputStream(uri, "wt")).use { out ->
                snapshot.inputStream().use { it.copyTo(out) }
            }
        } finally { snapshot.delete() }
        Unit
    }
}
