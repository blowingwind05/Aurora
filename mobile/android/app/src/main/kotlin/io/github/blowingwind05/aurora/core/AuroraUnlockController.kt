// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.core

import io.github.blowingwind05.aurora.core.AuroraNative.Unlock
import io.github.blowingwind05.aurora.core.AuroraNative.Unlock.Action
import io.github.blowingwind05.aurora.core.AuroraNative.Unlock.Event
import io.github.blowingwind05.aurora.core.AuroraNative.Unlock.Mode
import io.github.blowingwind05.aurora.core.AuroraNative.Unlock.Status
import io.github.blowingwind05.aurora.protocol.AuroraAgentClient.LockStateSnapshot
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/** All calls and callbacks are serialized on the session's main coroutine scope. */
internal class AuroraUnlockController(
    private val scope: CoroutineScope,
    private val store: UnlockSecretStore,
    private val key: DeviceSecretKey,
    remoteIsWindows: Boolean,
    private val current: () -> Boolean,
    private val query: suspend () -> LockStateSnapshot,
    private val sendKey: (Int, Boolean) -> Boolean,
    private val sendUtf8Text: (ByteArray) -> Boolean,
    private val onSnapshot: (LockStateSnapshot) -> Unit,
    private val onState: (Boolean, Status) -> Unit,
    verifyDelayMs: Int = Unlock.DEFAULT_VERIFY_DELAY_MS,
    focusPollMs: Int = Unlock.DEFAULT_FOCUS_POLL_MS,
    maxFocusPolls: Int = Unlock.DEFAULT_MAX_FOCUS_POLLS,
) : AutoCloseable {
    private val machine = Unlock(verifyDelayMs, focusPollMs, maxFocusPolls, remoteIsWindows)
    private var generation = 0L
    private var actionJob: Job? = null
    private var deadlineJob: Job? = null
    private var closed = false
    private var autoStarted = false
    val isBusy get() = !closed && machine.isBusy

    fun triggerAutoUnlock(): Boolean {
        if (closed || autoStarted || !machine.isIdle || !current() ||
            !store.hasSavedPassword(key) || !store.autoUnlockEnabled(key)) return false
        autoStarted = true
        start(Event.START_AUTO)
        return true
    }

    fun triggerManualUnlock(): Boolean {
        if (closed || isBusy || !current() || !store.hasSavedPassword(key)) return false
        start(Event.START_MANUAL)
        return true
    }

    private fun start(event: Event) {
        val attempt = ++generation
        onState(true, Status.NONE)
        apply(attempt, machine.step(event))
    }

    private fun valid(attempt: Long) = !closed && generation == attempt && current()

    private fun apply(attempt: Long, result: Unlock.Result) {
        if (!valid(attempt)) return
        if (result.finished) {
            ++generation
            actionJob?.cancel()
            deadlineJob?.cancel()
            onState(false, result.status)
            return
        }
        if (result.action == Action.SEND_SECRET || result.deadlineMs > 0) {
            deadlineJob?.cancel()
            deadlineJob = null
        }
        if (result.deadlineMs > 0) {
            deadlineJob = scope.launch {
                delay(result.deadlineMs.toLong())
                if (valid(attempt)) apply(attempt, machine.step(Event.TIMER, queryFailed = true))
            }
        }
        if (result.action == Action.NONE) return
        // Launch lazily so an immediate callback cannot overwrite the next action's job.
        val job = scope.launch(start = CoroutineStart.LAZY) {
            when (result.action) {
                Action.QUERY_LOCK -> {
                    val sample = try {
                        query()
                    } catch (e: CancellationException) {
                        throw e
                    } catch (_: Exception) {
                        LockStateSnapshot(queryFailed = true)
                    }
                    if (!valid(attempt)) return@launch
                    onSnapshot(sample)
                    apply(attempt, machine.step(Event.LOCK_REPLY, sample.locked, sample.supported,
                        sample.focusSupported, sample.passwordFocused, sample.sessionStateKnown, sample.queryFailed))
                }
                Action.SEND_WAKE -> {
                    val delivered = tap(attempt, Unlock.WAKE_SPACE_VK)
                    acknowledge(attempt, Event.WAKE_SENT, Event.WAKE_ACK, delivered)
                }
                Action.SEND_SECRET -> {
                    val delivered = deliverSecret(attempt, result.mode)
                    acknowledge(attempt, Event.SECRET_SENT, Event.INPUT_ACK, delivered)
                }
                Action.WAIT_TIMER -> {
                    delay(result.delayMs.toLong())
                    if (valid(attempt)) apply(attempt, machine.step(Event.TIMER))
                }
                Action.NONE -> Unit
            }
        }
        actionJob = job
        job.start()
    }

    private fun acknowledge(attempt: Long, sent: Event, ack: Event, delivered: Boolean) {
        if (!valid(attempt)) return
        val result = machine.step(sent, delivered = delivered)
        // Both acknowledgements belong to the same action; process them before starting the next timer.
        val acknowledged = if (!result.finished) machine.step(ack, delivered = delivered) else result
        apply(attempt, if (acknowledged.action != Action.NONE || acknowledged.finished) acknowledged else result)
    }

    private fun tap(attempt: Long, vk: Int): Boolean {
        if (!valid(attempt)) return false
        val down = sendKey(vk, true)
        val up = sendKey(vk, false)
        return down && up
    }

    private suspend fun deliverSecret(attempt: Long, mode: Mode): Boolean {
        val secret = try { store.loadPassword(key) } catch (_: Exception) { null } ?: return false
        try {
            if (!AuroraNative.Unlock.validSecret(secret) || !valid(attempt)) return false
            when (mode) {
                Mode.DIRECT -> Unit
                Mode.WINDOWS_FALLBACK -> {
                    if (!tap(attempt, Unlock.WAKE_SPACE_VK)) return false
                    delay(Unlock.WIN_CLEAR_DELAY_MS)
                    if (!valid(attempt)) return false
                    val ctrl = sendKey(Unlock.CTRL_LEFT_VK, true)
                    var released = false
                    val selected = try { ctrl && tap(attempt, Unlock.KEY_A_VK) }
                        finally { released = sendKey(Unlock.CTRL_LEFT_VK, false) }
                    if (!selected || !released || !tap(attempt, Unlock.WAKE_BACKSPACE_VK)) return false
                    delay(Unlock.WIN_TEXT_DELAY_MS)
                }
                Mode.GENERIC -> {
                    if (!tap(attempt, Unlock.WAKE_BACKSPACE_VK)) return false
                    delay(Unlock.GENERIC_TEXT_DELAY_MS)
                }
            }
            if (!valid(attempt) || !sendUtf8Text(secret)) return false
            delay(Unlock.ENTER_DELAY_MS)
            return tap(attempt, Unlock.ENTER_VK)
        } finally {
            secret.fill(0)
        }
    }

    fun cancelAttempt() = cancel(Event.DISABLED)

    fun playbackLost() = cancel(Event.PLAYBACK_LOST)

    private fun cancel(event: Event) {
        if (closed) return
        ++generation
        actionJob?.cancel()
        deadlineJob?.cancel()
        machine.step(event)
        if (machine.isBusy) machine.step(Event.DISABLED)
        onState(false, Status.NONE)
    }

    override fun close() {
        if (closed) return
        cancelAttempt()
        closed = true
        machine.close()
    }

    companion object {
        fun message(status: Status): String? = when (status) {
            Status.NONE -> null
            Status.UNLOCKED -> "远端桌面已解锁"
            Status.NO_FOCUS -> "未检测到锁屏密码框聚焦，请手动解锁"
            Status.UNSUPPORTED -> "无法确认远端锁屏状态，请手动解锁"
            Status.REJECTED -> "播放进程拒绝了自动解锁请求，密码未发送"
            Status.FAILED -> "自动解锁未成功，请手动输入密码"
        }
    }
}
