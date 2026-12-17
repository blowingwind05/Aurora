// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import java.security.MessageDigest
import java.security.SecureRandom
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch

/** The host reports capabilities independently. A protected desktop can still support gain. */
data class SafetySnapshot(
    val muted: Boolean,
    val restoreAudio: Boolean,
    val lockOnEnd: Boolean,
    val muteAvailable: Boolean,
    val keepMutedAvailable: Boolean,
    val lockAvailable: Boolean,
)

enum class SafetyOption(val wire: String) {
    Lock("lock"), Mute("mute"), Restore("restore"), Gain("gain");

    internal fun valid(value: Int) = value in 0..(if (this == Gain) 100 else 1)

    internal fun action(value: Int): String {
        require(valid(value))
        return if (this == Gain) "gain-$value" else wire + if (value == 1) "-on" else "-off"
    }
}

data class SessionSafetyState(
    val snapshot: SafetySnapshot? = null,
    val gain: Int? = null,
    val unsupported: Boolean = false,
    val gainUnsupported: Boolean = false,
    val blocked: Set<SafetyOption> = emptySet(),
    val changing: SafetyOption? = null,
    val changingGain: Boolean = false,
    val message: String? = null,
    val gainMessage: String? = null,
) {
    fun available(option: SafetyOption): Boolean = option !in blocked && when (option) {
        SafetyOption.Mute -> snapshot?.muteAvailable == true
        SafetyOption.Restore -> snapshot?.keepMutedAvailable == true
        SafetyOption.Lock -> snapshot?.lockAvailable == true
        SafetyOption.Gain -> gain != null && !gainUnsupported
    }

    internal fun value(option: SafetyOption): Int? {
        if (option == SafetyOption.Gain) return gain
        val s = snapshot ?: return null
        val enabled = when (option) {
            SafetyOption.Lock -> s.lockOnEnd
            SafetyOption.Mute -> s.muted
            else -> s.restoreAudio
        }
        return if (enabled) 1 else 0
    }
}

/** A transport can change address. It cannot transfer a policy to another paired identity. */
internal data class SafetyOwner(
    val account: String, val uuid: String, val pin: String, val clientPin: String,
) {
    val preferencePrefix: String? get() {
        if (account.isBlank() || uuid.isBlank()) return null
        val digest = MessageDigest.getInstance("SHA-256")
        for (field in listOf(account, uuid, pin, clientPin)) {
            digest.update("${field.length}:$field".toByteArray())
        }
        return "safety_" + digest.digest().hex() + "_"
    }
}

internal class SafetySession(val owner: SafetyOwner, random: SecureRandom) {
    val id = ByteArray(16).also(random::nextBytes).hex()
}

private fun ByteArray.hex() = joinToString("") { "%02x".format(it) }

internal sealed interface SafetyReply {
    data class Status(val snapshot: SafetySnapshot) : SafetyReply
    data class Gain(val value: Int) : SafetyReply
    enum class Result : SafetyReply { Starting, Pending, Failed, Unsupported, Unavailable, Rejected, Unknown }
}

internal object SafetyWire {
    const val PATH = "aurora-session-safety"
    private val idPattern = Regex("[0-9a-f]{32}")
    private val gain = Regex("0|[1-9][0-9]?|100")
    private val state = Regex("(ok|starting) [01]( [01]){5}")

    fun launchField(id: String): String {
        require(idPattern.matches(id))
        return "&auroraSafetySession=$id"
    }

    fun query(id: String, action: String): String {
        require(idPattern.matches(id))
        require(action in setOf("status", "finish", "gain-status", "mute-on", "mute-off",
            "restore-on", "restore-off", "lock-on", "lock-off") ||
            (action.startsWith("gain-") && gain.matches(action.substring(5))))
        return "session=$id&action=$action"
    }

    // Only called with a response from the authenticated, pinned POST. No trimming or prefix matches.
    fun parse(action: String, code: Int, body: ByteArray): SafetyReply {
        if (code == 404) return SafetyReply.Result.Unsupported
        if (body.size !in 1..64) return SafetyReply.Result.Unknown
        val text = body.toString(Charsets.US_ASCII)
        if (code == 202 && text == "pending") return SafetyReply.Result.Pending
        if (code != 200) return SafetyReply.Result.Unknown
        when (text) {
            "pending" -> return SafetyReply.Result.Pending
            "unsupported" -> return SafetyReply.Result.Unsupported
            "unavailable" -> return SafetyReply.Result.Unavailable
            "rejected" -> return SafetyReply.Result.Rejected
            "failed" -> return SafetyReply.Result.Failed
        }
        if (action.startsWith("gain-")) {
            if (!text.startsWith("gain ") || !gain.matches(text.substring(5))) return SafetyReply.Result.Unknown
            return SafetyReply.Gain(text.substring(5).toInt())
        }
        if (!state.matches(text)) return SafetyReply.Result.Unknown
        if (text.startsWith("starting ")) return SafetyReply.Result.Starting
        return SafetyReply.Status(SafetySnapshot(text[3] == '1', text[5] == '1', text[7] == '1',
            text[9] == '1', text[11] == '1', text[13] == '1'))
    }
}

/**
 * Main-thread owner, one writer per reply family. The transport closure is fixed at launch.
 * Reads and writes in a family never overlap, including verification after a lost reply.
 */
internal class SessionSafetyController(
    val session: SafetySession,
    private val scope: CoroutineScope,
    private val post: suspend (String) -> Pair<Int, ByteArray>?,
    private val publish: (SessionSafetyState) -> Unit,
    private val saved: (SafetyOption) -> Int?,
    private val persist: (SafetyOption, Int) -> Unit,
) {
    private var state = SessionSafetyState()
    private var settingsJob: Job? = null
    private var gainJob: Job? = null
    private var retired = false
    private var finished = false

    private fun update(next: SessionSafetyState) {
        if (retired) return
        state = next
        publish(next)
    }

    private suspend fun request(action: String): SafetyReply {
        currentCoroutineContext().ensureActive()
        val result = try {
            post(SafetyWire.query(session.id, action))
        } catch (cancel: CancellationException) {
            throw cancel
        } catch (_: java.io.IOException) {
            null
        }
        currentCoroutineContext().ensureActive()
        return result?.let { SafetyWire.parse(action, it.first, it.second) } ?: SafetyReply.Result.Unknown
    }

    fun start() {
        check(!retired && settingsJob == null)
        settingsJob = scope.launch {
            readUntilReady(false)
            // Sunshine can return gain even before the media thread is ready. Do not
            // restore it until status has confirmed this playback and its capabilities.
            if (retired || state.unsupported) return@launch
            gainJob = scope.launch {
                readUntilReady(true)
                restore(SafetyOption.Gain)
            }
            for (option in listOf(SafetyOption.Lock, SafetyOption.Mute, SafetyOption.Restore)) restore(option)
        }
    }

    private suspend fun restore(option: SafetyOption) {
        if (!state.available(option)) return
        val target = saved(option) ?: return
        if (target != state.value(option) && option.valid(target)) {
            applyChange(option, target, remember = false)
        }
    }

    fun change(option: SafetyOption, target: Int) {
        if (retired || !state.available(option) || state.value(option) == target) return
        if (!option.valid(target)) return
        if (option == SafetyOption.Gain) {
            if (gainJob?.isActive == true) return
            gainJob = scope.launch { applyChange(option, target, remember = true) }
        } else {
            if (settingsJob?.isActive == true) return
            settingsJob = scope.launch { applyChange(option, target, remember = true) }
        }
    }

    private fun accept(reply: SafetyReply): Boolean {
        when (reply) {
            is SafetyReply.Status -> update(state.copy(snapshot = reply.snapshot))
            is SafetyReply.Gain -> update(state.copy(gain = reply.value))
            else -> return false
        }
        return true
    }

    private suspend fun readUntilReady(gain: Boolean) {
        var wait = 350L
        while (!retired) {
            val reply = request(if (gain) "gain-status" else "status")
            if (accept(reply)) return
            if (reply == SafetyReply.Result.Unsupported || reply == SafetyReply.Result.Rejected) {
                update(if (gain) state.copy(gainUnsupported = true, gain = null)
                    else state.copy(unsupported = true, gainUnsupported = true, snapshot = null, gain = null))
                return
            }
            delay(wait)
            wait = minOf(4000L, wait * 2)
        }
    }

    private suspend fun applyChange(option: SafetyOption, target: Int, remember: Boolean) {
        val gain = option == SafetyOption.Gain
        update(if (gain) state.copy(changingGain = true, gainMessage = null)
            else state.copy(changing = option, message = null))
        var reply = request(option.action(target))
        // A timeout can mean the write succeeded. Read back, never replay it blindly.
        var wait = 350L
        for (attempt in 1..4) {
            if (reply !in listOf(SafetyReply.Result.Pending, SafetyReply.Result.Starting,
                    SafetyReply.Result.Unavailable, SafetyReply.Result.Unknown)) break
            delay(wait)
            wait *= 2
            reply = request(if (gain) "gain-status" else "status")
        }
        val confirmed = accept(reply)
        val matched = confirmed && state.available(option) && state.value(option) == target
        if (matched && remember && !retired) persist(option, target)
        val message = when {
            matched -> null
            reply == SafetyReply.Result.Unsupported -> "被控端不支持此操作"
            reply == SafetyReply.Result.Rejected -> "被控端已拒绝此操作"
            reply == SafetyReply.Result.Failed -> "被控端未能应用设置"
            else -> "被控端未确认设置，未保存偏好"
        }
        val refused = reply == SafetyReply.Result.Unsupported || reply == SafetyReply.Result.Rejected
        val recheck = !confirmed && !refused
        update(if (gain) state.copy(changingGain = false, gainMessage = message,
            gainUnsupported = refused, gain = if (recheck || refused) null else state.gain)
        else state.copy(changing = null, message = message, snapshot = if (recheck) null else state.snapshot,
            blocked = if (refused) state.blocked + option else state.blocked))
        if (recheck) readUntilReady(gain)
    }

    fun retire() {
        retired = true
        settingsJob?.cancel()
        gainJob?.cancel()
    }

    suspend fun finish(): Boolean {
        if (finished) return false
        finished = true
        retire()
        settingsJob?.join()
        gainJob?.join()
        // After detach Sunshine accepts finish throughout its 45-second grace period.
        return request("finish") is SafetyReply.Status
    }
}
