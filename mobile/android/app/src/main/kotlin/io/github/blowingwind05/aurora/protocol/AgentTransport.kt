// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.core.MAX_PNG
import io.github.blowingwind05.aurora.core.clipId
import io.github.blowingwind05.aurora.network.DirectSockets
import java.io.DataInputStream
import java.io.IOException
import java.net.Proxy
import java.security.MessageDigest
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.serialization.json.*
import okhttp3.*
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.RequestBody.Companion.toRequestBody
import kotlin.coroutines.resumeWithException

// The relay address is scoped by withAgentEndpoint. It is never the TLS identity.
internal class AgentTransport(
    endpoint: AuroraAgentClient.Endpoint,
    private val identity: AuroraIdentityStore.ClientIdentity,
) {
    private val pin = requireNotNull(AuroraNative.certificatePin(endpoint.pin))
    private val origin = HttpUrl.Builder().scheme("https")
        .host(endpoint.host.removeSurrounding("[", "]")).port(endpoint.port).build()

    private fun client(): OkHttpClient {
        // A fresh context and no pooling: every connection must perform client auth.
        val tls = AuroraProtocolClient.pinnedTls(identity, pin)
        return base.newBuilder()
            .apply { DirectSockets.configure(this, origin.host) }
            .sslSocketFactory(tls.context.socketFactory, tls.trust)
            .hostnameVerifier { _, session ->
                try {
                    session.localCertificates?.firstOrNull() == identity.certificate &&
                        MessageDigest.isEqual(pin, MessageDigest.getInstance("SHA-256")
                            .digest(session.peerCertificates.first().encoded))
                } finally {
                    session.invalidate()
                }
            }.build()
    }

    fun open(listener: WebSocketListener): WebSocket {
        val request = Request.Builder().url(origin.newBuilder().addPathSegment("rpc").build()).build()
        return client().newWebSocket(request, listener)
    }

    suspend fun transfer(session: String, id: String, size: Int, upload: ByteArray? = null): ByteArray {
        require(size in 1..MAX_PNG && (upload == null || upload.size == size))
        val url = origin.newBuilder().addPathSegment("clipboard").addPathSegment(clipId(id)).build()
        val request = Request.Builder().url(url)
            .header("Connection", "close").header("X-Aurora-Session", clipId(session))
            .header("Accept-Encoding", "identity")
        if (upload != null) request.put(upload.toRequestBody(OCTETS))
        val call = client().newCall(request.build())
        return suspendCancellableCoroutine { continuation ->
            continuation.invokeOnCancellation { call.cancel() }
            call.enqueue(object : Callback {
                override fun onFailure(call: Call, e: IOException) = continuation.resumeWithException(e)

                override fun onResponse(call: Call, response: Response) {
                    val result = runCatching {
                        response.use {
                            require(it.protocol == Protocol.HTTP_1_1 && it.code == 200)
                            require(it.header("Transfer-Encoding") == null && it.headers("Content-Length").size == 1)
                            require(it.header("Content-Encoding").let { encoding -> encoding == null || encoding == "identity" })
                            val body = requireNotNull(it.body)
                            val length = body.contentLength()
                            if (upload == null) {
                                require(body.contentType() == OCTETS && length == size.toLong())
                                ByteArray(size).also { bytes -> DataInputStream(body.byteStream()).readFully(bytes) }
                            } else {
                                require(length in 1L..4096L && body.contentType()?.let { type ->
                                    type.type == "application" && type.subtype == "json"
                                } == true)
                                val ack = Json.parseToJsonElement(body.string()).jsonObject
                                require(ack["ok"] == JsonPrimitive(true) && ack["applied"] == JsonPrimitive(id))
                                byteArrayOf()
                            }
                        }
                    }
                    continuation.resumeWith(result)
                }
            })
        }
    }

    companion object {
        private val OCTETS = "application/octet-stream".toMediaType()
        private val base = OkHttpClient.Builder()
            .protocols(listOf(Protocol.HTTP_1_1))
            .connectionSpecs(listOf(ConnectionSpec.MODERN_TLS))
            .proxy(Proxy.NO_PROXY)
            .connectionPool(ConnectionPool(0, 1, TimeUnit.SECONDS))
            .followRedirects(false).followSslRedirects(false).retryOnConnectionFailure(false)
            .connectTimeout(3, TimeUnit.SECONDS).readTimeout(5, TimeUnit.SECONDS).writeTimeout(5, TimeUnit.SECONDS)
            // OkHttp proposes permessage-deflate by default. Aurora negotiates no extensions.
            .addInterceptor { chain ->
                chain.proceed(chain.request().newBuilder().removeHeader("Sec-WebSocket-Extensions").build())
            }.build()
    }
}
