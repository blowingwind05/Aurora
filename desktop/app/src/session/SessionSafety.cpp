// SPDX-License-Identifier: GPL-3.0-only
#include "SessionSupervisor.h"
#include "MoonlightProcess.h"

#include <utility>

namespace Aurora::Session {
namespace {

namespace Control = Stream::Control;
using Action = Stream::SessionSafetyAction;

constexpr int safetyRefreshLimit = 3;
constexpr int safetyRefreshDelayMs = 250;

} // namespace

QVariantMap SessionSupervisor::sessionSafety() const
{
    const auto state = phase_ == Phase::Streaming ? safetyState_.value_or(Control::SessionSafetyState{})
                                                 : Control::SessionSafetyState{};
    return {{QStringLiteral("lockOnEnd"), state.lockOnEnd},
            {QStringLiteral("muted"), state.muted},
            {QStringLiteral("restoreAudio"), state.restoreAudio},
            {QStringLiteral("lockAvailable"), state.lockAvailable},
            {QStringLiteral("muteAvailable"), state.muteAvailable},
            {QStringLiteral("keepMutedAvailable"), state.keepMutedAvailable},
            {QStringLiteral("confirmed"), phase_ == Phase::Streaming && safetyState_.has_value()},
            {QStringLiteral("commandAvailable"), canUseActiveSafetyControls() && !safetyUnsupported_},
            {QStringLiteral("busy"), phase_ == Phase::Streaming && (!safetyRequest_.isNull() || safetyRefresh_.isActive())},
            {QStringLiteral("message"), safetyMessage_}};
}

bool SessionSupervisor::canUseSafetyControls() const
{
    return safetyControl_ && !safetySessionId_.isEmpty() && resolved_.certificateSha256.size() == 32 &&
        canUseSessionControls();
}

bool SessionSupervisor::canUseActiveSafetyControls() const
{
    return canUseSafetyControls() && phase_ == Phase::Streaming && surface_.videoReady() &&
        worker_ && worker_->state() == QProcess::Running;
}

void SessionSupervisor::refreshSessionSafety()
{
    refreshAudioGain();
    if (safetyRefresh_.isActive())
        return;
    if (startSessionSafety(Action::Status)) {
        safetyRefreshesRemaining_ = 0;
        safetyMessage_.clear();
        emit sessionSafetyChanged();
    }
}

void SessionSupervisor::requestSessionSafety(const QString &option, bool enabled)
{
    if (safetyUnsupported_ || safetyRefresh_.isActive())
        return;

    const bool unknown = !safetyState_;
    const auto state = safetyState_.value_or(Control::SessionSafetyState{});
    Action action;
    if (option == QLatin1String("lock-on-end") && (unknown || (state.lockAvailable && state.lockOnEnd != enabled)))
        action = enabled ? Action::LockOn : Action::LockOff;
    else if (option == QLatin1String("mute") && (unknown || (state.muteAvailable && state.muted != enabled)))
        action = enabled ? Action::MuteOn : Action::MuteOff;
    else if (option == QLatin1String("restore-audio") && (unknown || (state.keepMutedAvailable && state.restoreAudio != enabled)))
        action = enabled ? Action::RestoreOn : Action::RestoreOff;
    else
        return;

    if (startSessionSafety(action)) {
        safetyRefreshesRemaining_ = safetyRefreshLimit;
        safetyMessage_.clear();
        emit sessionSafetyChanged();
    }
}

bool SessionSupervisor::startSessionSafety(Action action)
{
    if (!safetyControl_ || !startSafetyCommand(*safetyControl_, safetyRequest_, action))
        return false;
    safetyAction_ = action;
    return true;
}

bool SessionSupervisor::startSafetyCommand(Control::Adapter &adapter, QUuid &request, Action action,
                                           std::optional<int> gain)
{
    const bool finishing = action == Action::Finish;
    if (!request.isNull() || !canUseSafetyControls() ||
        (finishing ? phase_ != Phase::Stopping || !pendingFinish_ : !canUseActiveSafetyControls())) {
        return false;
    }

    const auto token = QUuid::createUuid();
    const auto attempt = attempt_;
    Control::Authorization grant{token, Control::Operation::SessionSafety, executable_, controlRoute_->selected,
        controlRoute_->revalidated, controlRoute_->checkedRelay, lease_, [this, attempt, finishing, &request](const QUuid &current) {
            return attempt_ == attempt && request == current && canUseSafetyControls() &&
                (finishing ? phase_ == Phase::Stopping && pendingFinish_.has_value() : canUseActiveSafetyControls());
        }, {}, resolved_.certificateSha256, {}, {}, safetySessionId_, action, gain};
    if (!adapter.start(std::move(grant)))
        return false;

    request = token;
    return true;
}

void SessionSupervisor::sessionSafetyFinished(const QUuid &token, const Control::Result &result)
{
    if (token != safetyRequest_)
        return;
    safetyRequest_ = {};
    if (pendingFinish_) {
        completeFinish();
        return;
    }
    if (!canUseActiveSafetyControls())
        return;

    using Control::Status;
    if (result.safety) {
        safetyState_ = result.safety;
        safetyUnsupported_ = false;
        safetyRefreshesRemaining_ = 0;
    } else if (result.status == Status::CapabilityUnavailable) {
        if (safetyAction_ == Action::Status) {
            safetyUnsupported_ = true;
            safetyState_.reset();
            safetyMessage_ = tr("当前会话不支持结束保护和远端音频控制。");
        } else {
            safetyMessage_ = tr("被控端不支持这项设置。");
        }
        safetyRefreshesRemaining_ = 0;
    } else {
        if (result.status == Status::SafetyRejected || result.status == Status::SafetyFailed)
            safetyMessage_ = tr("被控端未能应用会话安全设置。");

        // Reconcile uncertain commands with status only. Never resend a mutation automatically.
        const bool retry = result.status == Status::SafetyPending || result.status == Status::SafetyUnavailable ||
            result.status == Status::SafetyRejected || result.status == Status::SafetyFailed ||
            result.status == Status::TimedOut || result.status == Status::Unconfirmed;
        if (retry && safetyRefreshesRemaining_ > 0) {
            // Only a host that explicitly reports pending needs repeated polls.
            safetyRefreshesRemaining_ = result.status == Status::SafetyPending ? safetyRefreshesRemaining_ - 1 : 0;
            safetyRefresh_.start(safetyRefreshDelayMs);
        } else {
            safetyState_.reset();
            safetyRefreshesRemaining_ = 0;
            if (safetyMessage_.isEmpty())
                safetyMessage_ = tr("会话安全状态暂未确认，可直接选择设置。");
        }
    }
    emit sessionSafetyChanged();
}

void SessionSupervisor::revokeSessionSafety()
{
    safetyRefresh_.stop();
    safetyRefreshesRemaining_ = 0;
    safetyState_.reset();
    safetyUnsupported_ = false;
    safetyMessage_.clear();
    if (!safetyRequest_.isNull())
        safetyControl_->cancel(safetyRequest_);
}

QVariantMap SessionSupervisor::audioGain() const
{
    if (phase_ != Phase::Streaming)
        return {};
    const bool writable = confirmedAudioGain_.has_value() && canUseActiveSafetyControls() &&
        (audioGainRequest_.isNull() || writingAudioGain_.has_value());
    return {{QStringLiteral("available"), confirmedAudioGain_.has_value()},
            {QStringLiteral("writable"), writable},
            {QStringLiteral("value"), queuedAudioGain_.value_or(writingAudioGain_.value_or(confirmedAudioGain_.value_or(0)))},
            {QStringLiteral("message"), audioGainMessage_}};
}

void SessionSupervisor::refreshAudioGain()
{
    if (!audioGainProbed_ && startAudioGain())
        audioGainProbed_ = true;
}

bool SessionSupervisor::startAudioGain(std::optional<int> gain)
{
    if (!audioGainControl_ ||
        !startSafetyCommand(*audioGainControl_, audioGainRequest_, gain ? Action::GainSet : Action::GainStatus, gain)) {
        return false;
    }
    writingAudioGain_ = gain;
    return true;
}

void SessionSupervisor::requestAudioGain(int gain)
{
    if (gain < 0 || gain > 100 || !confirmedAudioGain_ || !canUseActiveSafetyControls() ||
        (!audioGainRequest_.isNull() && !writingAudioGain_)) {
        return;
    }
    audioGainMessage_.clear();
    queuedAudioGain_ = gain;
    sendQueuedAudioGain();
    emit audioGainChanged();
}

void SessionSupervisor::sendQueuedAudioGain()
{
    if (!audioGainRequest_.isNull() || !queuedAudioGain_)
        return;

    const auto gain = std::exchange(queuedAudioGain_, std::nullopt);
    if (gain != confirmedAudioGain_ && !startAudioGain(gain))
        audioGainMessage_ = tr("暂时无法调整采集音量。");
}

void SessionSupervisor::audioGainFinished(const QUuid &token, const Control::Result &result)
{
    if (token != audioGainRequest_)
        return;
    audioGainRequest_ = {};
    const auto written = std::exchange(writingAudioGain_, std::nullopt);
    if (pendingFinish_) {
        completeFinish();
        return;
    }
    if (!canUseActiveSafetyControls())
        return;
    // A playback restart can become ready before its previous control process is reaped.
    if (!audioGainProbed_) {
        refreshAudioGain();
        return;
    }

    if (result.audioGain && (!written || written == result.audioGain)) {
        confirmedAudioGain_ = result.audioGain;
        audioGainMessage_.clear();
        sendQueuedAudioGain();
    } else if (written) {
        audioGainMessage_ = tr("被控端未确认采集音量调整。");
        // A lost reply may follow a successful write. Read back before sending any queued value.
        if (result.status == Control::Status::CapabilityUnavailable || !startAudioGain()) {
            confirmedAudioGain_.reset();
            queuedAudioGain_.reset();
        }
    } else {
        confirmedAudioGain_.reset();
        queuedAudioGain_.reset();
    }
    emit audioGainChanged();
}

void SessionSupervisor::revokeAudioGain()
{
    audioGainProbed_ = false;
    confirmedAudioGain_.reset();
    writingAudioGain_.reset();
    queuedAudioGain_.reset();
    audioGainMessage_.clear();
    if (!audioGainRequest_.isNull())
        audioGainControl_->cancel(audioGainRequest_);
}

} // namespace Aurora::Session
