// SPDX-License-Identifier: GPL-3.0-only
#include "SessionSupervisor.h"

#include <utility>

namespace Aurora::Session {

QVariantMap SessionSupervisor::videoSettings() const
{
    auto settings = confirmedVideoSettings_.toVariantMap();
    controls_.bitrate().addSettings(settings);
    return settings;
}

QVariantMap SessionSupervisor::controlState() const
{
    const auto settings = videoSettings();
    auto preferences = confirmedVideoSettings_.toVariantMap();
    if (settings.contains("bitrate"))
        preferences.insert("bitrate", settings.value("bitrate"));
    QVariantMap pending;
    if (videoChange_ && phase_ != Phase::Stopping) {
        if (!videoOption_.isEmpty())
            pending.insert(videoOption_, videoChange_->requested.sessionPreferences.value(videoOption_).toVariant());
        if (videoChange_->bitrateAfterFormat)
            pending.insert(QStringLiteral("bitrate"), videoChange_->bitrateAfterFormat);
    }
    const QString error = videoSettingsPending() ? QString() : videoMessage_;
    return {{"preferences", preferences}, {"pendingPreferences", pending},
            {"videoSettingsPending", videoSettingsPending() && phase_ != Phase::Stopping},
            {"bitratePending", pending.contains("bitrate") || settings.value("bitratePending").toBool()},
            {"bitrateError", videoOption_ == "bitrate" ? error : QString()},
            {"videoSettingsMessage", error}, {"videoSettingsErrorKey", error.isEmpty() ? QString() : videoOption_},
            {"bitrateMaximum", settings.value("bitrateMaximum")},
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
    if (!applied && videoChange_->bitrateAfterFormat) {
        // The host has already committed the format. Retry the complete request
        // once; a failed replacement restores the untouched previous settings.
        beginVideoReplacement();
        return;
    }
    if (applied) {
        view_.preferenceArguments = std::move(videoChange_->requested.preferenceArguments);
        view_.sessionPreferences = std::move(videoChange_->requested.sessionPreferences);
        confirmedVideoSettings_ = view_.sessionPreferences;
    }
    videoMessage_ = message;
    videoChange_.reset();
    emit videoSettingsApplied(applied, attempt_);
    emit videoSettingsChanged();
}

} // namespace Aurora::Session
