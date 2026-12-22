// SPDX-License-Identifier: GPL-3.0-only
#include "SessionSupervisor.h"

#include "ControlAdapter.h"
#include "StreamProcess.h"
#include "../../../runtime/stream/AuroraStreamOptions.h"
#include "aurora_video.h"
#include "aurora_preferences.h"

#include <QThread>

#include <algorithm>
#include <utility>

namespace Aurora::Session {

static QByteArray videoOptionKey(const QString &option)
{
    // Keep QString's exact comparison semantics at the C string boundary.
    return option.contains(QChar::Null) ? QByteArray() : option.toUtf8();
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

    const auto actualBitrate = confirmedVideoSettings_.value(QStringLiteral("bitrate"));
    view_.launchOptions = std::move(settings.launchOptions);
    view_.sessionPreferences = std::move(settings.sessionPreferences);
    confirmedVideoSettings_ = view_.sessionPreferences;
    if (changedOption != QLatin1String("bitrate") && !actualBitrate.isUndefined())
        confirmedVideoSettings_.insert(QStringLiteral("bitrate"), actualBitrate);
    emit videoSettingsChanged();
}

bool SessionSupervisor::canChangeFormat() const
{
    if (!hasWindowsVideo() || !canUseSessionControls() || videoChange_ ||
        controls_.display().blocksPlaybackReplacement() || controls_.bitrate().changing())
        return false;
    const auto state = displayState();
    return state.value("canConfigure").toBool() && state.value("status") == "ok" &&
        !state.contains("pendingDisplayId") && !state.value("switchUnconfirmed").toBool() &&
        AuroraDisplayControls::videoFormat(state).valid();
}

bool SessionSupervisor::canConfigureChroma() const
{
    if (!canChangeFormat()) return false;
    const auto state = displayState();
    if (!state.contains("videoFormats"))
        return decoderChromaAvailable_ && state.value("canConfigureChroma").toBool() && state.contains("videoChroma");
    const auto actual = state.value("videoFormat").toUInt();
    return actual && AuroraDisplayControls::pickFormat(controls_.display().availableVideoFormats(), actual,
        aurora_video_format_hdr(actual), aurora_video_format_chroma(actual) == 444 ? 420 : 444, false);
}

bool SessionSupervisor::canConfigureHdr() const
{
    if (!canChangeFormat()) return false;
    const auto actual = displayState().value("videoFormat").toUInt();
    return actual && AuroraDisplayControls::pickFormat(controls_.display().availableVideoFormats(), actual,
        !aurora_video_format_hdr(actual), aurora_video_format_chroma(actual), true);
}

void SessionSupervisor::updateVideoChroma()
{
    if (!hasWindowsVideo() || controls_.display().switchActive())
        return;
    const auto state = displayState();
    if (state.value("status") == "ok" && !state.contains("pendingDisplayId") &&
        !state.value("switchUnconfirmed").toBool() && state.contains("videoChroma")) {
        confirmedChroma_ = state.value("videoChroma").toString();
        if (state.contains("videoFormat") && confirmedFormat_) {
            // The worker reports the VF of the presented frame. A list reply
            // alone cannot promote a speculative host format.
            confirmedChroma_ = QString::number(aurora_video_format_chroma(confirmedFormat_));
        }
    }
    if (initialChromaPending_ && canChangeFormat() &&
        (controls_.display().availableVideoFormats() || canConfigureChroma())) {
        initialChromaPending_ = false;
        const auto saved = view_.sessionPreferences.value("chroma").toString();
        const auto hdr = view_.sessionPreferences.value("hdr").toString();
        const bool changeHdr = (hdr == "on" || hdr == "off") && confirmedFormat_ &&
            (hdr == "on") != aurora_video_format_hdr(confirmedFormat_) && canConfigureHdr();
        const bool changeChroma = (saved == "420" || saved == "444") && saved != confirmedChroma_ && canConfigureChroma();
        if (changeHdr || changeChroma) {
            reconfigureVideo({view_.launchOptions, view_.sessionPreferences}, changeHdr ? "hdr" : "chroma");
            return;
        }
    }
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
    if (!Stream::validLaunchOptions(settings.launchOptions))
        return reject(tr("无法应用这组画面设置。"));

    auto previous = confirmedVideoSettings_.toVariantMap();
    auto replacement = settings.sessionPreferences.toVariantMap();
    if (videoOption_.isEmpty()) {
        for (const auto *key : {"hdr", "chroma", "resolution", "fps", "bitrate", "audio-config", "audio-on-host", "absolute-mouse"}) {
            if (replacement.value(key) != previous.value(key)) {
                videoOption_ = QString::fromLatin1(key);
                break;
            }
        }
    }
    const bool sampling = videoOption_ == "chroma" || videoOption_ == "hdr";
    if (sampling) {
        initialChromaPending_ = false;
        if (!allowHotFormat || !(videoOption_ == "hdr" ? canConfigureHdr() : canConfigureChroma()))
            return reject(tr("当前会话不支持这组画面格式。"));
    }
    const int requestedKbps = replacement.take(QStringLiteral("bitrate")).toInt();
    const int savedKbps = previous.take(QStringLiteral("bitrate")).toInt();
    const auto changePlan = aurora_video_change_plan_build(
        platform_ == Stream::RuntimePlatform::Windows, allowHotFormat, previous == replacement,
        requestedKbps, savedKbps, controls_.bitrate().liveLimitKbps());
    if (!sampling && changePlan.try_bitrate) {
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

    if (changePlan.try_format && (!sampling || requestedKbps == savedKbps)) {
        if (const auto plan = controls_.display().planVideoFormat(previous, replacement, reportedVideoSize_, videoOption_)) {
            const auto action = aurora_video_format_action(plan->alreadyCurrent, canUseSessionControls(),
                controls_.bitrate().changing(), controls_.privacy().allowsDisplayChanges(),
                controls_.display().blocksPlaybackReplacement());
            if (action == AURORA_VIDEO_FORMAT_BLOCKED)
                return reject(tr("当前无法热切换画面，请等待会话操作完成。"));
            videoChange_ = VideoChange{std::move(settings), VideoStep::UpdatingFormat, changePlan.bitrate_after_format};
            if (action == AURORA_VIDEO_FORMAT_CURRENT) {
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

    // Only an explicit playback preference can replace a worker.
    const auto *spec = aurora_preference_find(videoOptionKey(videoOption_).constData());
    if (!spec || spec->scope != AURORA_PREF_PLAYBACK)
        return reject(tr("无法切换画面设置，已保留原画面。"));
    const auto action = aurora_video_replacement_action(videoOptionKey(videoOption_).constData(),
        platform_ == Stream::RuntimePlatform::MacOS, worker_ && quitAfterPlayback_,
        controls_.allowsPlaybackReplacement(), settings.launchOptions.value(QStringLiteral("quit-after")).toString() == QLatin1String("on"), controls_.safety().hasPendingAudioGainWrite());
    switch (action) {
    case AURORA_VIDEO_KEEP_CURRENT:
        return reject(tr("当前会话无法应用这项画质设置，已保留原画面。"));
    case AURORA_VIDEO_QUITS_APP:
        return reject(tr("停止串流会退出远端应用，当前会话无法更改画面设置。"));
    case AURORA_VIDEO_DISPLAY_BUSY:
        return reject(tr("请等待当前显示器操作完成，再更改画面设置。"));
    case AURORA_VIDEO_INVALID_ARGUMENTS:
        return reject(tr("无法应用这组画面设置。"));
    case AURORA_VIDEO_AUDIO_PENDING:
        return reject(tr("采集音量调整尚未确认，请稍后重试画质设置。"));
    case AURORA_VIDEO_HANDOFF:
        if (!sendMacSwitchRequest())
            return reject(tr("当前播放无法安全交接，已保留原设置。"));

        // The child checks its own privacy state. Keep the active phase until it exits.
        videoChange_ = VideoChange{std::move(settings)};
        videoMessage_.clear();
        emit videoSettingsChanged();
        return true;
    case AURORA_VIDEO_REPLACE:
        videoChange_ = VideoChange{std::move(settings)};
        return beginVideoReplacement();
    default:
        Q_UNREACHABLE();
    }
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
    const auto result = aurora_video_format_result(applied, fallback, !message.isEmpty(),
        videoOptionKey(videoOption_).constData(), controls_.display().state().value("videoFps").toInt(),
        videoChange_->bitrateAfterFormat);
    if (result.effective_fps)
        videoChange_->requested.sessionPreferences.insert("fps", QString::number(result.effective_fps));
    if (result.commit == AURORA_VIDEO_REQUEST_BITRATE) {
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
    if (result.commit == AURORA_VIDEO_COMMIT_FORMAT) {
        if (videoOption_ == "chroma" || videoOption_ == "hdr") {
            const auto state = controls_.display().state();
            confirmedChroma_ = state.value("videoChroma").toString();
            if (state.contains("videoFormat"))
                confirmedFormat_ = state.value("videoFormat").toUInt();
        }
        const auto actualBitrate = confirmedVideoSettings_.value(QStringLiteral("bitrate"));
        view_.launchOptions = std::move(settings.launchOptions);
        view_.sessionPreferences = std::move(settings.sessionPreferences);
        confirmedVideoSettings_ = view_.sessionPreferences;
        if (!actualBitrate.isUndefined())
            confirmedVideoSettings_.insert(QStringLiteral("bitrate"), actualBitrate);
    }
    videoMessage_ = applied ? QString() : (result.default_error
        ? tr("画质调整未生效，已保留原设置。") : message);
    emit videoSettingsApplied(applied, attempt_);
    emit videoSettingsChanged();
}

bool SessionSupervisor::canKeepApplication() const
{
    const bool mac = platform_ == Stream::RuntimePlatform::MacOS;
    return phase_ == Phase::Streaming && worker_ && !quitAfterPlayback_ &&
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

aurora_playback_stage_t SessionSupervisor::playbackStage() const
{
    if (!videoChange_) return AURORA_PLAY_NORMAL;
    switch (videoChange_->step) {
    case VideoStep::Draining: return AURORA_PLAY_DRAIN;
    case VideoStep::Applying: return AURORA_PLAY_APPLY;
    case VideoStep::Discarding: return AURORA_PLAY_DISCARD;
    case VideoStep::Restoring: return AURORA_PLAY_RESTORE;
    default: return AURORA_PLAY_NORMAL;
    }
}

void SessionSupervisor::playbackFailed(SessionResult result)
{
    const bool running = worker_ && worker_->state() != QProcess::NotRunning;
    switch (aurora_playback_failure(playbackStage(), platform_ == Stream::RuntimePlatform::MacOS,
                                   running, phase_ != Phase::Stopping && canRestartVideo())) {
    case AURORA_PLAY_WAIT:
        videoMessage_ = tr("串流组件尚未确认播放状态。");
        emit videoSettingsChanged();
        return;
    case AURORA_PLAY_STOP_NEW:
        videoChange_->step = VideoStep::Discarding;
        return stopPlaybackWorker();
    case AURORA_PLAY_START_OLD: return restartVideo(VideoStep::Restoring);
    case AURORA_PLAY_STOP: return beginStop(result.reason);
    default: return finish(result);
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
        view_.launchOptions = std::move(videoChange_->requested.launchOptions);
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
