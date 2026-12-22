// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.core.clipId
import java.io.Closeable
import java.io.IOException
import java.util.concurrent.atomic.AtomicReference
import kotlinx.coroutines.*
import kotlinx.coroutines.channels.Channel
import kotlinx.serialization.json.*
import okhttp3.*
import okio.ByteString

// WebSocket callbacks are ordered. Enqueue a sync result at its wire position,
// before releasing the sender or accepting the next change notification.
internal class AgentSocket(private val transport: AgentTransport) : WebSocketListener(), Closeable {
    private class Pending(val id: Long, val method: String) {
        val reply = CompletableDeferred<JsonObject>()
    }

    private val opened = CompletableDeferred<Unit>()
    private val pending = AtomicReference<Pending?>()
    private val changes = Channel<JsonObject>(16)
    private var nextId = 1L
    private var subscribed = false
    private lateinit var socket: WebSocket

    suspend fun connect() {
        socket = transport.open(this)
        withTimeoutOrNull(9000) { opened.await() } ?: throw IOException("Agent upgrade timed out")
    }

    override fun onOpen(webSocket: WebSocket, response: Response) {
        if (response.protocol != Protocol.HTTP_1_1 || response.header("Sec-WebSocket-Extensions") != null ||
            response.header("Sec-WebSocket-Protocol") != null) {
            fail(IOException("Unexpected WebSocket negotiation"))
            webSocket.cancel()
        } else opened.complete(Unit)
    }

    override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
        fail(IOException("Binary RPC message"))
        webSocket.cancel()
    }

    override fun onMessage(webSocket: WebSocket, text: String) {
        try {
            require(text.length <= MAX_FRAME && text.encodeToByteArray().size <= MAX_FRAME)
            require('\n' !in text && '\r' !in text)
            val envelope = Json.parseToJsonElement(text).jsonObject
            if ("method" in envelope) {
                require(subscribed && envelope["jsonrpc"] == JsonPrimitive("2.0") &&
                    envelope["method"] == JsonPrimitive("clipboard.changed") &&
                    "id" !in envelope && "result" !in envelope && "error" !in envelope)
                change(envelope.getValue("params").jsonObject)
                return
            }
            val call = checkNotNull(pending.get())
            val result = AuroraAgentClient.companionResult(envelope, call.id)
            when (call.method) {
                "clipboard.subscribe" -> {
                    require(result["ok"] == JsonPrimitive(true))
                    clipId(result.getValue("session").jsonPrimitive.content)
                    subscribed = true
                }
                "clipboard.sync" -> change(result)
            }
            check(call.reply.complete(result))
        } catch (e: Exception) {
            fail(e)
            webSocket.cancel()
        }
    }

    private fun change(params: JsonObject) {
        require(params["ok"] == JsonPrimitive(true) && "chunk" !in params)
        if (params.size > 1) check(changes.trySend(params).isSuccess)
    }

    private fun fail(error: Throwable) {
        opened.completeExceptionally(error)
        pending.get()?.reply?.completeExceptionally(error)
        changes.close(error)
    }

    override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) = fail(t)
    override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
        fail(IOException("Agent closed WebSocket"))
        webSocket.close(1000, null)
    }

    suspend fun request(method: String, params: JsonObject = buildJsonObject {}): JsonObject {
        currentCoroutineContext().ensureActive()
        val call = Pending(nextId++, method)
        val message = buildJsonObject {
            put("jsonrpc", AuroraNative.agentRpcVersion())
            put("id", call.id)
            put("method", method)
            put("params", params)
        }.toString()
        require(message.encodeToByteArray().size < MAX_FRAME)
        check(pending.compareAndSet(null, call))
        try {
            if (!socket.send(message)) throw IOException("Agent send failed")
            return withTimeoutOrNull(5000) { call.reply.await() } ?: throw IOException("Agent response timed out")
        } finally {
            pending.compareAndSet(call, null)
        }
    }

    suspend fun subscribe(): ClipboardLink {
        val session = request("clipboard.subscribe").getValue("session").jsonPrimitive.content
        return object : ClipboardLink {
            override val incoming = changes
            override suspend fun ping() { request("ping") }
            override suspend fun send(params: JsonObject) { request("clipboard.sync", params) }
            override suspend fun download(id: String, size: Int) = transport.transfer(session, id, size)
            override suspend fun upload(id: String, bytes: ByteArray) {
                transport.transfer(session, id, bytes.size, bytes)
            }
        }
    }

    private var closing = false

    fun finish() {
        closing = socket.close(1000, null)
    }

    override fun close() {
        if (::socket.isInitialized && !closing) socket.cancel()
        changes.cancel()
    }

    private companion object { const val MAX_FRAME = 4 * 1024 * 1024 }
}
