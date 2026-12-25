// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.diagnostics

import java.io.File
import java.io.OutputStream

// Single-writer archive. Never read logcat or copy protocol payloads.
internal class TraceArchive(private val folder: File, private val limit: Long = 2L * 1024 * 1024) {
    private val files = (0..2).map { File(folder, "events-$it.txt") }

    fun append(rows: List<String>) {
        if (rows.isEmpty()) return
        check(folder.isDirectory || folder.mkdirs())
        val bytes = rows.joinToString("\n", postfix = "\n").toByteArray()
        if (files.first().length() + bytes.size > limit) {
            if (files.last().exists()) check(files.last().delete())
            for (index in files.lastIndex downTo 1) {
                val old = files[index - 1]
                if (old.exists()) check(old.renameTo(files[index]))
            }
        }
        files.first().appendBytes(bytes)
    }

    // Count the actual retained rows after rotation and whole-line trimming.
    fun export(output: OutputStream, header: String, maxBytes: Long = 2_000_000L) {
        val prefix = header.encodeToByteArray()
        val reserved = 512
        val rows = java.io.ByteArrayOutputStream()
        writeTo(rows, maxBytes = maxBytes - prefix.size - reserved)
        val segments = files.filter { it.isFile }
        val archived = segments.sumOf { it.length() }
        var count = 0
        var errors = 0
        var first = "-"
        var last = "-"
        rows.toByteArray().inputStream().bufferedReader().forEachLine { row ->
            val stamp = row.substringBefore(' ').takeIf { it.length <= 40 && it.endsWith('Z') } ?: "-"
            if (count++ == 0) first = stamp
            last = stamp
            if ("[ERROR]" in row) errors++
        }
        val manifest = ("导出清单：应用日志（UTF-8），归档分段 ${segments.size}，记录 $count，错误 $errors\n" +
            "记录范围（UTC）：$first 至 $last\n" +
            "日志正文：${rows.size()} 字节，归档 $archived 字节，已截断：${if (archived > rows.size()) "是" else "否"}\n\n")
            .encodeToByteArray()
        check(manifest.size <= reserved)
        output.write(prefix)
        output.write(manifest)
        rows.writeTo(output)
    }

    // The export budget covers the entire UTF-8 file, including its header.
    // Old installations may already have three full 2 MiB segments.
    fun writeTo(output: OutputStream, header: ByteArray = byteArrayOf(), maxBytes: Long = 2_000_000L) {
        require(header.size <= maxBytes)
        output.write(header)
        val segments = files.asReversed().filter { it.isFile }
        var skip = (segments.sumOf { it.length() } - (maxBytes - header.size)).coerceAtLeast(0L)
        for (file in segments) {
            val length = file.length()
            if (skip >= length) {
                skip -= length
                continue
            }
            file.inputStream().use { input ->
                if (skip > 0) input.channel.position(skip - 1)
                val source = input.buffered()
                if (skip > 0) {
                    // Starting one byte earlier preserves an exact line boundary.
                    while (true) {
                        val byte = source.read()
                        if (byte == -1 || byte == '\n'.code) break
                    }
                    skip = 0
                }
                source.copyTo(output)
            }
        }
    }

    fun clear() = files.forEach { if (it.exists()) check(it.delete()) }
}

internal object TraceFields {
    private val stages = listOf("准备", "初始化", "解析主机", "初始化音频", "RTSP握手", "初始化控制通道",
        "初始化视频", "初始化输入", "启动控制通道", "启动视频", "启动音频", "启动输入")

    fun reason(area: String, step: String, fields: Array<out Pair<String, Any?>>): String? {
        fun field(key: String) = fields.firstOrNull { it.first == key }?.second
        val status = (field("status") as? Number)?.toInt()
        val code = (field("code") as? Number)?.toInt()
        if (area == "stream" && step in listOf("stage", "nativeResult", "terminated") && code != null && code != 0) {
            val stage = (field("stage") as? Int)?.let { stages.getOrNull(it) }
            return when (code) {
                -100 -> "没有收到视频数据"
                -101 -> "未收到完整视频帧"
                -102 -> "连接提前中止"
                -103 -> "画面受保护"
                -104 -> "视频帧转换失败"
                -105 -> "传输连接中断"
                else -> (stage ?: if (step == "terminated") "串流中断" else "启动串流") + "失败"
            }
        }
        if (area == "discovery" && step == "probe") return when (field("result")) {
            "reply", "no_reply" -> null
            "identity_changed", "identity_unconfirmed" -> "节点身份检查未通过"
            "dial_failed" -> "探测通道建立失败"
            "send_failed" -> "探测包发送失败"
            "receive_failed" -> "探测回复读取失败"
            else -> "探测调用失败"
        }
        if (area == "grant" && field("opened") == false) return "无法建立授权通道"
        if (step == "metrics" && field("error") == "stale") return "视频接收样本已过期"
        if (step == "metrics" && field("poor") == true) return "网络质量下降"
        if (field("timeout") == true || field("error") == "SocketTimeoutException") return "请求超时"
        if (field("error") != null) return "发生异常"
        if (status != null && (status >= 400 || status < 0)) return when (status) {
            401, 403 -> "远端拒绝授权"
            404 -> "远端未提供接口"
            409 -> "远端状态冲突"
            503 -> "远端暂不可用"
            else -> "远端请求失败"
        }
        if (field("replied") == false || field("received") == false) return "未收到回复"
        if (field("accepted") == false || field("ok") == false) return "操作未确认"
        return when (step) {
            "no_route" -> "无可用路径"
            "authorization_failed" -> "设备授权失败"
            "poll_failed" -> "无法读取状态"
            "invalid_reply" -> "响应格式异常"
            "host_mismatch" -> "设备身份不匹配"
            else -> if (step.endsWith("failed")) "操作失败" else null
        }
    }

    private val token = Regex("[a-zA-Z0-9_+/-]{1,48}")
    private val sensitive = Regex("(?i)pass(word)?|secret|pin|token|cookie|authurl|key|payload|clipboard|account|email|address|uuid|cert|body|text|url|message")
    fun tag(value: String): String = value.takeIf(token::matches) ?: "unknown"
    fun encode(fields: Array<out Pair<String, Any?>>) = buildString {
        for ((key, value) in fields.take(16)) {
            if (!token.matches(key) || sensitive.containsMatchIn(key)) continue
            val encoded = when (value) {
                null -> "-"
                is Number, is Boolean -> value.toString()
                is Enum<*> -> tag(value.name)
                is String -> if (key == "version" && value.matches(Regex("[0-9]+[.][0-9]+[.][0-9]+[-.0-9a-zA-Z]*"))) value else tag(value)
                else -> "unknown"
            }
            append(' ').append(key).append('=').append(encoded)
        }
    }
}

// Called under TraceLog's queue lock. Input is already redacted.
internal class PollHistory {
    private data class Run(val signature: String, val first: Long, var count: Int = 0,
                           var measured: Int = 0, var total: Long = 0, var max: Long = 0, var last: String = "")
    private val runs = mutableMapOf<String, Run>()
    private val recent = ArrayDeque<Pair<Long, String>>()

    fun clear() { runs.clear(); recent.clear() }

    fun drain(write: (String) -> Unit) {
        runs.keys.toList().forEach { finish(it, write) }
    }

    private fun finish(key: String, write: (String) -> Unit) {
        val r = runs.remove(key) ?: return
        if (r.count == 0) return
        val time = if (r.measured > 0) " avgMs=${r.total / r.measured} maxMs=${r.max}" else ""
        val latest = if (key == "metrics") " latest=${r.last}" else ""
        write("poll.summary ${r.signature} repeats=${r.count}$time$latest")
    }

    fun record(now: Long, key: String?, signature: String, line: String, ms: Long?,
               failed: Boolean, recovered: Boolean, write: (String) -> Unit) {
        while (recent.isNotEmpty() && now - recent.first().first > 60_000) recent.removeFirst()
        val slow = (ms ?: 0) >= 2000
        if (key != null) {
            val run = runs[key]
            if (!failed && !recovered && !slow && run != null && run.signature == signature) {
                run.count++
                run.last = line
                if (ms != null) {
                    run.total += ms
                    run.measured++
                    run.max = maxOf(run.max, ms)
                }
                if (recent.size == 256) recent.removeFirst()
                recent.addLast(now to line)
                if (now - run.first >= 30_000) finish(key, write)
                return
            }
            finish(key, write)
            if (!failed && !slow) runs[key] = Run(signature, now)
        }
        if (failed || slow) {
            while (recent.isNotEmpty()) {
                val (at, detail) = recent.removeFirst()
                write("context ageMs=${now-at} $detail")
            }
        }
        write(if (slow) "$line slow=1" else line)
    }
}
