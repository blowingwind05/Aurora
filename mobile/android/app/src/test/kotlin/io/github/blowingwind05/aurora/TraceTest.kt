// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.diagnostics.PollHistory
import io.github.blowingwind05.aurora.diagnostics.TraceArchive
import io.github.blowingwind05.aurora.diagnostics.TraceFields
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import java.io.ByteArrayOutputStream
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class TraceTest {
    @get:Rule val temp = TemporaryFolder()

    @Test fun rotationExportRestartAndClear() {
        val folder = temp.newFolder()
        val trace = TraceArchive(folder, 8)
        repeat(5) { trace.append(listOf("line-$it")) }
        val reopened = TraceArchive(folder, 8)
        val output = ByteArrayOutputStream()
        reopened.writeTo(output)
        assertEquals("line-2\nline-3\nline-4\n", output.toString("UTF-8"))
        assertEquals(3, folder.listFiles()!!.size)
        reopened.clear()
        output.reset()
        reopened.writeTo(output)
        assertEquals(0, output.size())
    }

    @Test fun exportCountsHeaderAndKeepsWholeUtf8RecordsAcrossSegments() {
        val archive = TraceArchive(temp.newFolder(), 10)
        val header = "版本\n".encodeToByteArray()
        listOf("old", "测试", "newest").forEach { archive.append(listOf(it)) }
        fun export(room: Long) = ByteArrayOutputStream().also {
            archive.writeTo(it, header, header.size + room)
        }.toString("UTF-8")
        assertEquals("版本\n测试\nnewest\n", export(14))
        assertEquals("版本\nnewest\n", export(13))
        assertEquals("版本\nnewest\n", export(7))
        assertEquals("版本\n", export(6))
        assertEquals("版本\n", export(0))
    }

    @Test fun manifestDescribesOnlyTheExportedRows() {
        val archive = TraceArchive(temp.newFolder(), 50)
        val latest = "2026-01-01T01:02:03Z [ERROR] update.download"
        archive.append(listOf("old"))
        archive.append(listOf(latest))
        val out = ByteArrayOutputStream()
        archive.export(out, "Aurora\n", 512L + 7 + latest.length + 1)
        val text = out.toString("UTF-8")
        assertTrue(text.contains("记录 1，错误 1"))
        assertTrue(text.contains("已截断：是"))
        assertTrue(text.contains("2026-01-01T01:02:03Z 至 2026-01-01T01:02:03Z"))
        assertTrue(text.endsWith("\n\n$latest\n"))
        assertFalse(text.contains("old"))
    }

    @Test fun legacySegmentsCannotOverflowExport() {
        val archive = TraceArchive(temp.newFolder())
        val row = "x".repeat(999)
        repeat(3) { archive.append(List(1500) { row }) }
        archive.append(listOf("latest"))
        val output = ByteArrayOutputStream()
        archive.writeTo(output, "Aurora\n".encodeToByteArray())
        assertEquals(1_999_014, output.size())
        assertTrue(output.toString("UTF-8").endsWith("latest\n"))
    }

    @Test fun summarizesOnlyIdenticalSuccessfulPollsAndExpandsRecentEvidence() {
        val history = PollHistory()
        val rows = mutableListOf<String>()
        fun sample(at: Long, ms: Long, failed: Boolean = false) {
            history.record(at, "presence", "presence ok", "sample-$at", ms, failed, false) { rows.add(it) }
        }
        sample(0, 12)
        sample(1000, 14)
        sample(2000, 22)
        assertEquals(listOf("sample-0"), rows)
        sample(3000, 26, true)
        assertTrue(rows.contains("poll.summary presence ok repeats=2 avgMs=18 maxMs=22"))
        assertTrue(rows.contains("context ageMs=1000 sample-2000"))
        assertEquals("sample-3000", rows.last())
        sample(4000, 5)
        sample(5000, 8)
        sample(66000, 2300)
        assertTrue(rows.last().endsWith("slow=1"))
        assertFalse(rows.any { it.contains("sample-5000") })
    }

    @Test fun failuresRetainStageAndCauseWithoutRawMessages() {
        assertEquals("RTSP握手失败", TraceFields.reason("stream", "stage", arrayOf("stage" to 4, "code" to 5)))
        assertEquals("未收到完整视频帧", TraceFields.reason("stream", "terminated", arrayOf("code" to -101)))
        assertEquals("请求超时", TraceFields.reason("display", "request_failed", arrayOf("error" to "SocketTimeoutException")))
        assertEquals("远端暂不可用", TraceFields.reason("https", "response", arrayOf("status" to 503)))
        assertNull(TraceFields.reason("stream", "stage", arrayOf("completed" to false, "code" to 0)))
        assertNull(TraceFields.reason("stream", "status", arrayOf("code" to 1)))
    }

    @Test fun safeFieldsAndStableAliases() {
        val text = TraceFields.encode(arrayOf("code" to -7, "token" to "hidden", "password" to "hidden",
            "uri" to "https://private.invalid", "value" to "user@example.com", "peer" to "192.0.2.1",
            "error" to "SocketTimeoutException", "note" to "a\nb", "input" to Any()))
        assertFalse(text.contains("hidden"))
        assertFalse(text.contains("@") || text.contains(".") || text.contains('\n'))
        assertTrue(text.contains("code=-7") && text.contains("error=SocketTimeoutException"))
        val peer = TraceLog.peer("192.0.2.1")
        assertFalse(peer.contains("192"))
        assertEquals(peer, TraceLog.peer("192.0.2.1"))
        if (BuildConfig.DIAGNOSTICS) assertNotEquals(peer, TraceLog.peer("192.0.2.2"))
    }
}
