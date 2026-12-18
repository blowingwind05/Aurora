// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import java.security.MessageDigest
import io.github.blowingwind05.aurora.core.AuroraNative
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
    // Wire keys are the existing preference keys. Ordinals follow aurora_safety_switches.
    Lock("lock"), Mute("mute"), Restore("restore"), Gain("gain")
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
    private fun plan(option: SafetyOption?, target: Int, values: IntArray): String? {
        val flags = snapshot?.run {
            booleanArrayOf(muted, restoreAudio, lockOnEnd, muteAvailable, keepMutedAvailable, lockAvailable)
        }
        val mask = blocked.fold(if (gainUnsupported) 1 shl SafetyOption.Gain.ordinal else 0) { bits, item ->
            bits or (1 shl item.ordinal)
        }
        return AuroraNative.safetyPlan(flags, gain ?: -1, mask, option?.ordinal ?: -1, target, values)
    }

    // One native projection per immutable snapshot, including all UI capabilities.
    private val projection by lazy { IntArray(8).also { plan(null, -1, it) } }
    fun available(option: SafetyOption) = projection[4 + option.ordinal] != 0
    internal fun value(option: SafetyOption) = projection[option.ordinal].takeIf { it >= 0 }
    internal fun action(option: SafetyOption, target: Int) = plan(option, target, IntArray(8))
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

    fun parse(action: String, code: Int, body: ByteArray): SafetyReply =
        response(if (action.startsWith("gain-")) SafetyOption.Gain else null,
            null, 0, code, body).reply

    data class Decision(val reply: SafetyReply, val waitMs: Int, val matched: Boolean,
                        val refused: Boolean, val refresh: Boolean)

    // Same order as AURORA_SAFE_* in aurora_session.h. Only pinned POST results enter here.
    fun response(option: SafetyOption?, target: Int?, attempt: Int, code: Int, body: ByteArray?): Decision {
        val raw = AuroraNative.safetyResponse(option?.ordinal ?: -1, target ?: -1, target != null, attempt, code, body)
        fun flag(index: Int) = raw[index] != 0
        val reply = when (raw[0]) {
            1 -> SafetyReply.Status(SafetySnapshot(flag(2), flag(3), flag(4), flag(5), flag(6), flag(7)))
            2 -> SafetyReply.Gain(raw[1])
            3 -> SafetyReply.Result.Starting
            4 -> SafetyReply.Result.Pending
            5 -> SafetyReply.Result.Unavailable
            6 -> SafetyReply.Result.Unsupported
            7 -> SafetyReply.Result.Rejected
            8 -> SafetyReply.Result.Failed
            else -> SafetyReply.Result.Unknown
        }
        return Decision(reply, raw[8], flag(9), flag(10), flag(11))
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

    private suspend fun request(action: String, option: SafetyOption? = null,
                                target: Int? = null, attempt: Int = 0): SafetyWire.Decision {
        currentCoroutineContext().ensureActive()
        val result = try {
            post(SafetyWire.query(session.id, action))
        } catch (cancel: CancellationException) {
            throw cancel
        } catch (_: java.io.IOException) {
            null
        }
        currentCoroutineContext().ensureActive()
        return SafetyWire.response(option, target, attempt, result?.first ?: 0, result?.second)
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
            for (option in SafetyOption.entries) if (option != SafetyOption.Gain) restore(option)
        }
    }

    private suspend fun restore(option: SafetyOption) {
        if (!state.available(option)) return
        val target = saved(option) ?: return
        val action = state.action(option, target) ?: return
        applyChange(option, target, action, remember = false)
    }

    fun change(option: SafetyOption, target: Int) {
        if (retired) return
        val action = state.action(option, target) ?: return
        if (option == SafetyOption.Gain) {
            if (gainJob?.isActive == true) return
            gainJob = scope.launch { applyChange(option, target, action, remember = true) }
        } else {
            if (settingsJob?.isActive == true) return
            settingsJob = scope.launch { applyChange(option, target, action, remember = true) }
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
        var attempt = 0
        while (!retired) {
            val next = request(if (gain) "gain-status" else "status",
                if (gain) SafetyOption.Gain else null, attempt = attempt++)
            if (accept(next.reply)) return
            if (next.refused) {
                update(if (gain) state.copy(gainUnsupported = true, gain = null)
                    else state.copy(unsupported = true, gainUnsupported = true, snapshot = null, gain = null))
                return
            }
            delay(next.waitMs.toLong())
        }
    }

    private suspend fun applyChange(option: SafetyOption, target: Int, action: String, remember: Boolean) {
        val gain = option == SafetyOption.Gain
        update(if (gain) state.copy(changingGain = true, gainMessage = null)
            else state.copy(changing = option, message = null))
        var next = request(action, option, target)
        var attempt = 0
        while (!retired && next.waitMs > 0) {
            delay(next.waitMs.toLong())
            next = request(if (gain) "gain-status" else "status", option, target, ++attempt)
        }
        val reply = next.reply
        accept(reply)
        val matched = next.matched
        if (matched && remember && !retired) persist(option, target)
        val message = when {
            matched -> null
            reply == SafetyReply.Result.Unsupported -> "被控端不支持此操作"
            reply == SafetyReply.Result.Rejected -> "被控端已拒绝此操作"
            reply == SafetyReply.Result.Failed -> "被控端未能应用设置"
            else -> "被控端未确认设置，未保存偏好"
        }
        val refused = next.refused
        val recheck = next.refresh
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
        return request("finish").reply is SafetyReply.Status
    }
}
