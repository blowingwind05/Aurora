// SPDX-License-Identifier: GPL-3.0-only
#include "SessionSupervisor.h"
#include "aurora_video.h"

#include <utility>

namespace Aurora::Session {

QVariantMap SessionSupervisor::videoSettings() const
{
    auto settings = confirmedVideoSettings_.toVariantMap();
    if (platform_ == Stream::RuntimePlatform::Windows) {
        settings.remove("chroma");
        settings.remove("hdr");
        if (confirmedFormat_) {
            settings.insert("videoFormat", confirmedFormat_);
            settings.insert("hdr", aurora_video_format_hdr(confirmedFormat_) ? "on" : "off");
        }
        if (!confirmedChroma_.isEmpty())
            settings.insert("chroma", confirmedChroma_);
    }
    controls_.bitrate().addSettings(settings);
    return settings;
}

QVariantMap SessionSupervisor::controlState() const
{
    const auto settings = videoSettings();
    auto preferences = confirmedVideoSettings_.toVariantMap();
    preferences.remove("chroma");
    preferences.remove("hdr");
    for (const auto *key : {"fps", "bitrate", "chroma", "hdr", "videoFormat"})
        if (settings.contains(key))
            preferences.insert(key, settings.value(key));
    QVariantMap pending;
    if (videoChange_ && phase_ != Phase::Stopping) {
        if (!videoOption_.isEmpty())
            pending.insert(videoOption_, videoChange_->requested.sessionPreferences.value(videoOption_).toVariant());
        if (videoChange_->bitrateAfterFormat)
            pending.insert(QStringLiteral("bitrate"), videoChange_->bitrateAfterFormat);
    }
    const QString error = videoSettingsPending() ? QString() : videoMessage_;
    return {{"preferences", preferences}, {"pendingPreferences", pending},
            {"qualityWritable", canRestartVideo() && (videoChange_ || hasWindowsVideo()) && phase_ != Phase::Stopping},
            {"canConfigureChroma", canConfigureChroma()},
            {"canConfigureHdr", canConfigureHdr()},
            {"videoSettingsPending", videoSettingsPending() && phase_ != Phase::Stopping},
            {"bitratePending", pending.contains("bitrate") || controls_.bitrate().busy() || controls_.bitrate().changing()},
            {"bitrateError", videoOption_ == "bitrate" ? error : QString()},
            {"videoSettingsMessage", error}, {"videoSettingsErrorKey", error.isEmpty() ? QString() : videoOption_},
            {"bitrateMaximum", settings.value("bitrateMaximum")},
            {"adaptiveBitrate", settings.value("adaptiveBitrate", false)},
            {"effectiveBitrateKbps", settings.value("effectiveBitrateKbps", 0)},
            {"liveVideoBitrateLimit", settings.value("liveVideoBitrateLimit")}};
}

void SessionSupervisor::refreshVideoBitrate()
{
    controls_.bitrate().refresh();
}

void SessionSupervisor::finishVideoBitrateChange(bool applied, const QString &message)
{
    if (!videoChange_ || videoChange_->step != VideoStep::UpdatingBitrate)
        return;
    const auto commit = aurora_video_bitrate_result(applied, videoChange_->bitrateAfterFormat);
    if (commit == AURORA_VIDEO_COMMIT_FORMAT) {
        // Commit only the format. The previous confirmed bitrate remains authoritative.
        videoChange_->bitrateAfterFormat = 0;
        videoChange_->step = VideoStep::UpdatingFormat;
        finishVideoFormatChange(true, false, {});
        videoMessage_ = tr("画面已调整，码率未更改。");
        emit videoSettingsChanged();
        return;
    }
    if (commit == AURORA_VIDEO_COMMIT_ALL) {
        view_.launchOptions = std::move(videoChange_->requested.launchOptions);
        view_.sessionPreferences = std::move(videoChange_->requested.sessionPreferences);
        confirmedVideoSettings_ = view_.sessionPreferences;
    }
    videoMessage_ = message;
    videoChange_.reset();
    emit videoSettingsApplied(applied, attempt_);
    emit videoSettingsChanged();
}

} // namespace Aurora::Session
