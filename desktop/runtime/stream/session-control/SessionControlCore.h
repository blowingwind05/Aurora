// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "BitrateSessionController.h"
#include "DisplaySessionController.h"
#include "PrivacySessionController.h"
#include "SafetySessionController.h"

namespace Aurora::SessionControl {

class SessionControlCore final : public QObject
{
public:
    explicit SessionControlCore(SessionControlTransport &transport, std::function<bool()> restoreVideoFormat = {},
                                QObject *parent = nullptr);
    bool matches(Channel channel, const QUuid &token) const;
    bool complete(Channel channel, const QUuid &token, const Stream::Control::Result &result);
    bool allowsPlaybackReplacement() const;
    // Bound an external event loop's sleep without polling idle timers at frame rate.
    int serviceWaitMs(int idleWaitMs) const;
    void initializePreferences(const QJsonObject &preferences);

    BitrateSessionController &bitrate() { return bitrate_; }
    const BitrateSessionController &bitrate() const { return bitrate_; }
    DisplaySessionController &display() { return display_; }
    const DisplaySessionController &display() const { return display_; }
    PrivacySessionController &privacy() { return privacy_; }
    const PrivacySessionController &privacy() const { return privacy_; }
    SafetySessionController &safety() { return safety_; }
    const SafetySessionController &safety() const { return safety_; }

private:
    BitrateSessionController bitrate_;
    DisplaySessionController display_;
    PrivacySessionController privacy_;
    SafetySessionController safety_;
};

} // namespace Aurora::SessionControl
