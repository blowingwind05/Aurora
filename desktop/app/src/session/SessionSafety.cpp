// SPDX-License-Identifier: GPL-3.0-only
#include "SessionSupervisor.h"
#include "StreamProcess.h"

#include <utility>

namespace Aurora::Session {
namespace {

namespace Control = Stream::Control;
using Action = Stream::SessionSafetyAction;

Action safetySettingAction(QLatin1String key, bool enabled)
{
    if (key == QLatin1String("lock-on-end")) return enabled ? Action::LockOn : Action::LockOff;
    if (key == QLatin1String("mute")) return enabled ? Action::MuteOn : Action::MuteOff;
    return enabled ? Action::RestoreOn : Action::RestoreOff;
}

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
            {QStringLiteral("busy"), phase_ == Phase::Streaming && !safetyRequest_.isNull()},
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
    if (!safetyUnsupported_ && startSessionSafety(Action::Status)) {
        safetyMessage_.clear();
        emit sessionSafetyChanged();
    } else if (!safetyUnsupported_ && !safetyState_ && safetyRequest_.isNull() &&
               !safetyRefresh_.isActive() && canUseActiveSafetyControls()) {
        safetyRefresh_.start(safetyReadBackoff_.nextDelayMs());
    }
}

void SessionSupervisor::retryUnconfirmedSessionSafety()
{
    if (!canUseActiveSafetyControls() || (safetyState_ && safetyToRestore_.isEmpty()) ||
        safetyUnsupported_ || !safetyRequest_.isNull())
        return;
    if (startSessionSafety(Action::Status))
        emit sessionSafetyChanged();
    else
        safetyRefresh_.start(safetyReadBackoff_.nextDelayMs());
}

void SessionSupervisor::requestSessionSafety(const QString &option, bool enabled)
{
    if (safetyUnsupported_)
        return;

    for (const auto &setting : StreamSession::SafetyOptions) {
        const auto key = QLatin1String(setting.name);
        if (option != key)
            continue;
        if (safetyState_ && (!((*safetyState_).*setting.capability) || (*safetyState_).*setting.confirmedValue == enabled))
            return;
        if (startSessionSafety(safetySettingAction(key, enabled))) {
            safetyToRestore_.remove(option);
            safetyToRemember_.insert(option, enabled);
            safetyReadBackoff_.reset();
            safetyMessage_.clear();
            emit sessionSafetyChanged();
        }
        return;
    }
}

bool SessionSupervisor::restoreSessionSafety()
{
    if (!safetyState_ || safetyToRestore_.isEmpty())
        return false;
    if (!safetyRestoreWait_.isValid())
        safetyRestoreWait_.start();

    for (const auto &setting : StreamSession::SafetyOptions) {
        const auto key = QString::fromLatin1(setting.name);
        const auto saved = safetyToRestore_.value(key);
        if (!saved.isString())
            continue;
        const bool enabled = saved.toString() == QLatin1String("on");
        if ((*safetyState_).*setting.confirmedValue == enabled) {
            safetyToRestore_.remove(key);
        } else if ((*safetyState_).*setting.capability) {
            if (startSessionSafety(safetySettingAction(QLatin1String(setting.name), enabled))) {
                safetyToRestore_.remove(key);
                return true;
            }
        }
    }
    if (safetyRestoreWait_.hasExpired(5000))
        safetyToRestore_ = {};
    return false;
}

bool SessionSupervisor::startSessionSafety(Action action)
{
    if (!safetyControl_ || !startSafetyCommand(*safetyControl_, safetyRequest_, action))
        return false;
    safetyRefresh_.stop();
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
        safetyReadBackoff_.reset();
        safetyMessage_.clear();
        for (const auto &setting : StreamSession::SafetyOptions) {
            const auto key = QString::fromLatin1(setting.name);
            const auto requested = safetyToRemember_.find(key);
            if (requested == safetyToRemember_.end())
                continue;
            if ((*safetyState_).*setting.confirmedValue == requested.value()) {
                const auto value = requested.value() ? QStringLiteral("on") : QStringLiteral("off");
                safetyToRemember_.erase(requested);
                emit preferenceChangeRequested(key, value);
            } else if (safetyAction_ == Action::Status) {
                safetyToRemember_.erase(requested);
            }
        }
    } else if (result.status == Status::CapabilityUnavailable) {
        if (safetyAction_ == Action::Status) {
            safetyUnsupported_ = true;
            safetyState_.reset();
            safetyReadBackoff_.reset();
            safetyMessage_ = tr("当前会话不支持结束保护和远端音频控制。");
        } else {
            safetyMessage_ = tr("被控端不支持这项设置。");
        }
    } else {
        safetyState_.reset();
        if (result.status == Status::SafetyRejected || result.status == Status::SafetyFailed)
            safetyMessage_ = tr("被控端未能应用会话安全设置。");
        else if (safetyMessage_.isEmpty())
            safetyMessage_ = tr("会话安全状态暂未确认，正在重试。");
    }
    // Reconcile uncertain commands with status only. Never replay a setting change.
    if (!restoreSessionSafety() && !safetyUnsupported_ && (!safetyState_ || !safetyToRestore_.isEmpty()))
        safetyRefresh_.start(safetyReadBackoff_.nextDelayMs());
    emit sessionSafetyChanged();
}

void SessionSupervisor::revokeSessionSafety()
{
    safetyRefresh_.stop();
    safetyReadBackoff_.reset();
    safetyState_.reset();
    safetyToRemember_.clear();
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
        if (written)
            emit preferenceChangeRequested(QStringLiteral("capture-audio-gain"), QString::number(*written));
        if (!written && std::exchange(audioGainPreferencePending_, false) && !queuedAudioGain_) {
            const auto gain = view_.sessionPreferences.value(QStringLiteral("capture-audio-gain")).toString().toInt();
            if (gain != *confirmedAudioGain_)
                queuedAudioGain_ = gain;
        }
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
