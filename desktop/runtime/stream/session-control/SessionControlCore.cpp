// SPDX-License-Identifier: GPL-3.0-only
#include "SessionControlCore.h"
#if defined(Q_OS_MACOS) && defined(AURORA_STREAM_RUNTIME)
#include "../AuroraStreamSessionProtocol.h"
#include <cstdio>
#endif

#include <utility>

namespace Aurora::SessionControl {

SessionControlCore::SessionControlCore(SessionControlTransport &transport, std::function<bool()> restoreVideoFormat,
                                       QObject *parent)
    : QObject(parent), bitrate_(transport),
      display_(transport, [this] { return privacy_.allowsDisplayChanges(); }, std::move(restoreVideoFormat)),
      privacy_(transport, display_), safety_(transport)
{
    bitrate_.setParent(this);
    display_.setParent(this);
    privacy_.setParent(this);
    safety_.setParent(this);
}

bool SessionControlCore::matches(Channel channel, const QUuid &token) const
{
    switch (channel) {
    case Channel::Privacy: return privacy_.matches(token);
    case Channel::Display: return display_.matches(token);
    case Channel::Safety:
    case Channel::AudioGain: return safety_.matches(channel, token);
    case Channel::Bitrate: return bitrate_.matches(token);
    case Channel::Count: break;
    }
    return false;
}

bool SessionControlCore::complete(Channel channel, const QUuid &token, const Stream::Control::Result &result)
{
    if (!matches(channel, token))
        return false;

#if defined(Q_OS_MACOS) && defined(AURORA_STREAM_RUNTIME)
    // The macOS toolbar runs in the child. Report only the completed channel
    // and outcome through its existing stdout protocol, never token or payload.
    std::fprintf(stdout, "%s%d\t%d\n", StreamSession::ControlSummary, int(channel), int(result.status));
    std::fflush(stdout);
#endif
    switch (channel) {
    case Channel::Privacy: privacy_.complete(result); break;
    case Channel::Display: display_.complete(result); break;
    case Channel::Safety: safety_.completeSafety(result); break;
    case Channel::AudioGain: safety_.completeAudioGain(result); break;
    case Channel::Bitrate: bitrate_.complete(result); break;
    case Channel::Count: break;
    }
    return true;
}

bool SessionControlCore::allowsPlaybackReplacement() const
{
    return !display_.blocksPlaybackReplacement();
}

int SessionControlCore::serviceWaitMs(int idleWaitMs) const
{
    if (display_.busy() || privacy_.busy() || safety_.busy() || bitrate_.busy())
        return qMin(idleWaitMs, 16);
    if (!display_.needsService() && !privacy_.needsService() && !safety_.needsService() && !bitrate_.needsService())
        return idleWaitMs;
    for (const auto *timer : findChildren<QTimer *>()) {
        const int remaining = timer->remainingTime();
        if (remaining >= 0)
            idleWaitMs = qMin(idleWaitMs, qMax(1, remaining));
    }
    return idleWaitMs;
}

void SessionControlCore::initializePreferences(const QJsonObject &preferences)
{
    privacy_.initializePreferences(preferences);
    safety_.initializePreferences(preferences);
}

} // namespace Aurora::SessionControl
