// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.protocol

import io.github.blowingwind05.aurora.core.AuroraNative
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.model.ActiveStreamSession
import io.github.blowingwind05.aurora.model.HostResolutionMode
import io.github.blowingwind05.aurora.model.PrivacyProtectionMode
import io.github.blowingwind05.aurora.model.StreamPreferences
import io.github.blowingwind05.aurora.model.chromaText
import io.github.blowingwind05.aurora.media.DecoderFormats
import io.github.blowingwind05.aurora.media.VideoFormat
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch

/** Main-thread owner of a single launch. The shared flow owns completion, polling and retirement. */
internal class DisplaySession(
    private val epoch: Long,
    private val scope: CoroutineScope,
    private val current: () -> ActiveStreamSession?,
    private val post: suspend (DisplayQuery) -> DisplayInventory?,
    private val publish: (ActiveStreamSession) -> Unit,
    private val confirm: (Int) -> Unit,
    private val present: (Int, Long) -> Unit,
    private val notice: (String) -> Unit,
    private val prepareResize: (Int, Int, Int) -> Boolean = { _, _, _ -> false },
    private val armResize: (Int, Long, Int, Int, Int) -> Unit = { _, _, _, _, _ -> },
    private val finishResize: (Boolean) -> Boolean = { false },
    private val supports444: (Int, Int, Int) -> Boolean = { _, _, _ -> false },
    private val saveChroma: (Int) -> Unit = {},
    private var initialChroma: Int? = null,
    private val saveResolution: (HostResolutionMode) -> Unit = {},
    private val onIdle: () -> Unit = {},
    private val localFormats: (Int, Int, Int) -> DecoderFormats = { _, _, _ -> DecoderFormats(0) },
    private val prepareFormat: (Int, Int, Int, Int) -> Boolean = { _, _, _, _ -> false },
    private val formatFailed: () -> Boolean = { false },
    private val saveFormat: (VideoFormat, Boolean) -> Unit = { _, _ -> },
    private val rendered: () -> Boolean = { true },
    private val hasPresentedFormat: (Int) -> Boolean = { true },
    private val initialHdrLast: Boolean = false,
) {
    private var job: Job? = null
    private var inventory: DisplayInventory? = null
    // After a failed switch, a late list must not substitute for local presentation.
    private var rejectedChroma: Int? = null
    private var closed = false
    private var topology: ByteArray? = null
    private val timing = IntArray(2)
    private var refreshUntil = 0L
    private var revision = 0L

    /** Called only for confirmed privacy replies. Keep the shared value across restoration. */
    fun privacyChanged(mode: PrivacyProtectionMode) {
        val active = session() ?: return
        val off = mode == PrivacyProtectionMode.DisplayOff
        if (!off && topology == null && mode == PrivacyProtectionMode.Off) return
        topology = AuroraNative.beginTopology(topology, inventory?.activeId.displayBits(), off, timing)
        refreshUntil = System.nanoTime() + timing[0] * 1_000_000L
        revision++
        // Wake an idle list poll immediately. A user command retains its flow and frame barrier.
        if (!active.switchingDisplay && active.pendingFps == null) {
            job?.cancel()
            observe("list", list)
        }
    }

    private fun observeTopology(reply: DisplayInventory?): DisplayInventory? {
        val state = topology ?: return reply
        val flags = AuroraNative.observeTopology(state, reply?.displays.orEmpty().outputRows(),
            reply?.activeId.displayBits(), reply?.available == true, reply?.canSelect == true)
        if (flags and 2 != 0) refreshUntil = 0L
        if (reply == null || flags and 1 == 0) return reply
        return reply.copy(displays = reply.displays.map { it.copy(name = "Aurora Virtual Display", isVirtual = true, removable = false) })
    }

    // A second user switch may interrupt the follow-up itself. Never resend it again.
    private var resent = false
    private val list = checkNotNull(DisplayQuery.build("list"))

    private fun session() = current()?.takeIf { !closed && it.streamEpoch == epoch }

    fun close() {
        if (resizeDeadline != null) {
            resizeDeadline?.cancel()
            resizeDeadline = null
            finishResize(false)
        }
        closed = true
        job?.cancel()
        inventory = null
    }

    fun start() {
        if (job == null && !closed) observe("list", list, initial = true)
    }

    // Bound the input pause even when a blocking TLS read outlives the shared poll budget.
    private var resizeDeadline: Job? = null

    fun resize(source: ActiveStreamSession, mode: HostResolutionMode, screenWidth: Int, screenHeight: Int) {
        val active = session() ?: return
        val snapshot = inventory ?: return
        val display = snapshot.active ?: return
        if (source.streamEpoch != epoch || active.watchOnly || active.changingAdaptive || active.switchingDisplay ||
            active.pendingFps != null || source.activeDisplayId != display.id ||
            active.activeDisplayId != display.id || !snapshot.canResize) return
        val (width, height) = mode.resolveDimensions(display.width, display.height, screenWidth, screenHeight)
        if (snapshot.videoWidth == width && snapshot.videoHeight == height) {
            publish(active.copy(metrics = active.metrics.copy(width = width, height = height)))
            saveResolution(mode)
            return
        }
        configure(active, snapshot, width, height, mode, null)
    }

    private data class Change(
        val original: DisplayInventory, val target: VideoFormat, val hdrLast: Boolean,
        val wantedHdr: Boolean, val wantedChroma: Int, val revision: Long,
        val tried: Int = target.bit, val restoring: Boolean = false, val decoderFailed: Boolean = false,
    )
    private var change: Change? = null
    private var rejectedFormat = 0

    private fun pick(snapshot: DisplayInventory, hdr: Boolean, chroma: Int, hdrLast: Boolean,
                     excluded: Int = 0,
                     local: DecoderFormats = localFormats(snapshot.videoWidth, snapshot.videoHeight, snapshot.videoFps)): VideoFormat? {
        val current = VideoFormat.of(snapshot.videoFormat) ?: return null
        if (!snapshot.available || !snapshot.canConfigure || snapshot.active == null ||
            snapshot.videoFormats and current.bit == 0 || current.bit == rejectedFormat || !hasPresentedFormat(current.bit) ||
            snapshot.videoChroma?.let { it != current.chroma } == true) return null
        val target = local.pick(snapshot.videoFormats and excluded.inv(), current.bit, hdr, chroma, hdrLast) ?: return null
        return target.takeUnless { it.bit == current.bit }
    }

    private fun canChangeHdr(snapshot: DisplayInventory): Boolean {
        val current = VideoFormat.of(snapshot.videoFormat) ?: return false
        return pick(snapshot, !current.hdr, current.chroma, true) != null
    }

    fun quality(source: ActiveStreamSession, hdr: Boolean?, chroma: Int?, hdrLast: Boolean) {
        val active = session() ?: return
        val snapshot = inventory ?: return
        if (source.streamEpoch != epoch || active.watchOnly || active.changingAdaptive || active.switchingDisplay ||
            active.pendingFps != null || active.pendingBitrateKbps != null || source.activeDisplayId != snapshot.activeId ||
            active.activeDisplayId != snapshot.activeId || !rendered()) return
        if (snapshot.videoFormats == 0 || snapshot.videoFormat == 0) {
            if (hdr == null && chroma != null) legacyChroma(source, chroma)
            return
        }
        val current = VideoFormat.of(snapshot.videoFormat) ?: return
        val wantedHdr = hdr ?: current.hdr
        val wantedChroma = chroma ?: current.chroma
        if (wantedHdr == current.hdr && wantedChroma == current.chroma) return
        val local = localFormats(snapshot.videoWidth, snapshot.videoHeight, snapshot.videoFps)
        val target = pick(snapshot, wantedHdr, wantedChroma, hdrLast, local = local)
        TraceLog.event("display", "format_plan", "from" to current.bit, "target" to target?.bit,
            "hdr" to wantedHdr, "chroma" to wantedChroma, "hostFormats" to snapshot.videoFormats,
            "possible" to local.possible, "confirmed" to local.confirmed)
        initialChroma = null
        if (target == null) {
            notice("当前设备无法使用所选画质组合")
            return
        }
        configure(active, snapshot, snapshot.videoWidth, snapshot.videoHeight, null, target.chroma,
            Change(snapshot, target, hdrLast, wantedHdr, wantedChroma, revision))
    }

    // Keep the entire negotiation in one quality slot. Each candidate consumes
    // a distinct bit. Restoring the old stream never consumes a candidate.
    private fun tryAnother(active: ActiveStreamSession, change: Change, proof: DisplayInventory): Boolean {
        val old = change.original
        if (change.revision != revision || active.watchOnly || !rendered() ||
            active.choices.hdr != null || active.choices.chroma != null ||
            active.activeDisplayId != old.activeId || proof.activeId != old.activeId ||
            proof.videoFormat != old.videoFormat || proof.videoWidth != old.videoWidth ||
            proof.videoHeight != old.videoHeight || proof.videoFps != old.videoFps) return false
        val target = pick(proof, change.wantedHdr, change.wantedChroma, change.hdrLast,
            excluded = change.tried) ?: return false
        val next = change.copy(original = proof, target = target, tried = change.tried or target.bit, restoring = false)
        configure(active, proof, proof.videoWidth, proof.videoHeight, null, target.chroma, next)
        return true
    }

    private fun canChange(snapshot: DisplayInventory): Boolean {
        if (snapshot.videoFormats != 0 && snapshot.videoFormat != 0) {
            val current = VideoFormat.of(snapshot.videoFormat) ?: return false
            return pick(snapshot, current.hdr, if (current.chroma == 444) 420 else 444, false) != null
        }
        return snapshot.available && snapshot.active != null && snapshot.canConfigure && snapshot.canConfigureChroma &&
            snapshot.videoChroma != rejectedChroma &&
            snapshot.videoChroma != null && (snapshot.videoChroma == 444 ||
                supports444(snapshot.videoWidth, snapshot.videoHeight, snapshot.videoFps))
    }

    fun chroma(source: ActiveStreamSession, value: Int) = quality(source, null, value, false)

    private fun legacyChroma(source: ActiveStreamSession, value: Int) {
        val active = session() ?: return
        val snapshot = inventory ?: return
        if (source.streamEpoch != epoch || active.watchOnly || active.changingAdaptive || active.switchingDisplay ||
            active.pendingFps != null || active.pendingBitrateKbps != null || source.activeDisplayId != snapshot.activeId ||
            active.activeDisplayId != snapshot.activeId || value !in StreamPreferences.chromaOptions ||
            value == snapshot.videoChroma || !canChange(snapshot)) return
        initialChroma = null
        configure(active, snapshot, snapshot.videoWidth, snapshot.videoHeight, null, value)
    }

    private fun configure(active: ActiveStreamSession, snapshot: DisplayInventory, width: Int, height: Int,
                          mode: HostResolutionMode?, chroma: Int?, nextFormat: Change? = null) {
        val display = snapshot.active ?: return
        val fps = snapshot.videoFps
        val command = DisplayQuery.build("configure", display.id, fps = fps, width = width,
            height = height, chroma = chroma ?: 0, format = nextFormat?.target?.bit ?: 0) ?: return
        val prepared = if (nextFormat == null) prepareResize(width, height, fps)
            else prepareFormat(width, height, fps, nextFormat.target.bit)
        if (nextFormat != null) TraceLog.event("display", "format_prepare",
            "target" to nextFormat.target.bit, "tried" to nextFormat.tried,
            "restoring" to nextFormat.restoring, "prepared" to prepared)
        if (!prepared) {
            if (nextFormat != null) {
                // No write was sent. A local prepare failure leaves the old decoder intact.
                if (!nextFormat.restoring && tryAnother(active, nextFormat, snapshot)) return
                if (active.switchingDisplay) {
                    finishFormat(active, nextFormat, null)
                    return
                }
            }
            notice(when {
                nextFormat != null -> "当前设备无法切换到所选画质，串流继续"
                chroma != null -> "当前播放器无法切换色度采样，串流继续"
                else -> "当前播放器无法切换分辨率，串流继续"
            })
            return
        }
        job?.cancel()
        change = nextFormat
        publish(active.copy(switchingDisplay = true, pendingResolution = mode, pendingChroma = chroma,
            pendingHdr = nextFormat?.target?.hdr))
        resizeDeadline = scope.launch {
            delay(25_000)
            job?.cancel()
            completeResize(null)
        }
        job = scope.launch {
            val flow = DisplayInventory.Flow("configure", display.id, null, fps, width, height)
            var next = command
            while (session() != null) {
                val requestedRevision = revision
                val response = try {
                    post(next)
                } catch (error: ResizeRejected) {
                    ensureActive()
                    completeResize(null, rejected = true, unchanged = error.unchanged)
                    return@launch
                }
                ensureActive()
                if (session() == null) return@launch
                val reply = if (requestedRevision == revision) observeTopology(response) else null
                flow.advance(reply)
                if (flow.present && reply?.generation != null && reply.firstFrame != null)
                    armResize(reply.generation, reply.firstFrame, width, height, fps)
                if (nextFormat != null && formatFailed()) {
                    completeResize(null)
                    return@launch
                }
                if (!flow.busy) {
                    completeResize(reply?.takeIf {
                        !flow.failed && it.failedId != display.id && when {
                            nextFormat != null -> it.videoFormat == nextFormat.target.bit && it.videoFps == fps &&
                                (it.videoChroma == null || it.videoChroma == chroma)
                            chroma != null -> it.videoChroma == chroma && it.videoFps == fps
                            else -> true
                        }
                    })
                    return@launch
                }
                next = list
                delay(flow.delayMs)
            }
        }
    }

    private fun finishFormat(active: ActiveStreamSession, transaction: Change, applied: DisplayInventory?) {
        val actual = if (applied != null) transaction.target else VideoFormat.of(transaction.original.videoFormat)!!
        val failed = applied == null || transaction.restoring
        if (failed) notice(when {
            applied == null && transaction.restoring -> "画质恢复未确认"
            transaction.decoderFailed && transaction.wantedChroma == 444 ->
                "手机未能显示 4:4:4，已恢复原画质"
            else -> "画质切换失败，保留原设置"
        })
        inventory = applied
        publish(active.copy(switchingDisplay = false, pendingChroma = null, pendingHdr = null,
            videoChroma = actual.chroma, videoFormat = actual.bit,
            canConfigureHdr = applied?.let(::canChangeHdr) == true,
            canConfigureChroma = applied?.let(::canChange) == true,
            metrics = active.metrics.copy(codecLabel = actual.label, chromaLabel = actual.chroma.chromaText(),
                hdrActive = actual.hdr)))
        if (!failed) saveFormat(actual, transaction.hdrLast)
        observe("list", list)
        if (applied != null) onIdle()
    }

    private fun completeResize(reply: DisplayInventory?, rejected: Boolean = false,
                               unchanged: DisplayInventory? = null) {
        resizeDeadline?.cancel()
        resizeDeadline = null
        val active = session()
        val mode = active?.pendingResolution
        val chroma = active?.pendingChroma
        val decoderFailed = change != null && formatFailed()
        val presented = finishResize(reply != null && (mode != null || chroma != null))
        if (active == null || (mode == null && chroma == null)) return
        val applied = reply.takeIf { presented }
        val transaction = change?.let { pending ->
            TraceLog.event("display", "format_result", "target" to pending.target.bit,
                "restoring" to pending.restoring, "rejected" to rejected,
                "hostFormat" to (reply ?: unchanged)?.videoFormat, "presented" to presented,
                "decoderFailed" to decoderFailed)
            if (decoderFailed && !pending.restoring) pending.copy(decoderFailed = true) else pending
        }
        change = null
        if (transaction != null) {
            // A transport error is ambiguous. Never probe another format until
            // the rollback's own IDR, local presentation and host receipt agree.
            val proof = if (transaction.restoring) applied else unchanged
            if (proof != null && tryAnother(active, transaction, proof)) return
            if (applied == null && !transaction.restoring) {
                rejectedFormat = transaction.target.bit
                val old = transaction.original
                if (!rejected && !active.watchOnly && active.activeDisplayId == old.activeId) {
                    val prior = requireNotNull(VideoFormat.of(old.videoFormat))
                    configure(active, old, old.videoWidth, old.videoHeight, null, prior.chroma,
                        transaction.copy(target = prior, restoring = true))
                    return
                }
            }
            if (applied != null && !transaction.restoring) rejectedFormat = 0
            finishFormat(active, transaction, applied)
            return
        }
        if (chroma != null) rejectedChroma = chroma.takeIf { applied == null }
        inventory = applied
        publish(active.copy(
            pendingResolution = null, pendingChroma = null, switchingDisplay = false,
            videoChroma = applied?.videoChroma ?: active.videoChroma,
            canConfigureChroma = applied?.let(::canChange) == true,
            canResize = applied?.canResize == true, canSetFps = applied?.canSetFps == true,
            metrics = applied?.let { active.metrics.copy(width = it.videoWidth, height = it.videoHeight,
                fps = it.videoFps, chromaLabel = it.videoChroma?.chromaText() ?: active.metrics.chromaLabel) } ?: active.metrics,
        ))
        when {
            applied == null -> notice(if (chroma != null) "色度采样切换失败" else "分辨率调整失败")
            chroma != null -> saveChroma(chroma)
            mode != null -> saveResolution(mode)
        }
        observe("list", list)
        // A failed configure invalidates inventory. Revalidate queued work on the first list.
        if (applied != null) onIdle()
    }

    fun request(source: ActiveStreamSession, operation: String, id: String? = null, fps: Int? = null) {
        val active = session() ?: return
        if (source.streamEpoch != epoch || active.watchOnly || active.changingAdaptive || active.switchingDisplay ||
            (active.pendingFps != null && operation != "select")) return
        val snapshot = inventory ?: return
        if (source.activeDisplayId != active.activeDisplayId) return
        val row = snapshot.displays.firstOrNull { it.id == id }
        var target = id
        var retiring: String? = null
        when (operation) {
            "cadence" -> {
                if (fps == null || fps !in StreamPreferences.fpsOptions || !active.canSetFps || snapshot.videoFps == fps) return
                target = snapshot.activeId
            }
            "select" -> if (row?.selectable != true || id == active.activeDisplayId) return
            "create" -> if (!active.canCreateDisplay) return
            "remove" -> {
                if (row?.isVirtual != true) return
                if (id == active.activeDisplayId) {
                    target = snapshot.displays.firstOrNull { !it.isVirtual && it.selectable }?.id ?: return
                    retiring = id
                } else if (!row.removable) return
            }
            else -> return
        }
        val command = if (retiring != null) "select" else operation
        val query = DisplayQuery.build(command, target, snapshot, fps ?: 0) ?: return
        if (operation == "cadence") resent = false
        val intent = when (operation) {
            "select" -> active.pendingFps
            "cadence" -> fps
            else -> null
        }
        job?.cancel()
        publish(active.copy(switchingDisplay = operation != "cadence", pendingFps = intent))
        observe(command, query, target, retiring, intent)
    }

    // Cancelling the client poll does not cancel an encoder operation already accepted by the host.
    // Wait only for release of the old output, never for the requested fps to take effect.
    private suspend fun selectableAfterCadence(target: String, fps: Int): Boolean {
        val previous = inventory?.activeId ?: return false
        val cadence = DisplayInventory.Flow("cadence", previous, null, fps)
        while (session() != null) {
            val requestedRevision = revision
            val reply = post(list)
            currentCoroutineContext().ensureActive()
            if (session() == null || requestedRevision != revision || reply?.activeId != previous) return false
            if (reply.pendingId == null)
                return reply.available && reply.displays.any { it.id == target && it.selectable }
            if (reply.pendingId != previous) return false
            cadence.advance(reply)
            if (!cadence.busy) return false
            delay(cadence.delayMs)
        }
        return false
    }

    private fun observe(
        operation: String, first: DisplayQuery, target: String? = null,
        retiring: String? = null, intent: Int? = null, initial: Boolean = false,
    ) {
        job = scope.launch {
            var flow = DisplayInventory.Flow(operation, target, retiring, intent ?: 0)
            var next = first
            if (initial) delay(800)
            if (flow.selecting && target != null && intent != null && !selectableAfterCadence(target, intent)) {
                val active = session() ?: return@launch
                publish(active.copy(switchingDisplay = false, pendingFps = null))
                notice("显示器操作失败")
                flow = DisplayInventory.Flow("list", null, null)
                next = list
            }
            while (session() != null) {
                ensureActive()
                val requestedRevision = revision
                val response = post(next)
                // Blocking TLS can finish after another operation has taken over.
                ensureActive()
                val active = session() ?: return@launch
                if (requestedRevision != revision) {
                    // Never replay a mutation or publish a pre-transition list.
                    next = list
                    continue
                }
                val reply = observeTopology(response)
                val wasCadence = flow.cadence
                val wasSelection = flow.selecting
                flow.advance(reply)
                // A late same-output frame belongs to a resize, never to the monitor barrier.
                if (flow.present && reply?.generation != null && reply.firstFrame != null && reply.pendingId != reply.activeId)
                    present(reply.generation, reply.firstFrame)
                next = flow.removeId?.let { checkNotNull(DisplayQuery.build("remove", it)) } ?: list
                var confirmed: Int? = null
                var wait = flow.delayMs
                if (!flow.failed && !flow.busy && intent != null && active.pendingFps == intent) {
                    if (wasCadence) confirmed = intent
                    if (wasSelection && retiring == null && reply != null) {
                        val decision = AuroraNative.cadenceFollowup(intent, reply.videoFps, reply.canSetFps)
                        if (decision == 1) confirmed = intent
                        val retry = if (decision == 2 && !resent)
                            DisplayQuery.build("cadence", reply.activeId, reply, intent) else null
                        if (retry != null) {
                            resent = true
                            next = retry
                            flow = DisplayInventory.Flow("cadence", reply.activeId, null, intent)
                            wait = 0
                        }
                    }
                }
                // Keep selectable rows during a cadence wait, even if a poll was lost.
                inventory = if (flow.cadence && reply?.available != true) inventory else reply
                val snapshot = inventory
                val available = snapshot?.available == true
                val actual = snapshot?.videoFormat?.let(VideoFormat::of)?.takeIf {
                    available && rendered() && it.bit != rejectedFormat && hasPresentedFormat(it.bit)
                }
                val sampling = (actual?.chroma ?: snapshot?.videoChroma)?.takeIf {
                    available && it != rejectedChroma && (snapshot.videoFormat == 0 || actual != null)
                }
                if (sampling != null) rejectedChroma = null
                val supported = snapshot?.let(::canChange) == true && !active.watchOnly
                val waiting = flow.cadence && flow.busy && !available
                publish(active.copy(
                    videoFormat = actual?.bit ?: active.videoFormat,
                    videoChroma = sampling ?: active.videoChroma,
                    canConfigureHdr = if (waiting) active.canConfigureHdr else !active.watchOnly &&
                        actual != null && canChangeHdr(snapshot),
                    canConfigureChroma = if (waiting) active.canConfigureChroma else supported,
                    activeDisplay = snapshot?.active?.takeIf { available } ?: active.activeDisplay,
                    activeDisplayId = if (snapshot != null && snapshot.activeId == null) null
                        else if (available) snapshot.activeId else active.activeDisplayId,
                    sessionDisplays = snapshot?.displays ?: active.sessionDisplays,
                    canCreateDisplay = available && snapshot.canCreate,
                    canResize = if (waiting) active.canResize else snapshot?.canResize == true,
                    canSetFps = if (waiting) active.canSetFps else available && snapshot.canSetFps,
                    pendingFps = intent.takeIf { flow.cadence || flow.selecting },
                    switchingDisplay = flow.busy && !flow.cadence,
                    metrics = active.metrics.copy(fps = confirmed ?: active.metrics.fps,
                        codecLabel = actual?.label ?: active.metrics.codecLabel,
                        hdrActive = actual?.hdr ?: active.metrics.hdrActive,
                        chromaLabel = sampling?.chromaText() ?: active.metrics.chromaLabel),
                ))
                if (confirmed != null) confirm(confirmed)
                // Apply once after negotiation. Never replay a rejected mutation.
                if (active.choices.chroma != null || active.choices.hdr != null) initialChroma = null
                val preferred = initialChroma
                if (!flow.busy) onIdle()
                if (preferred != null && active.choices.empty && !active.watchOnly && !active.changingAdaptive &&
                    !flow.busy && sampling != null && active.pendingBitrateKbps == null && rendered()) {
                    if (preferred == sampling) initialChroma = null
                    else if (supported) {
                        initialChroma = null
                        session()?.let {
                            if (actual == null || snapshot.videoFormats == 0) chroma(it, preferred)
                            else quality(it, active.hostProfile.hdrEnabled, preferred, initialHdrLast)
                        }
                        if (resizeDeadline != null) return@launch
                    }
                }
                if (flow.failed) notice(if (wasCadence) "帧率调整失败" else "显示器操作失败")
                if (refreshUntil != 0L && System.nanoTime() < refreshUntil)
                    wait = minOf(wait, timing[1].toLong())
                delay(wait)
            }
        }
    }
}
