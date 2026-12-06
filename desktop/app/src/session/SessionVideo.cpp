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
    if (hasWindowsVideo() && (option == QLatin1String("absolute-mouse") ||
        option == QLatin1String("mouse-buttons-swap") || option == QLatin1String("reverse-scroll-direction"))) {
        emit preferenceChangeRequested(option, enabled ? QStringLiteral("on") : QStringLiteral("off"));
    }
}

void SessionSupervisor::synchronizePlaybackPreferences(SessionPlaybackSettings settings)
{
    if (phase_ != Phase::Streaming || videoChange_)
        return;

    settings = freezePlayback(std::move(settings));
    const auto actualBitrate = confirmedVideoSettings_.value(QStringLiteral("bitrate"));
    view_.preferenceArguments = std::move(settings.preferenceArguments);
    view_.sessionPreferences = std::move(settings.sessionPreferences);
    confirmedVideoSettings_ = view_.sessionPreferences;
    // The Mac playback worker reports its applied bitrate with its preferences.
    if (platform_ == Stream::RuntimePlatform::Windows && !actualBitrate.isUndefined())
        confirmedVideoSettings_.insert(QStringLiteral("bitrate"), actualBitrate);
    emit videoSettingsChanged();
}

bool SessionSupervisor::reconfigureVideo(SessionPlaybackSettings settings)
{
    return applyVideoSettings(std::move(settings), true);
}

bool SessionSupervisor::applyVideoSettings(SessionPlaybackSettings settings, bool allowHotFormat)
{
    Q_ASSERT(thread() == QThread::currentThread());
    const auto canApply = [this] { return hasWindowsVideo() || canChangeMacPlayback(); };
    if (!canApply() || videoChange_ || !canRestartVideo() || displaySwitch_.active())
        return false;

    const auto reject = [this](const QString &message) {
        videoMessage_ = message;
        emit videoSettingsChanged();
        return false;
    };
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
    const int previousKbps = liveBitrate_ ? liveBitrate_->requestedKbps : savedKbps;
    if (platform_ == Stream::RuntimePlatform::Windows && previous == replacement && requestedKbps >= 500) {
        if (requestedKbps == previousKbps)
            return false;
        if (!bitrateRequest_.isNull())
            return reject(tr("正在检查当前编码器，请稍后重试。"));
        if (canUseSessionControls() && !bitrateCapabilityReported_) {
            refreshVideoBitrate();
            return reject(tr("当前码率状态未确认，请稍后重试。"));
        }
        if (liveBitrate_ && requestedKbps <= liveBitrate_->maxRequestedKbps) {
            if (!startVideoBitrate(Stream::Control::Operation::BitrateSet,
                                   Stream::BitrateChange{liveBitrate_->session, requestedKbps, liveBitrate_->revision}))
                return reject(tr("无法开始码率调整，请重试。"));
            videoChange_ = VideoChange{std::move(settings), VideoStep::UpdatingBitrate};
            videoMessage_ = tr("正在等待编码器确认码率…");
            emit videoSettingsChanged();
            return true;
        }
    }

    if (allowHotFormat && platform_ == Stream::RuntimePlatform::Windows &&
        displaySnapshot_.value(QStringLiteral("canConfigure")).toBool()) {
        const auto previousResolution = previous.take(QStringLiteral("resolution")).toString();
        const auto resolution = replacement.take(QStringLiteral("resolution")).toString();
        const int previousFps = previous.take(QStringLiteral("fps")).toInt();
        const int fps = replacement.take(QStringLiteral("fps")).toInt();
        const bool changesSize = resolution != previousResolution;
        auto active = AuroraDisplayControls::videoFormat(displaySnapshot_);
        if (!active.width && !reportedVideoSize_.isEmpty()) {
            active.width = reportedVideoSize_.width();
            active.height = reportedVideoSize_.height();
        }
        const int targetFps = fps != previousFps || active.fps == 0 ? fps : active.fps;
        const auto format = changesSize && resolution == QLatin1String("host")
            ? AuroraDisplayControls::activeDisplayVideoFormat(displaySnapshot_, targetFps)
            : AuroraDisplayControls::requestedVideoFormat(resolution, targetFps, active);
        if (previous == replacement && (changesSize || fps != previousFps) && format.valid()) {
            if (!canUseSessionControls() || sessionControlBusy() || !privacyAllowsPlaybackReplacement() ||
                writingAudioGain_ || queuedAudioGain_)
                return reject(tr("请等待当前会话操作完成并确认隐私保护已关闭。"));
            const auto id = displaySnapshot_.value(QStringLiteral("activeDisplayId")).toString();
            videoChange_ = VideoChange{std::move(settings), VideoStep::UpdatingFormat};
            if (active.valid() && format == active) {
                finishVideoFormatChange(true, false, tr("当前画面已使用所选设置。"));
                return true;
            }
            if (id.isEmpty() || !beginDisplaySwitch(id, format)) {
                settings = std::move(videoChange_->requested);
                videoChange_.reset();
            } else {
                videoMessage_ = tr("正在应用，等待新画面…");
                emit videoSettingsChanged();
                return true;
            }
        }
    }

    if (platform_ == Stream::RuntimePlatform::Windows && quitsRemoteApp(worker_->arguments()))
        return reject(tr("停止串流会退出远端应用，当前会话无法更改画面设置。"));
    if (platform_ == Stream::RuntimePlatform::Windows && !privacyAllowsPlaybackReplacement())
        return reject(tr("请先关闭隐私屏保并确认状态，再更改画面设置。"));
    if (platform_ == Stream::RuntimePlatform::Windows && quitsRemoteApp(arguments))
        return reject(tr("无法应用这组画面设置。"));
    if (writingAudioGain_ || queuedAudioGain_)
        return reject(tr("采集音量调整尚未确认，请稍后重试画质设置。"));

    if (platform_ == Stream::RuntimePlatform::MacOS) {
        if (!sendMacSwitchRequest())
            return reject(tr("当前播放无法安全交接，已保留原设置。"));

        // The child checks its own privacy state. Keep the active phase until it exits.
        videoChange_ = VideoChange{std::move(settings)};
        videoMessage_ = tr("正在重新连接以应用串流设置…");
        emit videoSettingsChanged();
        return true;
    }

    resetVideoBitrate();
    videoChange_ = VideoChange{std::move(settings)};
    videoMessage_ = tr("正在重新连接以应用画面设置…");
    setPhase(Phase::Starting);
    revokePrivacy();
    emit videoSettingsChanged();
    if (attempt_ == token && phase_ == Phase::Starting && videoChange_ && videoChange_->step == VideoStep::Draining)
        stopPlaybackWorker();
    return true;
}

void SessionSupervisor::finishVideoFormatChange(bool applied, bool fallback, const QString &message)
{
    if (!videoChange_ || videoChange_->step != VideoStep::UpdatingFormat)
        return;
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
        videoMessage_ = message;
    emit videoSettingsApplied(applied);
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
    resetVideoBitrate();
    setPhase(Phase::Starting);
    revokePrivacy();
    emit videoSettingsChanged();
    if (attempt_ == token && phase_ == Phase::Starting && videoChange_ && videoChange_->step == VideoStep::Discarding)
        stopPlaybackWorker();
    return true;
}

bool SessionSupervisor::canKeepApplication() const
{
    const bool mac = platform_ == Stream::RuntimePlatform::MacOS;
    return phase_ == Phase::Streaming && worker_ && !quitsRemoteApp(worker_->arguments()) &&
        (mac || (!videoChange_ && bitrateRequest_.isNull() && privacyAllowsPlaybackReplacement()));
}

bool SessionSupervisor::canChangeRoute() const
{
    return !writingAudioGain_ && !queuedAudioGain_ && !videoChange_ && bitrateRequest_.isNull() &&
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
    emit videoSettingsApplied(false);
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
        requestDisplay(QStringLiteral("list"));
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
    emit videoSettingsApplied(applied);
    emit videoSettingsChanged();
    if (attempt_ == token && phase_ == Phase::Streaming) {
        refreshPrivacyScreen();
        refreshVideoBitrate();
        refreshSessionSafety();
        requestDisplay(QStringLiteral("list"));
    }
}

} // namespace Aurora::Session
