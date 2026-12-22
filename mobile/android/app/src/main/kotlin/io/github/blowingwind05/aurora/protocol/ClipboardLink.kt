// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.core.ClipContent
import io.github.blowingwind05.aurora.core.ClipOffer
import io.github.blowingwind05.aurora.core.clipId
import kotlinx.coroutines.*
import kotlinx.coroutines.channels.ReceiveChannel
import kotlinx.coroutines.selects.onTimeout
import kotlinx.coroutines.selects.select
import kotlinx.serialization.json.*

internal interface ClipboardLink {
    val incoming: ReceiveChannel<JsonObject>
    suspend fun ping()
    suspend fun send(params: JsonObject)
    suspend fun download(id: String, size: Int): ByteArray
    suspend fun upload(id: String, bytes: ByteArray)
}

internal interface LocalClipboard {
    val revision: Long
    val revisions: ReceiveChannel<Long>
    suspend fun read(revision: Long): ClipContent?
    suspend fun apply(revision: Long, content: ClipContent): Boolean
}

private sealed interface Completion {
    class Publish(val offer: ClipOffer, val png: ByteArray?) : Completion
    class Applied(val id: String) : Completion
    class Reject(val id: String) : Completion
    object Done : Completion
}

private suspend fun attempt(failure: Completion, block: suspend () -> Completion): Completion =
    try {
        block()
    } catch (cancel: CancellationException) {
        throw cancel
    } catch (_: Exception) {
        failure
    } catch (_: OutOfMemoryError) {
        failure
    }

// Only the event loop sends control messages. Decoding, provider IO and HTTPS
// run in children, so a newer copy, a remote cancel or focus loss can preempt them.
@OptIn(ExperimentalCoroutinesApi::class)
internal suspend fun ClipboardLink.sync(local: LocalClipboard): Unit = coroutineScope {
    var revision = 0L
    var active: String? = null
    var uploadBytes: ByteArray? = null
    var work: Deferred<Completion>? = null

    fun reset() {
        work?.cancel()
        work = null
        active = null
        uploadBytes = null
    }

    suspend fun change(event: JsonObject) {
        if (active != null && event["cancel"] == JsonPrimitive(true)) reset()
        event["offer"]?.jsonObject?.let { json ->
            val id = clipId(json.getValue("id").jsonPrimitive.content)
            // A local copy may have arrived while awaiting an earlier control reply.
            if (revision != local.revision || (active == null && work != null)) {
                send(buildJsonObject { put("reject", id) })
                return
            }
            reset()
            val offer = runCatching { ClipOffer.remote(json) }.getOrNull()
            if (offer == null) {
                send(buildJsonObject { put("reject", id) })
            } else {
                active = id
                val expected = revision
                work = async {
                    attempt(Completion.Reject(id)) {
                        val content = if (offer.text != null) ClipContent.Text(offer.text)
                            else ClipContent.Png(download(id, offer.size))
                        ensureActive()
                        if (local.revision == expected && local.apply(expected, content)) Completion.Applied(id)
                        else Completion.Reject(id)
                    }
                }
            }
        }
        val id = active ?: return
        if (event["reject"] == JsonPrimitive(id) || event["applied"] == JsonPrimitive(id)) {
            reset()
        } else if (event["pull"] == JsonPrimitive(id)) {
            val bytes = uploadBytes ?: return
            uploadBytes = null
            work = async {
                attempt(Completion.Reject(id)) {
                    upload(id, bytes)
                    Completion.Done // PUT already acknowledged the applied id.
                }
            }
        }
    }

    while (isActive) {
        select<Unit> {
            local.revisions.onReceive { next ->
                revision = next
                val cancel = active != null
                reset()
                if (cancel) send(buildJsonObject { put("cancel", true) })
                work = async {
                    attempt(Completion.Done) {
                        val content = local.read(next) ?: return@attempt Completion.Done
                        Completion.Publish(ClipOffer.local(content), (content as? ClipContent.Png)?.bytes)
                    }
                }
            }
            incoming.onReceive { event -> change(event) }
            val task = work
            if (task != null) task.onAwait { result ->
                work = null
                if (local.revision == revision) {
                    reset()
                    when (result) {
                        is Completion.Publish -> {
                            active = result.offer.id
                            uploadBytes = result.png
                            send(result.offer.params())
                        }
                        is Completion.Applied -> send(buildJsonObject { put("applied", result.id) })
                        is Completion.Reject -> send(buildJsonObject { put("reject", result.id) })
                        Completion.Done -> Unit
                    }
                }
            }
            onTimeout(20_000L) { ping() }
        }
    }
}
