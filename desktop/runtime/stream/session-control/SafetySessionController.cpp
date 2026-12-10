// SPDX-License-Identifier: GPL-3.0-only
#include "SafetySessionController.h"
#include "SessionControlText.h"

#include <QDebug>

#include <utility>

namespace Aurora::SessionControl {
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

SafetySessionController::SafetySessionController(SessionControlTransport &transport) : transport_(transport)
{
    safetyRefresh_.setSingleShot(true);
    connect(&safetyRefresh_, &QTimer::timeout, this, &SafetySessionController::retryUnconfirmedSessionSafety);
    audioGainRefresh_.setSingleShot(true);
    connect(&audioGainRefresh_, &QTimer::timeout, this, &SafetySessionController::refreshAudioGain);
    for (auto *timer : {&safetyMessageTimer_, &audioGainMessageTimer_}) {
        timer->setSingleShot(true);
        timer->setTimerType(Qt::PreciseTimer);
        timer->setInterval(4500);
    }
    connect(&safetyMessageTimer_, &QTimer::timeout, this, [this] {
        safetyMessage_.clear();
        emit changed();
    });
    connect(&audioGainMessageTimer_, &QTimer::timeout, this, [this] {
        audioGainMessage_.clear();
        emit audioGainChanged();
    });
}

void SafetySessionController::reportSafetyFailure(bool userInitiated)
{
    const auto message = SessionControlText::tr("被控端未能应用这项安全设置。");
    qWarning() << "Session safety control:" << message;
    if (userInitiated) {
        safetyMessage_ = message;
        safetyMessageTimer_.start();
    }
}

void SafetySessionController::reportAudioGainFailure(const QString &message)
{
    qWarning() << "Session safety control:" << message;
    audioGainMessage_ = message;
    audioGainMessageTimer_.start();
}

bool SafetySessionController::matches(Channel channel, const QUuid &token) const
{
    const auto &request = channel == Channel::AudioGain ? audioGainRequest_ : safetyRequest_;
    return !request.isNull() && request == token;
}

void SafetySessionController::initializePreferences(const QJsonObject &preferences)
{
    safetyChanges_.clear();
    for (const auto &setting : StreamSession::SafetyOptions) {
        const auto key = QString::fromLatin1(setting.name);
        const auto saved = preferences.value(key).toString();
        if (saved == QLatin1String("on") || saved == QLatin1String("off"))
            safetyChanges_.insert(key, {saved == QLatin1String("on"), false});
    }
    audioGainPreferencePending_ = preferences.contains(QStringLiteral("capture-audio-gain"));
}

QVariantMap SafetySessionController::state() const
{
    const bool streaming = transport_.context().streaming;
    const auto state = streaming ? safetyState_.value_or(Control::SessionSafetyState{}) : Control::SessionSafetyState{};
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
            {QStringLiteral("confirmed"), streaming && safetyConfirmed_},
            {QStringLiteral("capabilitiesKnown"), streaming && safetyState_ && !state.starting},
            {QStringLiteral("unsupported"), streaming && safetyUnsupported_},
            {QStringLiteral("starting"), streaming && state.starting},
            {QStringLiteral("requested"), requested},
            {QStringLiteral("commandAvailable"), canUseActiveSafetyControls() && !safetyUnsupported_},
            {QStringLiteral("busy"), streaming && !safetyRequest_.isNull()},
            {QStringLiteral("message"), safetyMessage_}};
}

bool SafetySessionController::canUseActiveSafetyControls() const
{
    const auto context = transport_.context();
    return context.safetyReadable && context.activePlayback;
}

bool SafetySessionController::finishSession()
{
    return startSessionSafety(Action::Finish);
}

void SafetySessionController::revoke()
{
    revokeSessionSafety();
    revokeAudioGain();
}

void SafetySessionController::refresh()
{
    refreshAudioGain();
    if (!safetyRefresh_.isActive())
        retryUnconfirmedSessionSafety();
}

void SafetySessionController::retryUnconfirmedSessionSafety()
{
    if (!transport_.context().safetyReadable || safetyUnsupported_ || !safetyRequest_.isNull())
        return;
    const bool sent = sendPendingSafetyChange() || (!safetyConfirmed_ && startSessionSafety(Action::Status));
    if (!sent && (!safetyConfirmed_ || (canUseActiveSafetyControls() && !safetyChanges_.isEmpty())))
        safetyRefresh_.start(safetyReadBackoff_.nextDelayMs());
    emit changed();
}

void SafetySessionController::requestSafety(const QString &option, bool enabled)
{
    if (safetyUnsupported_ || !canUseActiveSafetyControls() || safetyChanges_.contains(option))
        return;

    for (const auto &setting : StreamSession::SafetyOptions) {
        if (option != QLatin1String(setting.name))
            continue;
        if (!safetyState_ || safetyState_->starting || !((*safetyState_).*setting.capability) ||
            (*safetyState_).*setting.confirmedValue == enabled)
            return;
        safetyChanges_.insert(option, {enabled, true});
        safetyMessageTimer_.stop();
        safetyMessage_.clear();
        if (!safetyRefresh_.isActive())
            retryUnconfirmedSessionSafety();
        emit changed();
        return;
    }
}

bool SafetySessionController::sendPendingSafetyChange()
{
    if (!safetyConfirmed_ || !canUseActiveSafetyControls() || !safetyRequest_.isNull())
        return false;

    for (const auto &setting : StreamSession::SafetyOptions) {
        const auto key = QString::fromLatin1(setting.name);
        auto change = safetyChanges_.find(key);
        if (change == safetyChanges_.end())
            continue;
        if (change->expired()) {
            reportSafetyFailure(change->userInitiated);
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

bool SafetySessionController::startSessionSafety(Action action)
{
    if (!startSafetyCommand(Channel::Safety, safetyRequest_, action))
        return false;
    safetyRefresh_.stop();
    safetyAction_ = action;
    return true;
}

bool SafetySessionController::startSafetyCommand(Channel channel, QUuid &request, Action action,
                                                std::optional<int> gain)
{
    const auto context = transport_.context();
    const bool reading = action == Action::Status || action == Action::GainStatus;
    const bool allowed = action == Action::Finish ? context.safetyFinishAvailable
        : context.safetyReadable && (reading || context.activePlayback);
    if (!request.isNull() || !allowed)
        return false;

    const auto token = QUuid::createUuid();
    Request command{token, Control::Operation::SessionSafety};
    command.safetyAction = action;
    command.audioGain = gain;
    if (!transport_.startRequest(channel, command))
        return false;

    request = token;
    return true;
}

void SafetySessionController::completeSafety(const Control::Result &result)
{
    safetyRequest_ = {};
    const auto context = transport_.context();
    if (context.finishing || !context.safetyReadable)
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
    const bool missingStatus = reading && unsupported;
    if (missingStatus && unsupportedStatusSeen_) {
        safetyUnsupported_ = true;
        safetyState_.reset();
    }
    unsupportedStatusSeen_ = missingStatus;
    if (!result.safety && result.status != Status::SafetyPending)
        qWarning() << "Session safety state unconfirmed, result:" << static_cast<int>(result.status);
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
        else if (failed)
            reportSafetyFailure(change->userInitiated);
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
    emit changed();
    emit audioGainChanged();
}

void SafetySessionController::revokeSessionSafety()
{
    safetyRefresh_.stop();
    safetyReadBackoff_.reset();
    safetyState_.reset();
    safetyConfirmed_ = false;
    safetyUnsupported_ = false;
    unsupportedStatusSeen_ = false;
    safetyMessageTimer_.stop();
    safetyMessage_.clear();
    if (!safetyRequest_.isNull())
        transport_.cancelRequest(Channel::Safety, safetyRequest_);
}

QVariantMap SafetySessionController::audioGain() const
{
    if (!transport_.context().streaming)
        return {};
    const bool writable = confirmedAudioGain_.has_value() && canUseActiveSafetyControls() &&
        safetyState_ && !safetyState_->starting &&
        (audioGainRequest_.isNull() || writingAudioGain_.has_value());
    return {{QStringLiteral("available"), confirmedAudioGain_.has_value()},
            {QStringLiteral("writable"), writable},
            {QStringLiteral("pending"), verifyingAudioGain_.has_value() ||
                (!confirmedAudioGain_ && (!audioGainRequest_.isNull() || audioGainRefresh_.isActive()))},
            {QStringLiteral("confirmedValue"), confirmedAudioGain_ ? QVariant(*confirmedAudioGain_) : QVariant()},
            {QStringLiteral("value"), queuedAudioGain_.value_or(writingAudioGain_.value_or(confirmedAudioGain_.value_or(0)))},
            {QStringLiteral("message"), audioGainMessage_}};
}

void SafetySessionController::refreshAudioGain()
{
    if (!audioGainProbed_ && !audioGainRefresh_.isActive() && startAudioGain())
        audioGainProbed_ = true;
}

void SafetySessionController::restoreAudioGain()
{
    if (!audioGainPreferencePending_ || !confirmedAudioGain_ || !safetyState_ || safetyState_->starting ||
        !canUseActiveSafetyControls())
        return;
    audioGainPreferencePending_ = false;
    if (queuedAudioGain_)
        return;
    const auto gain = transport_.preferences().value(QStringLiteral("capture-audio-gain")).toString().toInt();
    if (gain != *confirmedAudioGain_) {
        queuedAudioGain_ = gain;
        sendQueuedAudioGain();
    }
}

bool SafetySessionController::startAudioGain(std::optional<int> gain)
{
    if (!startSafetyCommand(Channel::AudioGain, audioGainRequest_, gain ? Action::GainSet : Action::GainStatus, gain)) {
        return false;
    }
    writingAudioGain_ = gain;
    return true;
}

void SafetySessionController::requestAudioGain(int gain)
{
    if (gain < 0 || gain > 100 || !confirmedAudioGain_ || !safetyState_ || safetyState_->starting || !canUseActiveSafetyControls() ||
        (!audioGainRequest_.isNull() && !writingAudioGain_)) {
        return;
    }
    audioGainMessageTimer_.stop();
    audioGainMessage_.clear();
    queuedAudioGain_ = gain;
    sendQueuedAudioGain();
    emit audioGainChanged();
}

void SafetySessionController::sendQueuedAudioGain()
{
    if (!audioGainRequest_.isNull() || !queuedAudioGain_)
        return;

    const auto gain = std::exchange(queuedAudioGain_, std::nullopt);
    if (gain != confirmedAudioGain_ && !startAudioGain(gain))
        reportAudioGainFailure(SessionControlText::tr("暂时无法调整采集音量。"));
}

void SafetySessionController::completeAudioGain(const Control::Result &result)
{
    audioGainRequest_ = {};
    const auto written = std::exchange(writingAudioGain_, std::nullopt);
    const auto context = transport_.context();
    if (context.finishing || !context.safetyReadable)
        return;
    // A playback restart can become ready before its previous control process is reaped.
    if (!audioGainProbed_) {
        refreshAudioGain();
        return;
    }

    const bool missingStatus = !written && result.status == Control::Status::CapabilityUnavailable;
    const bool unsupported = missingStatus && unsupportedGainStatusSeen_;
    unsupportedGainStatusSeen_ = missingStatus;

    if (result.audioGain && (!written || written == result.audioGain)) {
        const auto verified = std::exchange(verifyingAudioGain_, std::nullopt);
        audioGainReadBackoff_.reset();
        confirmedAudioGain_ = result.audioGain;
        if (written || verified == result.audioGain) {
            audioGainMessageTimer_.stop();
            audioGainMessage_.clear();
        }
        if (written || (verified == result.audioGain && !queuedAudioGain_))
            emit preferenceChangeRequested(QStringLiteral("capture-audio-gain"), QString::number(*result.audioGain));
        if (!written)
            restoreAudioGain();
        sendQueuedAudioGain();
    } else if (written) {
        reportAudioGainFailure(SessionControlText::tr("被控端未确认采集音量调整。"));
        // A lost reply may follow a successful write. Read back before sending any queued value.
        if (!startAudioGain()) {
            confirmedAudioGain_.reset();
            queuedAudioGain_.reset();
        } else {
            verifyingAudioGain_ = written;
        }
    } else {
        qWarning() << "Session capture audio gain unconfirmed, result:" << static_cast<int>(result.status);
        confirmedAudioGain_.reset();
        if (!unsupported) {
            audioGainProbed_ = false;
            audioGainRefresh_.start(audioGainReadBackoff_.nextDelayMs());
        } else {
            verifyingAudioGain_.reset();
        }
        if (!verifyingAudioGain_)
            queuedAudioGain_.reset();
    }
    emit audioGainChanged();
}

void SafetySessionController::revokeAudioGain()
{
    audioGainRefresh_.stop();
    audioGainReadBackoff_.reset();
    audioGainProbed_ = false;
    unsupportedGainStatusSeen_ = false;
    confirmedAudioGain_.reset();
    writingAudioGain_.reset();
    queuedAudioGain_.reset();
    verifyingAudioGain_.reset();
    audioGainMessageTimer_.stop();
    audioGainMessage_.clear();
    if (!audioGainRequest_.isNull())
        transport_.cancelRequest(Channel::AudioGain, audioGainRequest_);
}

} // namespace Aurora::SessionControl
