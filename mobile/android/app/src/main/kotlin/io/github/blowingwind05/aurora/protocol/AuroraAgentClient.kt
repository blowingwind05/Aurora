// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.core.AuroraNative
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.doubleOrNull
import kotlinx.serialization.json.intOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.longOrNull
import kotlinx.serialization.json.put
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.util.Base64

class AuroraAgentClient(private val identityStore: AuroraIdentityStore) {
    // The TCP address may be a local relay. Its identity is always the remote host's.
    data class Endpoint(val host: String, val pin: String, val port: Int = DEFAULT_PORT)
    enum class LockState { Unknown, Locked, Unlocked }
    data class LockStateSnapshot(
        val locked: Boolean = false,
        val supported: Boolean = false,
        val focusSupported: Boolean = false,
        val passwordFocused: Boolean = false,
        val sessionStateKnown: Boolean = false,
        val queryFailed: Boolean = false,
    ) {
        val reportedLockState: LockState
            get() = when (AuroraNative.reportedLockState(!queryFailed && sessionStateKnown, locked)) {
                1 -> LockState.Locked
                0 -> LockState.Unlocked
                else -> LockState.Unknown
            }
    }

    data class AgentDisplayInfo(val id: String, val name: String, val width: Int, val height: Int, val refreshRate: Double, val virtual: Boolean)
    data class AgentCapabilities(val hostname: String, val os: String, val arch: String, val agentVersion: String,
                                 val features: Set<String>, val displays: List<AgentDisplayInfo>, val protocol: String) {
        private val flags = requireNotNull(AuroraNative.agentCapabilities(protocol, features.toTypedArray()))
        val supportsFiles get() = flags[0]
        val supportsClipboard get() = flags[1]
        val supportsTerminal get() = flags[2]
        val supportsPower get() = flags[3]
        val supportsLockState get() = flags[4]
    }
    data class TerminalSessionInfo(val sessionId: String, val name: String, val shell: String, val cols: Int = 100, val rows: Int = 32, val alive: Boolean = true)
    data class TerminalReadChunk(val data: String, val nextOffset: Long, val eof: Boolean)
    data class RemoteFileEntry(val name: String, val path: String, val isDir: Boolean, val size: Long, val modTime: Long)
    data class DownloadChunk(val bytes: ByteArray, val offset: Long, val totalSize: Long, val eof: Boolean, val sha256: String)

    suspend fun queryCapabilities(endpoint: Endpoint): AgentCapabilities? = safely {
        capabilities(rpc(endpoint, "system.capabilities"))
    }

    private fun capabilities(result: JsonObject) =
        AgentCapabilities(
            result.text("hostname"), result.text("os"), result.text("arch"), result.text("agentVersion"),
            result.getValue("features").jsonArray.mapTo(mutableSetOf()) {
                require(it.jsonPrimitive.isString)
                it.jsonPrimitive.content
            },
            result["displays"]?.takeUnless { it is JsonNull }?.jsonArray?.map {
                val display = it.jsonObject
                AgentDisplayInfo(display.text("id"), display.text("name"), display.number("width"), display.number("height"),
                    display["refreshRate"]?.jsonPrimitive?.doubleOrNull ?: 0.0, display.flag("virtual"))
            }.orEmpty(), result.text("protocol"),
        )

    suspend fun queryLockState(endpoint: Endpoint): LockState =
        queryLockStateSnapshot(endpoint).reportedLockState

    suspend fun queryLockStateSnapshot(endpoint: Endpoint): LockStateSnapshot = safely {
        parseLockStateSnapshot(rpc(endpoint, "system.lockState"))
    } ?: LockStateSnapshot(queryFailed = true)

    suspend fun sendPowerAction(endpoint: Endpoint, action: String, dryRun: Boolean = false): Boolean = safely {
        require(action in setOf("lock", "sleep", "restart", "shutdown"))
        val result = rpc(endpoint, "system.power", buildJsonObject { put("action", action); put("dryRun", dryRun) })
        result.flag("accepted") && result.text("action") == action
    } ?: false

    private fun validateClipboard(text: String) {
        require(AuroraNative.Clipboard.validText(text))
    }

    suspend fun getClipboard(endpoint: Endpoint): String? = safely {
        rpc(endpoint, "clipboard.get").text("text").also(::validateClipboard)
    }

    suspend fun setClipboard(endpoint: Endpoint, text: String): Boolean = safely {
        validateClipboard(text)
        rpc(endpoint, "clipboard.set", buildJsonObject { put("text", text) }).flag("ok")
    } ?: false

    suspend fun createTerminal(endpoint: Endpoint, name: String = "main", cols: Int = 100, rows: Int = 32): TerminalSessionInfo? = safely {
        require(cols > 0 && rows > 0)
        rpc(endpoint, "terminal.create", buildJsonObject {
            put("name", name); put("cols", cols); put("rows", rows); put("shell", "")
        }).terminal()
    }

    suspend fun listTerminals(endpoint: Endpoint): List<TerminalSessionInfo>? = safely {
        rpc(endpoint, "terminal.list").getValue("sessions").jsonArray.map { it.jsonObject.terminal() }
    }

    suspend fun writeTerminal(endpoint: Endpoint, sessionId: String, data: String): Boolean = safely {
        val result = rpc(endpoint, "terminal.write", buildJsonObject { put("sessionId", sessionId); put("data", data) })
        result.number("written") == data.toByteArray(Charsets.UTF_8).size
    } ?: false

    suspend fun readTerminal(endpoint: Endpoint, sessionId: String, offset: Long, maxBytes: Int = 16384): TerminalReadChunk? = safely {
        require(offset >= 0 && maxBytes > 0)
        val result = rpc(endpoint, "terminal.read", buildJsonObject {
            put("sessionId", sessionId); put("offset", offset); put("maxBytes", maxBytes)
        })
        TerminalReadChunk(result.text("data"), result.longNumber("nextOffset"), result.flag("eof"))
    }

    suspend fun resizeTerminal(endpoint: Endpoint, sessionId: String, cols: Int, rows: Int): Boolean = safely {
        require(cols > 0 && rows > 0)
        rpc(endpoint, "terminal.resize", buildJsonObject {
            put("sessionId", sessionId); put("cols", cols); put("rows", rows)
        }).flag("ok")
    } ?: false

    suspend fun closeTerminal(endpoint: Endpoint, sessionId: String): Boolean = safely {
        rpc(endpoint, "terminal.close", buildJsonObject { put("sessionId", sessionId) }).flag("closed")
    } ?: false

    suspend fun listFiles(endpoint: Endpoint, remotePath: String = "."): List<RemoteFileEntry>? = safely {
        val result = rpc(endpoint, "fs.list", buildJsonObject { put("path", remotePath) })
        result["entries"]?.takeUnless { it is JsonNull }?.jsonArray?.map {
            val entry = it.jsonObject
            RemoteFileEntry(entry.text("name"), entry.text("path"), entry.flag("isDir"), entry.longNumber("size"), entry.longNumber("modTime"))
        }.orEmpty()
    }

    suspend fun uploadFileBytes(endpoint: Endpoint, remotePath: String, bytes: ByteArray): Boolean = safely {
        withChannel(endpoint) {
            var offset = 0
            do {
                currentCoroutineContext().ensureActive()
                val end = offset + minOf(CHUNK_SIZE, bytes.size - offset)
                val result = request("fs.upload", buildJsonObject {
                    put("path", remotePath)
                    put("offset", offset)
                    put("dataBase64", Base64.getEncoder().encodeToString(bytes.copyOfRange(offset, end)))
                    put("truncate", offset == 0)
                })
                if (result.number("written") != end - offset || result.longNumber("totalSize") != end.toLong()) throw IOException("Incomplete upload chunk")
                offset = end
            } while (offset < bytes.size)
            true
        }
    } ?: false

    suspend fun downloadFileBytes(endpoint: Endpoint, remotePath: String): ByteArray? = safely {
        withChannel(endpoint) {
            val output = ByteArrayOutputStream()
            var offset = 0L
            var totalSize: Long? = null
            do {
                currentCoroutineContext().ensureActive()
                val result = request("fs.download", buildJsonObject {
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
    }

    private suspend fun rpc(endpoint: Endpoint, method: String, params: JsonObject = buildJsonObject {}): JsonObject =
        withTimeoutOrNull(9_000L) {
            withChannel(endpoint) { request(method, params) }
        } ?: throw IOException("Companion request timed out")

    internal suspend fun clipboardSession(endpoint: Endpoint, run: suspend (ClipboardLink) -> Unit) =
        withContext(Dispatchers.IO) {
            withChannel(endpoint) {
                val caps = capabilities(request("system.capabilities"))
                require(caps.supportsClipboard && "clipboardV3" in caps.features)
                run(subscribe())
            }
        }

    private suspend fun <T> withChannel(endpoint: Endpoint, action: suspend AgentSocket.() -> T): T {
        currentCoroutineContext().ensureActive()
        val identity = identityStore.loadExisting() ?: throw IOException("Missing paired client identity")
        return AgentSocket(AgentTransport(endpoint, identity)).use { socket ->
            socket.connect()
            socket.action().also { socket.finish() }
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

    private fun JsonObject.text(key: String): String = get(key)?.jsonPrimitive?.takeIf { it.isString }?.contentOrNull ?: throw IOException("Missing $key")
    private fun JsonObject.number(key: String): Int = get(key)?.jsonPrimitive?.intOrNull ?: throw IOException("Invalid $key")
    private fun JsonObject.longNumber(key: String): Long = get(key)?.jsonPrimitive?.longOrNull ?: throw IOException("Invalid $key")
    private fun JsonObject.flag(key: String): Boolean = get(key)?.jsonPrimitive?.takeUnless { it.isString }?.booleanOrNull ?: throw IOException("Invalid $key")
    private fun JsonObject.terminal() = TerminalSessionInfo(text("sessionId"), text("name"), text("shell"), get("cols")?.jsonPrimitive?.intOrNull ?: 100, get("rows")?.jsonPrimitive?.intOrNull ?: 32, get("alive")?.jsonPrimitive?.booleanOrNull ?: true)

    companion object {
        internal fun parseLockStateSnapshot(result: JsonObject): LockStateSnapshot {
            var malformed = false
            fun flag(name: String): Boolean {
                val value = result[name] ?: return false
                return (value as? JsonPrimitive)?.takeUnless { it.isString }?.booleanOrNull
                    ?: false.also { malformed = true }
            }
            return LockStateSnapshot(flag("locked"), flag("supported"), flag("focusSupported"),
                flag("passwordFocused"), flag("sessionStateKnown"), queryFailed = malformed)
        }
        internal fun companionResult(envelope: JsonObject, id: Long): JsonObject {
            val version = envelope["jsonrpc"]?.jsonPrimitive?.takeIf { it.isString }?.content.orEmpty()
            val result = envelope["result"]
            val error = envelope["error"]
            if (!AuroraNative.agentResult(version, envelope["id"] == kotlinx.serialization.json.JsonPrimitive(id),
                    result != null, result is JsonObject, error != null, error is JsonObject)) {
                throw IOException("Invalid or failed companion response")
            }
            return result as JsonObject
        }

        const val DEFAULT_PORT = 43827
        private const val CHUNK_SIZE = 48 * 1024
    }
}
