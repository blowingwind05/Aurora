// SPDX-License-Identifier: GPL-3.0-only
#include "SessionSupervisor.h"

namespace Aurora::Session {

QVariantMap SessionSupervisor::sessionSafety() const
{
    return controls_.safety().state();
}

QVariantMap SessionSupervisor::audioGain() const
{
    return controls_.safety().audioGain();
}

void SessionSupervisor::refreshSessionSafety()
{
    controls_.safety().refresh();
}

void SessionSupervisor::requestSessionSafety(const QString &option, bool enabled)
{
    controls_.safety().requestSafety(option, enabled);
}

void SessionSupervisor::requestAudioGain(int gain)
{
    controls_.safety().requestAudioGain(gain);
}

} // namespace Aurora::Session
