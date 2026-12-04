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
    QVariantMap requested;
    for (const auto &setting : StreamSession::SafetyOptions) {
        const auto change = safetyChanges_.constFind(QString::fromLatin1(setting.name));
        if (change != safetyChanges_.cend())
            requested.insert(QLatin1String(setting.value), change->enabled);
    }
    return {{QStringLiteral("lockOnEnd"), state.lockOnEnd},
            {QStringLiteral("muted"), state.muted},
            {QStringLiteral("restoreAudio"), state.restoreAudio},
            {QStringLiteral("lockAvailable"), state.lockAvailable},
            {QStringLiteral("muteAvailable"), state.muteAvailable},
            {QStringLiteral("keepMutedAvailable"), state.keepMutedAvailable},
            {QStringLiteral("confirmed"), phase_ == Phase::Streaming && safetyConfirmed_},
            {QStringLiteral("capabilitiesKnown"), safetyState_ && !state.starting},
            {QStringLiteral("starting"), phase_ == Phase::Streaming && state.starting},
            {QStringLiteral("requested"), requested},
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
    return canReadSafetyControls() && phase_ == Phase::Streaming && surface_.videoReady();
}

bool SessionSupervisor::canReadSafetyControls() const
{
    return canUseSafetyControls() && (phase_ == Phase::Connecting || phase_ == Phase::Streaming) &&
        worker_ && worker_->state() == QProcess::Running;
}

void SessionSupervisor::refreshSessionSafety()
{
    refreshAudioGain();
    if (!safetyUnsupported_ && (sendPendingSafetyChange() || startSessionSafety(Action::Status))) {
        emit sessionSafetyChanged();
    } else if (!safetyUnsupported_ && !safetyConfirmed_ && safetyRequest_.isNull() &&
               !safetyRefresh_.isActive() && canReadSafetyControls()) {
        safetyRefresh_.start(safetyReadBackoff_.nextDelayMs());
    }
}

void SessionSupervisor::retryUnconfirmedSessionSafety()
{
    if (!canReadSafetyControls() || safetyUnsupported_ || !safetyRequest_.isNull())
        return;
    const bool sent = sendPendingSafetyChange() || (!safetyConfirmed_ && startSessionSafety(Action::Status));
    if (!sent && (!safetyConfirmed_ || (canUseActiveSafetyControls() && !safetyChanges_.isEmpty())))
        safetyRefresh_.start(safetyReadBackoff_.nextDelayMs());
    emit sessionSafetyChanged();
}

void SessionSupervisor::requestSessionSafety(const QString &option, bool enabled)
{
    if (safetyUnsupported_ || !canUseActiveSafetyControls() || safetyChanges_.contains(option))
        return;

    for (const auto &setting : StreamSession::SafetyOptions) {
        if (option != QLatin1String(setting.name))
            continue;
        if (safetyState_ && !safetyState_->starting &&
            (!((*safetyState_).*setting.capability) || (*safetyState_).*setting.confirmedValue == enabled))
            return;
        safetyChanges_.insert(option, {enabled, true});
        safetyMessage_.clear();
        if (!safetyRefresh_.isActive())
            retryUnconfirmedSessionSafety();
        emit sessionSafetyChanged();
        return;
    }
}

bool SessionSupervisor::sendPendingSafetyChange()
{
    if (!safetyConfirmed_ || !canUseActiveSafetyControls() || !safetyRequest_.isNull())
        return false;

    for (const auto &setting : StreamSession::SafetyOptions) {
        const auto key = QString::fromLatin1(setting.name);
        auto change = safetyChanges_.find(key);
        if (change == safetyChanges_.end())
            continue;
        if (change->expired()) {
            if (change->userInitiated)
                safetyMessage_ = tr("被控端未能应用这项安全设置。");
            safetyChanges_.erase(change);
            continue;
        }
        if (startSessionSafety(safetySettingAction(QLatin1String(setting.name), change->enabled))) {
            ++change->attempts;
            return true;
        }
    }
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
    const bool reading = action == Action::Status || action == Action::GainStatus;
    const auto allowed = [this, finishing, reading] {
        if (finishing)
            return canUseSafetyControls() && phase_ == Phase::Stopping && pendingFinish_.has_value();
        return reading ? canReadSafetyControls() : canUseActiveSafetyControls();
    };
    if (!request.isNull() || !allowed()) {
        return false;
    }

    const auto token = QUuid::createUuid();
    const auto attempt = attempt_;
    Control::Authorization grant{token, Control::Operation::SessionSafety, executable_, controlRoute_->selected,
        controlRoute_->revalidated, controlRoute_->checkedRelay, lease_, [this, attempt, allowed, &request](const QUuid &current) {
            return attempt_ == attempt && request == current && allowed();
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
    if (!canReadSafetyControls())
        return;

    using Control::Status;
    const bool reading = safetyAction_ == Action::Status;
    const bool unsupported = result.status == Status::CapabilityUnavailable;
    // A missing reply may follow a successful write. Recheck before sending it again.
    safetyConfirmed_ = result.safety && !result.safety->starting;
    if (safetyConfirmed_)
        safetyReadBackoff_.reset();
    if (result.safety && (!result.safety->starting || !safetyState_))
        safetyState_ = result.safety;
    if (reading && unsupported) {
        safetyUnsupported_ = true;
        safetyState_.reset();
    }
    for (const auto &setting : StreamSession::SafetyOptions) {
        const auto key = QString::fromLatin1(setting.name);
        auto change = safetyChanges_.find(key);
        if (change == safetyChanges_.end())
            continue;
        const bool applied = safetyConfirmed_ && (*safetyState_).*setting.confirmedValue == change->enabled;
        const bool rejected = !reading && safetyAction_ == safetySettingAction(QLatin1String(setting.name), change->enabled) &&
            (unsupported || result.status == Status::SafetyRejected);
        const bool failed = safetyUnsupported_ || rejected || change->expired() || (safetyConfirmed_ &&
            (!((*safetyState_).*setting.capability) || change->attempts >= StreamSession::SafetyChange::MaxAttempts));
        if (applied && change->userInitiated)
            emit preferenceChangeRequested(key, change->enabled ? QStringLiteral("on") : QStringLiteral("off"));
        else if (failed && change->userInitiated)
            safetyMessage_ = tr("被控端未能应用这项安全设置。");
        if (applied || failed)
            safetyChanges_.erase(change);
    }
    if (canUseActiveSafetyControls()) {
        refreshAudioGain();
        restoreAudioGain();
    }
    if (!safetyUnsupported_ && (!safetyConfirmed_ || (canUseActiveSafetyControls() && !safetyChanges_.isEmpty())))
        safetyRefresh_.start(safetyReadBackoff_.nextDelayMs());
    else
        safetyReadBackoff_.reset();
    emit sessionSafetyChanged();
    emit audioGainChanged();
}

void SessionSupervisor::revokeSessionSafety()
{
    safetyRefresh_.stop();
    safetyReadBackoff_.reset();
    safetyState_.reset();
    safetyConfirmed_ = false;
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
        safetyState_ && !safetyState_->starting &&
        (audioGainRequest_.isNull() || writingAudioGain_.has_value());
    return {{QStringLiteral("available"), confirmedAudioGain_.has_value()},
            {QStringLiteral("writable"), writable},
            {QStringLiteral("value"), queuedAudioGain_.value_or(writingAudioGain_.value_or(confirmedAudioGain_.value_or(0)))},
            {QStringLiteral("message"), audioGainMessage_}};
}

void SessionSupervisor::refreshAudioGain()
{
    if (!audioGainProbed_ && startAudioGain()) {
        audioGainRefresh_.stop();
        audioGainProbed_ = true;
    }
}

void SessionSupervisor::restoreAudioGain()
{
    if (!audioGainPreferencePending_ || !confirmedAudioGain_ || !safetyState_ || safetyState_->starting ||
        !canUseActiveSafetyControls())
        return;
    audioGainPreferencePending_ = false;
    if (queuedAudioGain_)
        return;
    const auto gain = view_.sessionPreferences.value(QStringLiteral("capture-audio-gain")).toString().toInt();
    if (gain != *confirmedAudioGain_) {
        queuedAudioGain_ = gain;
        sendQueuedAudioGain();
    }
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
    if (gain < 0 || gain > 100 || !confirmedAudioGain_ || !safetyState_ || safetyState_->starting || !canUseActiveSafetyControls() ||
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
    if (!canReadSafetyControls())
        return;
    // A playback restart can become ready before its previous control process is reaped.
    if (!audioGainProbed_) {
        refreshAudioGain();
        return;
    }

    if (result.audioGain && (!written || written == result.audioGain)) {
        audioGainReadBackoff_.reset();
        confirmedAudioGain_ = result.audioGain;
        audioGainMessage_.clear();
        if (written)
            emit preferenceChangeRequested(QStringLiteral("capture-audio-gain"), QString::number(*written));
        if (!written)
            restoreAudioGain();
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
        if (result.status != Control::Status::CapabilityUnavailable) {
            audioGainProbed_ = false;
            audioGainRefresh_.start(audioGainReadBackoff_.nextDelayMs());
        }
        queuedAudioGain_.reset();
    }
    emit audioGainChanged();
}

void SessionSupervisor::revokeAudioGain()
{
    audioGainRefresh_.stop();
    audioGainReadBackoff_.reset();
    audioGainProbed_ = false;
    confirmedAudioGain_.reset();
    writingAudioGain_.reset();
    queuedAudioGain_.reset();
    audioGainMessage_.clear();
    if (!audioGainRequest_.isNull())
        audioGainControl_->cancel(audioGainRequest_);
}

} // namespace Aurora::Session
