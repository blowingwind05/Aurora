// SPDX-License-Identifier: GPL-3.0-only
#include "SessionSupervisor.h"
#include "StreamProcess.h"
#include "../../../runtime/stream/AuroraStreamSessionProtocol.h"

#include <algorithm>
#include <utility>

namespace Aurora::Session {
namespace Control = Stream::Control;
using SessionControl::Channel;

void SessionSupervisor::initializeControlTransport()
{
    auto &privacy = controls_.privacy();
    auto &display = controls_.display();
    auto &safety = controls_.safety();
    auto &bitrate = controls_.bitrate();
    connect(&privacy, &SessionControl::PrivacySessionController::changed, this, &SessionSupervisor::privacyScreenChanged);
    connect(&privacy, &SessionControl::PrivacySessionController::appearanceChanged, this, &SessionSupervisor::privacyAppearanceChanged);
    connect(&privacy, &SessionControl::PrivacySessionController::preferenceChangeRequested,
            this, &SessionSupervisor::preferenceChangeRequested);
    connect(&display, &SessionControl::DisplaySessionController::changed, this, &SessionSupervisor::updateVideoChroma);
    connect(&display, &SessionControl::DisplaySessionController::changed, this, &SessionSupervisor::displaysChanged);
    connect(&display, &SessionControl::DisplaySessionController::formatChangeFinished, this, &SessionSupervisor::finishVideoFormatChange);
    connect(&display, &SessionControl::DisplaySessionController::stopRequested, this, &SessionSupervisor::requestStop);
    connect(&display, &SessionControl::DisplaySessionController::releaseUnconfirmed, this, [this] {
        if (worker_)
            worker_->logDiagnosticTail("display input release unconfirmed");
    });
    connect(&safety, &SessionControl::SafetySessionController::changed, this, &SessionSupervisor::sessionSafetyChanged);
    connect(&safety, &SessionControl::SafetySessionController::audioGainChanged, this, &SessionSupervisor::audioGainChanged);
    connect(&safety, &SessionControl::SafetySessionController::preferenceChangeRequested,
            this, &SessionSupervisor::preferenceChangeRequested);
    connect(&bitrate, &SessionControl::BitrateSessionController::changed, this, &SessionSupervisor::videoSettingsChanged);
    connect(&bitrate, &SessionControl::BitrateSessionController::changeFinished, this, &SessionSupervisor::finishVideoBitrateChange);
    connect(&bitrate, &SessionControl::BitrateSessionController::errorDismissed, this, [this](const QString &message) {
        if (videoOption_ == QLatin1String("bitrate") && videoMessage_ == message)
            videoMessage_.clear();
    });

    if (platform_ != Stream::RuntimePlatform::Windows)
        return;
    for (std::size_t index = 0; index < controlAdapters_.size(); ++index) {
        const auto channel = static_cast<Channel>(index);
        auto &adapter = controlAdapters_[index];
        adapter = std::make_unique<Control::Adapter>();
        connect(adapter.get(), &Control::Adapter::controlResult, this, &SessionSupervisor::controlResult);
        connect(adapter.get(), &Control::Adapter::finished, this,
                [this, channel](const QUuid &token, const Control::Result &result) {
            const bool finishing = pendingFinish_.has_value();
            controls_.complete(channel, token, result);
            // A cancelled request can still be the last adapter to drain.
            if (finishing)
                completeFinish();
        }, Qt::QueuedConnection);
        adapter->setPlaybackSender([this](const QUuid &token, const QStringList &arguments) {
            return sendPairedPlaybackControl(token, arguments);
        }, [this] {
            if (worker_)
                worker_->logDiagnosticTail("playback control failed");
        });
    }
}

SessionControl::Context SessionSupervisor::context() const
{
    const bool running = worker_ && worker_->state() == QProcess::Running;
    const bool safetyAuthorized = platform_ == Stream::RuntimePlatform::Windows && !safetySessionId_.isEmpty() &&
        resolved_.certificateSha256.size() == 32 && canUseSessionControls();
    SessionControl::Context state;
    state.streaming = phase_ == Phase::Streaming;
    state.activePlayback = state.streaming && surface_.videoReady() && running;
    state.controlsAvailable = canUseSessionControls();
    state.displayAvailable = hasWindowsVideo();
    // Both desktop hosts negotiate v2. The paired status response, not the
    // platform label, determines whether this encoder accepts live changes.
    state.privacyAvailable = canQueryPrivacy();
    state.privacyDisplayOffAvailable = canTurnOffPrivacyDisplay();
    state.safetyReadable = safetyAuthorized && (phase_ == Phase::Connecting || state.streaming) && running;
    state.videoSettingsPending = videoSettingsPending();
    state.finishing = pendingFinish_.has_value();
    state.sasAvailable = sasAuthorized_ && state.safetyReadable && state.activePlayback &&
        pairedPlaybackControlAvailable_ && !state.finishing;
    state.safetyFinishAvailable = safetyAuthorized && phase_ == Phase::Stopping && state.finishing;
    return state;
}

bool SessionSupervisor::startRequest(Channel channel, const SessionControl::Request &request)
{
    auto &adapter = controlAdapters_[static_cast<std::size_t>(channel)];
    if (!adapter || !controlRoute_)
        return false;

    const auto attempt = attempt_;
    const auto &route = *controlRoute_;
    auto stillCurrent = [this, attempt, channel, operation = request.operation, action = request.safetyAction](const QUuid &token) {
        if (attempt_ != attempt || !controls_.matches(channel, token))
            return false;
        const auto state = context();
        switch (channel) {
        case Channel::Privacy:
            return state.activePlayback && state.privacyAvailable &&
                (operation != Control::Operation::PrivacyDisplayOff || state.privacyDisplayOffAvailable);
        case Channel::Display:
            return state.controlsAvailable && state.displayAvailable;
        case Channel::Safety:
        case Channel::AudioGain:
            if (action == Stream::SessionSafetyAction::Sas)
                return channel == Channel::Safety && state.sasAvailable && !state.videoSettingsPending &&
                    !controls_.display().blocksPlaybackReplacement();
            if (action == Stream::SessionSafetyAction::Finish)
                return state.safetyFinishAvailable;
            return state.safetyReadable && (state.activePlayback || action == Stream::SessionSafetyAction::Status ||
                action == Stream::SessionSafetyAction::GainStatus);
        case Channel::Bitrate:
            return state.controlsAvailable && state.activePlayback;
        case Channel::Count:
            return false;
        }
        return false;
    };
    Control::Authorization grant{request.token, request.operation, executable_, route.selected, route.revalidated,
        route.checkedRelay, lease_, std::move(stillCurrent), request.bitrate, resolved_.certificateSha256,
        request.appearanceFile, request.display, safetySessionId_, request.safetyAction, request.audioGain,
        route.pinnedPlayback && pinnedControlAvailable_};
    return adapter->start(std::move(grant));
}

void SessionSupervisor::cancelRequest(Channel channel, const QUuid &token)
{
    controlAdapters_[static_cast<std::size_t>(channel)]->cancel(token);
}

bool SessionSupervisor::sendDisplayCommand(const QByteArray &command)
{
    return worker_ && worker_->state() == QProcess::Running &&
        worker_->processEnvironment().contains(StreamSession::DisplayChannel) &&
        worker_->write(command) == command.size();
}

bool SessionSupervisor::sessionControlBusy() const
{
    return controls_.safety().busy() || std::any_of(controlAdapters_.cbegin(), controlAdapters_.cend(), [](const auto &adapter) {
        return adapter && adapter->busy();
    });
}

} // namespace Aurora::Session
