// SPDX-License-Identifier: GPL-3.0-only
#include "SafetySessionController.h"
#include "SessionControlText.h"
#include "../AuroraStreamSessionProtocol.h"

#include <QDebug>

#include <utility>

namespace Aurora::SessionControl {
namespace {

namespace Control = Stream::Control;
using Action = Stream::SessionSafetyAction;

bool canRequestSas(const Context &context)
{
#if defined(Q_OS_MACOS) && defined(AURORA_STREAM_RUNTIME)
    // The in-process macOS toolbar must also check the coordinator's
    // per-launch Windows target decision. Never infer it from the client OS.
    if (qgetenv(StreamSession::SasAllowed) != "1") return false;
#endif
    return context.sasAvailable && context.streaming && context.controlsAvailable &&
        context.safetyReadable && context.activePlayback && !context.finishing;
}

Action safetySettingAction(int option, bool enabled)
{
    // Adapt the shared switch order to the typed transport.
    static constexpr Action actions[][2] = {
        {Action::LockOff, Action::LockOn}, {Action::MuteOff, Action::MuteOn},
        {Action::RestoreOff, Action::RestoreOn}
    };
    return actions[option][enabled];
}

aurora_safety_decision_t decision(const Control::Result &result, int option, int phase,
                                  int target, bool previousUnsupported, int attempt)
{
    aurora_safety_step_t step{};
    step.policy = AURORA_SAFE_DESKTOP;
    step.phase = phase;
    step.option = option;
    step.target = target;
    step.attempt = attempt;
    step.previous_unsupported = previousUnsupported;
    step.reply = result.status == Control::Status::CapabilityUnavailable ? AURORA_SAFE_UNSUPPORTED :
                 result.status == Control::Status::SafetyRejected ? AURORA_SAFE_REJECTED :
                 result.safety ? AURORA_SAFE_OK : result.audioGain ? AURORA_SAFE_GAIN : AURORA_SAFE_MISSING;
    const auto state = StreamSession::nativeSafety(result.safety.value_or(Control::SessionSafetyState{}));
    return aurora_safety_decide(step, result.safety ? &state : nullptr, result.audioGain.value_or(-1));
}

} // namespace

SafetySessionController::SafetySessionController(SessionControlTransport &transport) : transport_(transport)
{
    safetyRefresh_.setSingleShot(true);
    connect(&safetyRefresh_, &QTimer::timeout, this, &SafetySessionController::retryUnconfirmedSessionSafety);
    audioGainRefresh_.setSingleShot(true);
    connect(&audioGainRefresh_, &QTimer::timeout, this, &SafetySessionController::refreshAudioGain);
    for (auto *timer : {&safetyMessageTimer_, &audioGainMessageTimer_, &sasMessageTimer_}) {
        timer->setSingleShot(true);
        timer->setTimerType(Qt::PreciseTimer);
        timer->setInterval(4500);
    }
    connect(&sasMessageTimer_, &QTimer::timeout, this, [this] { setSasMessage({}); });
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
    const auto context = transport_.context();
    const bool streaming = context.streaming;
    const auto state = streaming ? safetyState_.value_or(Control::SessionSafetyState{}) : Control::SessionSafetyState{};
    QVariantMap requested;
    for (const auto &setting : StreamSession::SafetyOptions) {
        const auto change = safetyChanges_.constFind(QString::fromLatin1(setting.name));
        if (change != safetyChanges_.cend())
            requested.insert(QLatin1String(setting.value), change->enabled);
    }
    return {{QStringLiteral("sasAvailable"), canRequestSas(context)},
            {QStringLiteral("sasMessage"), sasMessage_},
            {QStringLiteral("lockOnEnd"), state.lockOnEnd},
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

void SafetySessionController::setSasMessage(const QString &message)
{
    sasMessageTimer_.stop();
    sasMessage_ = message;
    if (!message.isEmpty()) sasMessageTimer_.start();
    emit changed();
}

void SafetySessionController::requestSas()
{
    const auto context = transport_.context();
    if (!canRequestSas(context))
        return;
    if (context.videoSettingsPending || !safetyRequest_.isNull() || !safetyChanges_.isEmpty() || safetyRefresh_.isActive())
        return setSasMessage(SessionControlText::tr("当前会话正忙，未发送 Ctrl+Alt+Del。"));
    // Do not enter safetyChanges_, retry scheduling or preference persistence.
    if (!startSafetyCommand(Channel::Safety, safetyRequest_, Action::Sas))
        return setSasMessage(SessionControlText::tr("未能发送 Ctrl+Alt+Del 请求。"));
    safetyAction_ = Action::Sas;
    setSasMessage({});
}

void SafetySessionController::requestSafety(const QString &option, bool enabled)
{
    if (option == "sas") {
        if (enabled) requestSas();
        return;
    }
    if (safetyUnsupported_ || !canUseActiveSafetyControls())
        return;

    for (const auto &setting : StreamSession::SafetyOptions) {
        if (option != QLatin1String(setting.name))
            continue;
        if (!safetyState_) return;
        const auto state = StreamSession::nativeSafety(*safetyState_);
        const auto view = aurora_safety_view(&state, -1, setting.id, enabled, false);
        const auto previous = safetyChanges_.constFind(option);
        // A reversal can match the old snapshot while an opposite write is in flight.
        if (!view.available || (previous == safetyChanges_.cend() ? !view.change : previous->enabled == enabled))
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
        if (startSessionSafety(safetySettingAction(setting.id, change->enabled))) {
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
    if (safetyAction_ == Action::Sas) {
        safetyAction_ = Action::Status;
        if (!canRequestSas(context)) return;
        QString message;
        switch (result.status) {
        case Status::Accepted: break; // Submission is not evidence of a desktop switch.
        case Status::CapabilityUnavailable:
            message = SessionControlText::tr("被控端不支持 Ctrl+Alt+Del。"); break;
        case Status::SafetyPolicyDisabled:
            message = SessionControlText::tr("被控电脑的系统策略未允许发送 Ctrl+Alt+Del。"); break;
        case Status::SafetyRejected:
            message = SessionControlText::tr("被控端拒绝了 Ctrl+Alt+Del 请求。"); break;
        case Status::SafetyUnavailable:
            message = SessionControlText::tr("被控端暂时无法处理 Ctrl+Alt+Del。"); break;
        case Status::SafetyFailed:
            message = SessionControlText::tr("被控端未能提交 Ctrl+Alt+Del 请求。"); break;
        case Status::PairingRequired: case Status::InvalidAuthorization:
            message = SessionControlText::tr("当前会话没有发送 Ctrl+Alt+Del 的权限。"); break;
        case Status::RuntimeUnavailable: case Status::StartFailed:
            message = SessionControlText::tr("当前播放器无法发送 Ctrl+Alt+Del。"); break;
        default:
            message = SessionControlText::tr("未能确认 Ctrl+Alt+Del 请求是否已提交。"); break;
        }
        setSasMessage(message);
        if (!safetyChanges_.isEmpty()) retryUnconfirmedSessionSafety();
        return;
    }
    const bool reading = safetyAction_ == Action::Status;
    const auto next = decision(result, AURORA_SAFETY_STATUS, reading ? AURORA_SAFE_READ : AURORA_SAFE_WRITE,
                               -1, unsupportedStatusSeen_, safetyReadBackoff_.takeAttempt());
    safetyConfirmed_ = next.confirmed;
    if (safetyConfirmed_)
        safetyReadBackoff_.reset();
    if (result.safety && (!result.safety->starting || !safetyState_))
        safetyState_ = result.safety;
    if (next.unsupported) {
        safetyUnsupported_ = true;
        safetyState_.reset();
    }
    unsupportedStatusSeen_ = next.previous_unsupported;
    const auto snapshot = StreamSession::nativeSafety(result.safety.value_or(Control::SessionSafetyState{}));
    if (!result.safety && result.status != Status::SafetyPending)
        qWarning() << "Session safety state unconfirmed, result:" << static_cast<int>(result.status);
    for (const auto &setting : StreamSession::SafetyOptions) {
        const auto key = QString::fromLatin1(setting.name);
        auto change = safetyChanges_.find(key);
        if (change == safetyChanges_.end())
            continue;
        const bool refused = next.refused && safetyAction_ == safetySettingAction(setting.id, change->enabled);
        const auto outcome = aurora_safety_pending(safetyConfirmed_ ? &snapshot : nullptr, setting.id,
            change->enabled, change->attempts, change->expired(), safetyUnsupported_ || refused);
        if (outcome == AURORA_SAFE_APPLIED && change->userInitiated)
            emit preferenceChangeRequested(key, change->enabled ? QStringLiteral("on") : QStringLiteral("off"));
        else if (outcome == AURORA_SAFE_DROP)
            reportSafetyFailure(change->userInitiated);
        if (outcome == AURORA_SAFE_APPLIED || outcome == AURORA_SAFE_DROP)
            safetyChanges_.erase(change);
    }
    if (canUseActiveSafetyControls()) {
        refreshAudioGain();
        restoreAudioGain();
    }
    if (next.delay_ms)
        safetyRefresh_.start(next.delay_ms);
    else if (!safetyUnsupported_ && canUseActiveSafetyControls() && !safetyChanges_.isEmpty())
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
    safetyChanges_.clear();
    safetyState_.reset();
    safetyConfirmed_ = false;
    safetyUnsupported_ = false;
    unsupportedStatusSeen_ = false;
    safetyMessageTimer_.stop();
    safetyMessage_.clear();
    sasMessageTimer_.stop();
    sasMessage_.clear();
    if (!safetyRequest_.isNull())
        transport_.cancelRequest(Channel::Safety, safetyRequest_);
}

aurora_safety_view_t SafetySessionController::gainView(int target) const
{
    const bool blocked = !canUseActiveSafetyControls() || !safetyState_ || safetyState_->starting ||
        (!audioGainRequest_.isNull() && !writingAudioGain_ && !verifyingAudioGain_);
    return aurora_safety_view(nullptr, confirmedAudioGain_.value_or(-1), AURORA_SAFETY_GAIN, target, blocked);
}

QVariantMap SafetySessionController::audioGain() const
{
    if (!transport_.context().streaming)
        return {};
    const bool writable = gainView().available;
    return {{QStringLiteral("available"), confirmedAudioGain_.has_value()},
            {QStringLiteral("writable"), writable},
            {QStringLiteral("pending"), verifyingAudioGain_.has_value() ||
                (!confirmedAudioGain_ && (!audioGainRequest_.isNull() || audioGainRefresh_.isActive()))},
            {QStringLiteral("confirmedValue"), confirmedAudioGain_ ? QVariant(*confirmedAudioGain_) : QVariant()},
            {QStringLiteral("value"), queuedAudioGain_.value_or(writingAudioGain_.value_or(verifyingAudioGain_.value_or(confirmedAudioGain_.value_or(0))))},
            {QStringLiteral("message"), audioGainMessage_}};
}

void SafetySessionController::refreshAudioGain()
{
    if (!audioGainProbed_ && !audioGainRefresh_.isActive() && startAudioGain())
        audioGainProbed_ = true;
}

void SafetySessionController::restoreAudioGain()
{
    if (!audioGainPreferencePending_ || !gainView().available)
        return;
    audioGainPreferencePending_ = false;
    if (queuedAudioGain_)
        return;
    const auto gain = transport_.preferences().value(QStringLiteral("capture-audio-gain")).toString().toInt();
    if (gainView(gain).change) {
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
    // A queued reversal can equal the last confirmed value until the in-flight write returns.
    const auto view = gainView(gain);
    if (!view.valid || !view.available) {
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

    const auto next = decision(result, AURORA_SAFETY_GAIN,
        written ? AURORA_SAFE_WRITE : verifyingAudioGain_ ? AURORA_SAFE_VERIFY : AURORA_SAFE_READ,
        written.value_or(verifyingAudioGain_.value_or(-1)), unsupportedGainStatusSeen_,
        audioGainReadBackoff_.takeAttempt());
    unsupportedGainStatusSeen_ = next.previous_unsupported;

    if (next.confirmed) {
        if (verifyingAudioGain_ && !next.matched && !queuedAudioGain_)
            reportAudioGainFailure(SessionControlText::tr("采集音量未生效。"));
        verifyingAudioGain_.reset();
        audioGainReadBackoff_.reset();
        confirmedAudioGain_ = result.audioGain;
        if (next.matched) {
            audioGainMessageTimer_.stop();
            audioGainMessage_.clear();
        }
        if (next.matched && (!queuedAudioGain_ || queuedAudioGain_ == confirmedAudioGain_))
            emit preferenceChangeRequested(QStringLiteral("capture-audio-gain"), QString::number(*result.audioGain));
        if (!written)
            restoreAudioGain();
        sendQueuedAudioGain();
    } else if (next.verify_now) {
        // A lost reply may follow a successful write. Read back before sending any queued value.
        audioGainReadBackoff_.reset();
        if (!startAudioGain()) {
            reportAudioGainFailure(SessionControlText::tr("采集音量调整失败。"));
            queuedAudioGain_.reset();
        } else {
            verifyingAudioGain_ = written;
        }
    } else {
        qWarning() << "Session capture audio gain unconfirmed, result:" << static_cast<int>(result.status);
        if (!verifyingAudioGain_ || next.unsupported) confirmedAudioGain_.reset();
        if (next.refresh) {
            audioGainProbed_ = false;
            audioGainRefresh_.start(next.delay_ms);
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
