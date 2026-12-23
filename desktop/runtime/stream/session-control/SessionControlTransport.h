// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "SessionControlTypes.h"

#include <QJsonObject>
#include <QUuid>

namespace Aurora::SessionControl {

enum class Channel { Privacy, Display, Safety, AudioGain, Bitrate, Count };

struct Context
{
    bool streaming = false;
    bool activePlayback = false;
    bool controlsAvailable = false;
    bool displayAvailable = false;
    bool privacyAvailable = false;
    bool privacyDisplayOffAvailable = false;
    bool safetyReadable = false;
    bool safetyFinishAvailable = false;
    bool videoSettingsPending = false;
    bool finishing = false;
    bool liveBitrateSupported = true;
    // Positive authorization only: Windows target, paired interactive playback.
    bool sasAvailable = false;
};

struct Request
{
    QUuid token;
    Stream::Control::Operation operation;
    std::optional<Stream::BitrateChange> bitrate;
    QString appearanceFile;
    Stream::DisplayChange display;
    Stream::SessionSafetyAction safetyAction = Stream::SessionSafetyAction::Status;
    std::optional<int> audioGain;
};

// Use on the session's event-loop thread. An accepted request completes asynchronously
// through SessionControlCore::complete, including after cancellation. One request may
// be in flight per channel. Recheck the token and authorization before dispatch.
class SessionControlTransport
{
public:
    virtual ~SessionControlTransport() = default;
    virtual Context context() const = 0;
    virtual const QJsonObject &preferences() const = 0;
    virtual bool startRequest(Channel channel, const Request &request) = 0;
    virtual void cancelRequest(Channel channel, const QUuid &token) = 0;
    virtual bool sendDisplayCommand(const QByteArray &command) = 0;
    // In-process transports return the actual release result. Pipe transports
    // only confirm that the command was queued and must acknowledge separately.
    virtual bool displayReleaseNeedsReply() const { return false; }
};

} // namespace Aurora::SessionControl
