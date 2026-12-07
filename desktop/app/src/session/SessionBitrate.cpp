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

void SessionSupervisor::refreshVideoBitrate()
{
    controls_.bitrate().refresh();
}

void SessionSupervisor::finishVideoBitrateChange(bool applied, const QString &message)
{
    if (!videoChange_ || videoChange_->step != VideoStep::UpdatingBitrate)
        return;
    if (applied) {
        view_.preferenceArguments = std::move(videoChange_->requested.preferenceArguments);
        view_.sessionPreferences = std::move(videoChange_->requested.sessionPreferences);
        confirmedVideoSettings_ = view_.sessionPreferences;
    }
    videoMessage_ = message;
    videoChange_.reset();
    emit videoSettingsApplied(applied);
    emit videoSettingsChanged();
}

} // namespace Aurora::Session
