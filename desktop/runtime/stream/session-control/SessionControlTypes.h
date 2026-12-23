// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "../AuroraStreamSessionSafety.h"

#include <QByteArray>
#include <QMetaType>
#include <QString>

#include <optional>

namespace Aurora::Stream {

struct BitrateChange
{
    QString session;
    int kbps;
    quint32 revision;
};

struct DisplayChange
{
    QString operation;
    quint32 id = 0;
    quint32 createRequest = 0;
    int width = 0;
    int height = 0;
    int fps = 0;
    int chroma = 0;
    quint32 format = 0;
};

enum class SessionSafetyAction { Status, MuteOn, MuteOff, RestoreOn, RestoreOff, LockOn, LockOff, Finish, GainStatus, GainSet, Sas };

namespace Control {

enum class Operation { Restart, Shutdown, PrivacyStatus, PrivacyOn, PrivacyOff, PrivacyDisplayOff,
                       BitrateStatus, BitrateSet, AppearanceRead, AppearanceSave, AppearanceReset, DisplayControl, SessionSafety };
enum class PrivacyState { Off, On, DisplayOff, Unavailable, Unsupported };
enum class Status {
    Accepted, PrivacyReported, BitrateReported, BitrateApplied, BitrateStale, BitrateBusy,
    BitratePending, BitrateExpired, BitrateRejected, BitrateFailed,
    AppearanceReported, AppearanceRefreshQueued, DisplayReported, InvalidImage, PairingRequired, Unconfirmed, InvalidAuthorization,
    RouteChanged, CapabilityUnavailable, RuntimeUnavailable, RelayProbeFailed, StartFailed,
    WorkerCrashed, TimedOut, Cancelled, OutputLimitExceeded,
    SafetyReported, SafetyUnavailable, SafetyRejected, SafetyFailed, SafetyPending, SafetyPolicyDisabled
};

struct VideoBitrate
{
    QString session;
    int requestedKbps;
    int encoderKbps;
    int maxRequestedKbps;
    quint32 revision;
};

using SessionSafetyState = StreamSession::SafetyState;

struct Result
{
    Status status = Status::InvalidAuthorization;
    std::optional<PrivacyState> privacy;
    std::optional<VideoBitrate> bitrate;
    QByteArray appearanceImage;
    QByteArray displaySnapshot;
    std::optional<SessionSafetyState> safety;
    std::optional<int> audioGain;
};

} // namespace Control
} // namespace Aurora::Stream

Q_DECLARE_METATYPE(Aurora::Stream::Control::Result)
