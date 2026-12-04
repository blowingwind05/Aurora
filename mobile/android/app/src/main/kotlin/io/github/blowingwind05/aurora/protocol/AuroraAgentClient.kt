package io.github.blowingwind05.aurora.protocol

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.intOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.longOrNull
import kotlinx.serialization.json.put
import java.io.ByteArrayOutputStream
import java.io.EOFException
import java.io.IOException
import java.net.InetSocketAddress
import java.net.Socket
import java.util.Base64
import java.util.concurrent.atomic.AtomicLong
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException

class AuroraAgentClient(
    private val defaultAuthProvider: (() -> String?)? = null,
) {
    data class AgentDisplayInfo(val id: String, val name: String, val width: Int, val height: Int, val refreshRate: Int, val virtual: Boolean)
    data class AgentCapabilities(val hostname: String, val os: String, val arch: String, val agentVersion: String, val features: List<String>, val displays: List<AgentDisplayInfo>)
    data class TerminalSessionInfo(val sessionId: String, val name: String, val shell: String, val cols: Int = 100, val rows: Int = 32, val alive: Boolean = true)
    data class TerminalReadChunk(val data: String, val nextOffset: Long, val eof: Boolean)
    data class RemoteFileEntry(val name: String, val path: String, val isDir: Boolean, val size: Long, val modTime: Long)
    data class DownloadChunk(val bytes: ByteArray, val offset: Long, val totalSize: Long, val eof: Boolean, val sha256: String)

    private val nextId = AtomicLong(1)
    private val json = Json { ignoreUnknownKeys = true }

    suspend fun queryCapabilities(host: String, port: Int = DEFAULT_PORT, authToken: String? = null): AgentCapabilities? = safely {
        val result = rpc(host, port, authToken, "system.capabilities")
        AgentCapabilities(
            result.text("hostname"), result.text("os"), result.text("arch"), result.text("agentVersion"),
            result["features"]?.jsonArray?.map { it.jsonPrimitive.content }.orEmpty(),
            result["displays"]?.takeUnless { it is JsonNull }?.jsonArray?.map {
                val display = it.jsonObject
                AgentDisplayInfo(display.text("id"), display.text("name"), display.number("width"), display.number("height"), display.number("refreshRate"), display.flag("virtual"))
            }.orEmpty(),
        )
    }

    suspend fun sendPowerAction(host: String, port: Int = DEFAULT_PORT, action: String, dryRun: Boolean = false, authToken: String? = null): Boolean = safely {
        rpc(host, port, authToken, "system.power", buildJsonObject { put("action", action); put("dryRun", dryRun) }).flag("accepted")
    } ?: false

    suspend fun getClipboard(host: String, port: Int = DEFAULT_PORT, authToken: String? = null): String? = safely {
        rpc(host, port, authToken, "clipboard.get").text("text")
    }

    suspend fun setClipboard(host: String, port: Int = DEFAULT_PORT, text: String, authToken: String? = null): Boolean = safely {
        rpc(host, port, authToken, "clipboard.set", buildJsonObject { put("text", text) }).flag("ok")
    } ?: false

    suspend fun createTerminal(host: String, port: Int = DEFAULT_PORT, name: String = "main", cols: Int = 100, rows: Int = 32, authToken: String? = null): TerminalSessionInfo? = safely {
        require(cols > 0 && rows > 0)
        rpc(host, port, authToken, "terminal.create", buildJsonObject {
            put("name", name); put("cols", cols); put("rows", rows); put("shell", "")
        }).terminal()
    }

    suspend fun listTerminals(host: String, port: Int = DEFAULT_PORT, authToken: String? = null): List<TerminalSessionInfo> = safely {
        rpc(host, port, authToken, "terminal.list")["sessions"]?.takeUnless { it is JsonNull }?.jsonArray?.map { it.jsonObject.terminal() }.orEmpty()
    }.orEmpty()

    suspend fun writeTerminal(host: String, port: Int = DEFAULT_PORT, sessionId: String, data: String, authToken: String? = null): Boolean = safely {
        val result = rpc(host, port, authToken, "terminal.write", buildJsonObject { put("sessionId", sessionId); put("data", data) })
        result.number("written") == data.toByteArray(Charsets.UTF_8).size
    } ?: false

    suspend fun readTerminal(host: String, port: Int = DEFAULT_PORT, sessionId: String, offset: Long, maxBytes: Int = 16384, authToken: String? = null): TerminalReadChunk? = safely {
        require(offset >= 0 && maxBytes > 0)
        val result = rpc(host, port, authToken, "terminal.read", buildJsonObject {
            put("sessionId", sessionId); put("offset", offset); put("maxBytes", maxBytes)
        })
        TerminalReadChunk(result.text("data"), result.longNumber("nextOffset"), result.flag("eof"))
    }

    suspend fun resizeTerminal(host: String, port: Int = DEFAULT_PORT, sessionId: String, cols: Int, rows: Int, authToken: String? = null): Boolean = safely {
        require(cols > 0 && rows > 0)
        rpc(host, port, authToken, "terminal.resize", buildJsonObject {
            put("sessionId", sessionId); put("cols", cols); put("rows", rows)
        }).flag("ok")
    } ?: false

    suspend fun closeTerminal(host: String, port: Int = DEFAULT_PORT, sessionId: String, authToken: String? = null): Boolean = safely {
        rpc(host, port, authToken, "terminal.close", buildJsonObject { put("sessionId", sessionId) }).flag("closed")
    } ?: false

    suspend fun listFiles(host: String, port: Int = DEFAULT_PORT, remotePath: String = ".", authToken: String? = null): List<RemoteFileEntry>? = safely {
        val result = rpc(host, port, authToken, "fs.list", buildJsonObject { put("path", remotePath) })
        result["entries"]?.takeUnless { it is JsonNull }?.jsonArray?.map {
            val entry = it.jsonObject
            RemoteFileEntry(entry.text("name"), entry.text("path"), entry.flag("isDir"), entry.longNumber("size"), entry.longNumber("modTime"))
        }.orEmpty()
    }

    suspend fun uploadFileBytes(host: String, port: Int = DEFAULT_PORT, remotePath: String, bytes: ByteArray, authToken: String? = null): Boolean = safely {
        var offset = 0
        do {
            currentCoroutineContext().ensureActive()
            val end = offset + minOf(CHUNK_SIZE, bytes.size - offset)
            val result = rpc(host, port, authToken, "fs.upload", buildJsonObject {
                put("path", remotePath)
                put("offset", offset)
                put("dataBase64", Base64.getEncoder().encodeToString(bytes.copyOfRange(offset, end)))
                put("truncate", offset == 0)
            })
            if (result.number("written") != end - offset) throw IOException("Incomplete upload chunk")
            offset = end
        } while (offset < bytes.size)
        true
    } ?: false

    suspend fun downloadFileBytes(host: String, port: Int = DEFAULT_PORT, remotePath: String, authToken: String? = null): ByteArray? = safely {
        val output = ByteArrayOutputStream()
        var offset = 0L
        var totalSize: Long? = null
        do {
            currentCoroutineContext().ensureActive()
            val result = rpc(host, port, authToken, "fs.download", buildJsonObject {
                put("path", remotePath); put("offset", offset); put("maxBytes", CHUNK_SIZE)
            })
            val chunk = DownloadChunk(Base64.getDecoder().decode(result.text("dataBase64")), result.longNumber("offset"), result.longNumber("totalSize"), result.flag("eof"), result["sha256"]?.jsonPrimitive?.contentOrNull.orEmpty())
            if (chunk.offset != offset || chunk.totalSize < offset || chunk.totalSize > Int.MAX_VALUE ||
                (totalSize != null && totalSize != chunk.totalSize) || chunk.bytes.size > CHUNK_SIZE ||
                result.number("size") != chunk.bytes.size || chunk.bytes.size.toLong() > chunk.totalSize - offset) {
                throw IOException("Invalid download chunk")
            }
            totalSize = chunk.totalSize
            output.write(chunk.bytes)
            offset += chunk.bytes.size
            if (chunk.eof) {
                if (offset != totalSize) throw IOException("Truncated download")
                break
            }
            if (chunk.bytes.isEmpty()) throw IOException("Download made no progress")
        } while (true)
        output.toByteArray()
    }

    private suspend fun rpc(host: String, port: Int, authToken: String?, method: String, params: JsonObject = buildJsonObject {}): JsonObject {
        currentCoroutineContext().ensureActive()
        require(host.isNotBlank() && port in 1..65535)
        val requestId = nextId.getAndIncrement()
        val resolvedAuth = authToken ?: defaultAuthProvider?.invoke()
        val request = buildJsonObject {
            put("jsonrpc", "2.0"); put("id", requestId); put("method", method); put("params", params)
            if (!resolvedAuth.isNullOrEmpty()) put("auth", resolvedAuth)
        }.toString().toByteArray(Charsets.UTF_8)
        require(request.size <= MAX_FRAME_BYTES)
        val context = currentCoroutineContext()
        return suspendCancellableCoroutine { continuation ->
            val socket = Socket()
            continuation.invokeOnCancellation { runCatching { socket.close() } }
            try {
                val result = socket.use {
            socket.soTimeout = 5000
            socket.connect(InetSocketAddress(host.removeSurrounding("[", "]"), port), 3000)
            socket.getOutputStream().apply { write(request); write(10); flush() }
            val input = socket.getInputStream().buffered()
            val response = ByteArrayOutputStream()
            while (true) {
                context.ensureActive()
                val next = input.read()
                if (next < 0) throw EOFException("Missing JSON-RPC newline")
                if (next == 10) break
                if (response.size() >= MAX_FRAME_BYTES) throw IOException("JSON-RPC response too large")
                response.write(next)
            }
            val envelope = json.parseToJsonElement(response.toString("UTF-8")).jsonObject
            if (envelope["jsonrpc"]?.jsonPrimitive?.contentOrNull != "2.0" ||
                envelope["id"]?.jsonPrimitive?.longOrNull != requestId ||
                envelope["error"]?.let { it !is JsonNull } == true) throw IOException("Invalid or failed JSON-RPC response")
            envelope["result"] as? JsonObject ?: throw IOException("Missing JSON-RPC result")
                }
                continuation.resume(result)
            } catch (error: Exception) {
                continuation.resumeWithException(error)
            }
        }
    }

    private suspend fun <T> safely(block: suspend () -> T): T? = withContext(Dispatchers.IO) {
        try {
            block()
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            null
        }
    }

    private fun JsonObject.text(key: String): String = get(key)?.jsonPrimitive?.contentOrNull ?: throw IOException("Missing $key")
    private fun JsonObject.number(key: String): Int = get(key)?.jsonPrimitive?.intOrNull ?: throw IOException("Invalid $key")
    private fun JsonObject.longNumber(key: String): Long = get(key)?.jsonPrimitive?.longOrNull ?: throw IOException("Invalid $key")
    private fun JsonObject.flag(key: String): Boolean = get(key)?.jsonPrimitive?.booleanOrNull ?: throw IOException("Invalid $key")
    private fun JsonObject.terminal() = TerminalSessionInfo(text("sessionId"), text("name"), text("shell"), get("cols")?.jsonPrimitive?.intOrNull ?: 100, get("rows")?.jsonPrimitive?.intOrNull ?: 32, get("alive")?.jsonPrimitive?.booleanOrNull ?: true)

    companion object {
        const val DEFAULT_PORT = 43827
        private const val CHUNK_SIZE = 48 * 1024
        private const val MAX_FRAME_BYTES = 2 * 1024 * 1024
    }
}
