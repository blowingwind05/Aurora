// SPDX-License-Identifier: GPL-3.0-only
#include "SessionSupervisor.h"

#include "ControlAdapter.h"
#include "StreamProcess.h"

#include <QThread>

#include <algorithm>
#include <utility>

namespace Aurora::Session {

SessionPlaybackSettings SessionSupervisor::freezePlayback(SessionPlaybackSettings settings)
{
    if (settings.preferenceArguments) {
        auto arguments = settings.preferenceArguments({true, true});
        settings.preferenceArguments = [arguments = std::move(arguments)](Stream::PreferenceDefaults) {
            return arguments;
        };
    }
    return settings;
}

bool SessionSupervisor::quitsRemoteApp(const QStringList &arguments)
{
    return arguments.lastIndexOf(QStringLiteral("--quit-after")) >
        arguments.lastIndexOf(QStringLiteral("--no-quit-after"));
}

bool SessionSupervisor::hasWindowsVideo() const
{
    return platform_ == Stream::RuntimePlatform::Windows && phase_ == Phase::Streaming &&
        view_.owner && (!videoChange_ || videoChange_->step == VideoStep::UpdatingFormat) &&
        surface_.videoReady() && worker_ && worker_->state() == QProcess::Running;
}

void SessionSupervisor::requestVideoSetting(QString option, QString value)
{
    if (hasWindowsVideo())
        emit videoSettingRequested(std::move(option), std::move(value));
}

void SessionSupervisor::rememberInputPreference(const QString &option, bool enabled)
{
    if (hasWindowsVideo() && (option == QLatin1String("mouse-buttons-swap") ||
        option == QLatin1String("reverse-scroll-direction"))) {
        emit preferenceChangeRequested(option, enabled ? QStringLiteral("on") : QStringLiteral("off"));
    }
}

void SessionSupervisor::rememberHostAudio(bool muted)
{
    if (hasWindowsVideo() && !videoChange_)
        emit preferenceChangeRequested(QStringLiteral("audio-on-host"), muted ? QStringLiteral("off") : QStringLiteral("on"));
}

void SessionSupervisor::synchronizePlaybackPreferences(SessionPlaybackSettings settings, const QString &changedOption)
{
    if (phase_ != Phase::Streaming || videoChange_)
        return;

    settings = freezePlayback(std::move(settings));
    const auto actualBitrate = confirmedVideoSettings_.value(QStringLiteral("bitrate"));
    view_.preferenceArguments = std::move(settings.preferenceArguments);
    view_.sessionPreferences = std::move(settings.sessionPreferences);
    confirmedVideoSettings_ = view_.sessionPreferences;
    if (changedOption != QLatin1String("bitrate") && !actualBitrate.isUndefined())
        confirmedVideoSettings_.insert(QStringLiteral("bitrate"), actualBitrate);
    emit videoSettingsChanged();
}

bool SessionSupervisor::reconfigureVideo(SessionPlaybackSettings settings, const QString &option)
{
    if (videoChange_)
        return false;
    videoOption_ = option;
    videoMessage_.clear();
    return applyVideoSettings(std::move(settings), true);
}

bool SessionSupervisor::applyVideoSettings(SessionPlaybackSettings settings, bool allowHotFormat)
{
    Q_ASSERT(thread() == QThread::currentThread());
    const auto canApply = [this] { return hasWindowsVideo() || canChangeMacPlayback(); };
    const auto reject = [this](const QString &message) {
        videoMessage_ = message;
        emit videoSettingsChanged();
        return false;
    };
    if (!canApply() || videoChange_ || !canRestartVideo() || controls_.display().switchActive())
        return reject(tr("当前会话无法更改此设置，请稍后重试。"));
    const auto token = attempt_;
    settings = freezePlayback(std::move(settings));
    if (attempt_ != token || !canApply() || !canRestartVideo())
        return false;
    const auto arguments = settings.preferenceArguments
        ? settings.preferenceArguments({true, true}) : QStringList();
    if (std::any_of(arguments.cbegin(), arguments.cend(), [](const QString &arg) { return arg.contains(QChar::Null); }))
        return reject(tr("无法应用这组画面设置。"));

    auto previous = confirmedVideoSettings_.toVariantMap();
    auto replacement = settings.sessionPreferences.toVariantMap();
    const int requestedKbps = replacement.take(QStringLiteral("bitrate")).toInt();
    const int savedKbps = previous.take(QStringLiteral("bitrate")).toInt();
    if (platform_ == Stream::RuntimePlatform::Windows && previous == replacement && requestedKbps >= 500) {
        using Change = SessionControl::BitrateSessionController::Change;
        switch (controls_.bitrate().requestChange(requestedKbps, savedKbps)) {
        case Change::Unchanged: return false;
        case Change::Busy: return reject(tr("请等待当前码率请求完成。"));
        case Change::Unconfirmed: return reject(tr("当前码率状态尚未就绪，请稍后重试。"));
        case Change::Failed: return reject(tr("无法提交码率更改，请重试。"));
        case Change::Started:
            videoChange_ = VideoChange{std::move(settings), VideoStep::UpdatingBitrate};
            videoMessage_.clear();
            emit videoSettingsChanged();
            return true;
        case Change::Unavailable: break;
        }
    }

    // Format changes preserve the current encoder budget. Only start a combined
    // change when the second request fits the live limit and recovery is safe.
    const bool changeBitrate = requestedKbps != savedKbps;
    const bool canSequence = requestedKbps >= 500 && requestedKbps <= controls_.bitrate().liveLimitKbps() &&
        !quitsRemoteApp(worker_->arguments()) && !quitsRemoteApp(arguments);
    if (allowHotFormat && platform_ == Stream::RuntimePlatform::Windows && (!changeBitrate || canSequence)) {
        if (const auto plan = controls_.display().planVideoFormat(previous, replacement, reportedVideoSize_)) {
            if (!canUseSessionControls() || controls_.bitrate().busy() || !controls_.privacy().allowsDisplayChanges() ||
                controls_.display().blocksPlaybackReplacement() ||
                controls_.safety().hasPendingAudioGainWrite())
                return reject(tr("当前无法热切换画面，请等待会话操作完成。"));
            videoChange_ = VideoChange{std::move(settings), VideoStep::UpdatingFormat, changeBitrate ? requestedKbps : 0};
            if (plan->alreadyCurrent) {
                finishVideoFormatChange(true, false, {});
                return true;
            }
            if (!controls_.display().beginDisplaySwitch(plan->displayId, plan->format)) {
                settings = std::move(videoChange_->requested);
                videoChange_.reset();
            } else {
                videoMessage_.clear();
                emit videoSettingsChanged();
                return true;
            }
        }
    }

    if (platform_ == Stream::RuntimePlatform::Windows && quitsRemoteApp(worker_->arguments()))
        return reject(tr("停止串流会退出远端应用，当前会话无法更改画面设置。"));
    if (platform_ == Stream::RuntimePlatform::Windows && !controls_.allowsPlaybackReplacement())
        return reject(tr("请等待当前显示器操作完成，再更改画面设置。"));
    if (platform_ == Stream::RuntimePlatform::Windows && quitsRemoteApp(arguments))
        return reject(tr("无法应用这组画面设置。"));
    if (controls_.safety().hasPendingAudioGainWrite())
        return reject(tr("采集音量调整尚未确认，请稍后重试画质设置。"));

    if (platform_ == Stream::RuntimePlatform::MacOS) {
        if (!sendMacSwitchRequest())
            return reject(tr("当前播放无法安全交接，已保留原设置。"));

        // The child checks its own privacy state. Keep the active phase until it exits.
        videoChange_ = VideoChange{std::move(settings)};
        videoMessage_.clear();
        emit videoSettingsChanged();
        return true;
    }

    videoChange_ = VideoChange{std::move(settings)};
    return beginVideoReplacement();
}

bool SessionSupervisor::beginVideoReplacement()
{
    if (phase_ != Phase::Streaming || !canRestartVideo() || !worker_ || worker_->state() != QProcess::Running) {
        requestStop();
        return false;
    }
    const auto token = attempt_;
    videoChange_->step = VideoStep::Draining;
    controls_.bitrate().reset();
    videoMessage_.clear();
    emit videoSettingsChanged();
    if (attempt_ != token || !videoChange_ || phase_ == Phase::Stopping)
        return false;
    setPhase(Phase::Starting);
    controls_.privacy().revoke();
    if (attempt_ == token && phase_ == Phase::Starting && videoChange_ && videoChange_->step == VideoStep::Draining)
        stopPlaybackWorker();
    return true;
}

void SessionSupervisor::finishVideoFormatChange(bool applied, bool fallback, const QString &message)
{
    if (!videoChange_ || videoChange_->step != VideoStep::UpdatingFormat)
        return;
    if (applied && videoChange_->bitrateAfterFormat) {
        // Keep both the previous settings and the original worker until the
        // encoder acknowledges the new budget. The display barrier is released.
        using Change = SessionControl::BitrateSessionController::Change;
        videoChange_->step = VideoStep::UpdatingBitrate;
        const int savedKbps = confirmedVideoSettings_.value(QStringLiteral("bitrate")).toVariant().toInt();
        const auto change = controls_.bitrate().requestChange(videoChange_->bitrateAfterFormat, savedKbps);
        if (change == Change::Started)
            emit videoSettingsChanged();
        else
            finishVideoBitrateChange(change == Change::Unchanged, {});
        return;
    }
    auto settings = std::move(videoChange_->requested);
    videoChange_.reset();
    if (fallback && applyVideoSettings(std::move(settings), false))
        return;
    if (applied) {
        const auto actualBitrate = confirmedVideoSettings_.value(QStringLiteral("bitrate"));
        view_.preferenceArguments = std::move(settings.preferenceArguments);
        view_.sessionPreferences = std::move(settings.sessionPreferences);
        confirmedVideoSettings_ = view_.sessionPreferences;
        if (!actualBitrate.isUndefined())
            confirmedVideoSettings_.insert(QStringLiteral("bitrate"), actualBitrate);
    }
    if (!fallback)
        videoMessage_ = applied ? QString() : message;
    emit videoSettingsApplied(applied, attempt_);
    emit videoSettingsChanged();
}

bool SessionSupervisor::restoreVideoFormat()
{
    if (!videoChange_ || videoChange_->step != VideoStep::UpdatingFormat || !hasWindowsVideo() ||
        resolved_.certificateSha256.size() != 32 || !canRestartVideo() || quitsRemoteApp(worker_->arguments()))
        return false;
    videoChange_->step = VideoStep::Discarding;
    resumeOnly_ = true;
    const auto token = attempt_;
    videoMessage_ = tr("未能确认新画面，正在恢复原设置…");
    controls_.bitrate().reset();
    setPhase(Phase::Starting);
    controls_.privacy().revoke();
    emit videoSettingsChanged();
    if (attempt_ == token && phase_ == Phase::Starting && videoChange_ && videoChange_->step == VideoStep::Discarding)
        stopPlaybackWorker();
    return true;
}

bool SessionSupervisor::canKeepApplication() const
{
    const bool mac = platform_ == Stream::RuntimePlatform::MacOS;
    return phase_ == Phase::Streaming && worker_ && !quitsRemoteApp(worker_->arguments()) &&
        (mac || (!videoChange_ && !controls_.bitrate().busy() && controls_.allowsPlaybackReplacement()));
}

bool SessionSupervisor::canChangeRoute() const
{
    return !controls_.safety().hasPendingAudioGainWrite() && !videoChange_ && !controls_.bitrate().busy() &&
        canKeepApplication() && worker_->state() == QProcess::Running &&
        (hasWindowsVideo() || switchState_ == SwitchState::Ready);
}

bool SessionSupervisor::canRestartVideo() const
{
    return (platform_ == Stream::RuntimePlatform::MacOS || view_.owner) &&
        (!resolved_.viaEmbeddedTailnet || (lease_ && lease_->isValid()));
}

bool SessionSupervisor::canChangeMacPlayback() const
{
    return platform_ == Stream::RuntimePlatform::MacOS && phase_ == Phase::Streaming && !videoChange_ &&
        !safetySessionId_.isEmpty() && resolved_.certificateSha256.size() == 32 &&
        switchState_ == SwitchState::Ready && worker_ && worker_->state() == QProcess::Running;
}

void SessionSupervisor::rejectMacVideoChange(const QString &message)
{
    videoChange_.reset();
    videoMessage_ = message;
    emit videoSettingsApplied(false, attempt_);
    emit videoSettingsChanged();
}

void SessionSupervisor::restartVideo(VideoStep step)
{
    retireWorker();
    const auto token = attempt_;
    videoChange_->step = step;
    // Release invitations that were prepared but never bound to a running child.
    if (platform_ == Stream::RuntimePlatform::Windows)
        surface_.requestStop();
    if (attempt_ != token || !videoChange_ || phase_ == Phase::Stopping)
        return;
    if (!canRestartVideo())
        return finish({platform_ == Stream::RuntimePlatform::MacOS || view_.owner ? SessionEnd::RelayLost : SessionEnd::SurfaceLost});

    metrics_.clear();
    networkPoor_ = false;
    networkPoorSince_.invalidate();
    forcedStop_ = false;
    setPhase(Phase::Starting);
    if (step == VideoStep::Restoring) {
        videoMessage_ = tr("应用失败，正在恢复原画面设置…");
        emit videoSettingsChanged();
    }
    emit connectionChanged();
    QTimer::singleShot(0, this, [this, token, step] {
        if (attempt_ != token || phase_ != Phase::Starting || !videoChange_ || videoChange_->step != step)
            return;
        if (!canRestartVideo())
            return finish({platform_ == Stream::RuntimePlatform::MacOS || view_.owner ? SessionEnd::RelayLost : SessionEnd::SurfaceLost});
        launchPlayback();
    });
}

void SessionSupervisor::playbackFailed(SessionResult result)
{
    const bool running = worker_ && worker_->state() != QProcess::NotRunning;
    if (running && platform_ == Stream::RuntimePlatform::MacOS && videoChange_ &&
        (videoChange_->step == VideoStep::Applying || videoChange_->step == VideoStep::Restoring)) {
        // Wait for the native launcher to report readiness or exit. A user cancel can still stop it.
        videoMessage_ = tr("串流组件尚未确认播放状态。");
        emit videoSettingsChanged();
        return;
    }
    if (phase_ != Phase::Stopping && videoChange_ && videoChange_->step == VideoStep::Applying && canRestartVideo()) {
        if (running) {
            videoChange_->step = VideoStep::Discarding;
            stopPlaybackWorker();
        } else {
            restartVideo(VideoStep::Restoring);
        }
    } else if (running) {
        beginStop(result.reason);
    } else {
        finish(result);
    }
}

void SessionSupervisor::playbackReady()
{
    if (videoChange_ && !canRestartVideo())
        return beginStop(platform_ == Stream::RuntimePlatform::MacOS || view_.owner ? SessionEnd::RelayLost : SessionEnd::SurfaceLost);
    const auto token = attempt_;
    startupDeadline_.stop();
    if (videoChange_ && platform_ == Stream::RuntimePlatform::Windows) {
        // Each playback process owns its own host-side curtain. Replay the
        // saved mode after the replacement can read the new session's status.
        const auto &settings = videoChange_->step == VideoStep::Applying
            ? videoChange_->requested.sessionPreferences : view_.sessionPreferences;
        controls_.privacy().initializePreferences(settings);
    }
    if (!videoChange_)
        confirmedVideoSettings_ = view_.sessionPreferences;
    if (networkPoor_)
        networkPoorSince_.start();
    setPhase(Phase::Streaming);
    if (attempt_ != token || phase_ != Phase::Streaming)
        return;
    if (!videoChange_) {
        if (view_.startFullScreen)
            setFullScreen(true);
        emit videoSettingsChanged();
        refreshVideoBitrate();
        refreshSessionSafety();
        controls_.display().discover();
        return;
    }

    const bool applied = videoChange_->step == VideoStep::Applying;
    if (applied) {
        view_.preferenceArguments = std::move(videoChange_->requested.preferenceArguments);
        view_.sessionPreferences = std::move(videoChange_->requested.sessionPreferences);
        confirmedVideoSettings_ = view_.sessionPreferences;
    }
    videoMessage_ = applied ? QString() : tr("无法应用新画面设置，已恢复原设置。");
    videoChange_.reset();
    emit videoSettingsApplied(applied, attempt_);
    emit videoSettingsChanged();
    if (attempt_ == token && phase_ == Phase::Streaming) {
        refreshPrivacyScreen();
        refreshVideoBitrate();
        refreshSessionSafety();
        controls_.display().refresh();
    }
}

} // namespace Aurora::Session
