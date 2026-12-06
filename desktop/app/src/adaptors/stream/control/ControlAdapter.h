// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "StreamCommand.h"
#include "ServerInfoClient.h"
#include "../../../../../runtime/stream/AuroraStreamSessionSafety.h"

#include <QDeadlineTimer>
#include <QProcess>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>

namespace aurora::tailscale { class StreamLease; }
namespace Aurora::Stream { class StreamProcess; }

namespace Aurora::Stream::Control {

enum class Operation { Restart, Shutdown, PrivacyStatus, PrivacyOn, PrivacyOff, PrivacyDisplayOff,
                       BitrateStatus, BitrateSet, AppearanceRead, AppearanceSave, AppearanceReset, DisplayControl, SessionSafety };
enum class PrivacyState { Off, On, DisplayOff, Unavailable, Unsupported };
enum class Status {
    Accepted, PrivacyReported, BitrateReported, BitrateApplied, BitrateStale, BitrateBusy,
    BitratePending, BitrateExpired, BitrateRejected, BitrateFailed,
    AppearanceReported, AppearanceRefreshQueued, DisplayReported, InvalidImage, PairingRequired, Unconfirmed, InvalidAuthorization,
    RouteChanged, CapabilityUnavailable, RuntimeUnavailable, RelayProbeFailed, StartFailed,
    WorkerCrashed, TimedOut, Cancelled, OutputLimitExceeded,
    SafetyReported, SafetyUnavailable, SafetyRejected, SafetyFailed, SafetyPending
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

// An active, certificate-pinned public playback supplies its authenticated route.
// Other callers supply a discovery check, with its loopback endpoint for a relay.
struct Authorization
{
    QUuid token;
    Operation operation = Operation::PrivacyStatus;
    QString executable;
    Discovery::StreamHost selected;
    std::optional<Discovery::ServerInfo::CheckResult> revalidated;
    std::optional<Discovery::Endpoint> checkedRelay;
    std::shared_ptr<aurora::tailscale::StreamLease> lease;
    std::function<bool(const QUuid &)> stillCurrent;
    std::optional<BitrateChange> bitrateChange;
    QByteArray certificateSha256;
    QString appearanceFile;
    DisplayChange display;
    QString safetySessionId;
    SessionSafetyAction safetyAction = SessionSafetyAction::Status;
    std::optional<int> audioGain;
};

// Operate on the caller's Qt event-loop thread, shared with any stream lease.
class Adapter final : public QObject
{
    Q_OBJECT

public:
    explicit Adapter(QObject *parent = nullptr);
    ~Adapter() override;

    // One operation at a time. True promises a completion while this object lives.
    // stillCurrent is a read-only predicate on this thread. Revoke via cancel(token).
    bool start(Authorization authorization);
    bool cancel(const QUuid &token);
    bool busy() const { return authorization_.has_value(); }

    enum class PlaybackDispatch { Unavailable, Sent, Failed };
    using PlaybackSender = std::function<PlaybackDispatch(const QUuid &, const QStringList &)>;
    void setPlaybackSender(PlaybackSender sender);
    void playbackReply(const QUuid &token, int exitCode, const QByteArray &output);
    void playbackRetired();

signals:
    void finished(const QUuid &token, const Aurora::Stream::Control::Result &result);

private:
    void begin();
    void launch(const Command &command);
    bool drainOutput();
    void workerFinished(int exitCode, QProcess::ExitStatus exitStatus);
    bool checkCurrent();
    void stop(Status status);
    void finish(Result result);

    QTimer watchdog_{this};
    QDeadlineTimer deadline_;
    QDeadlineTimer relayDeadline_;
    std::optional<Authorization> authorization_;
    std::optional<Status> stopped_;
    std::optional<Command> pairedCommand_;
    StreamProcess *worker_ = nullptr;
    QByteArray output_;
    bool probing_ = false;
    PlaybackSender playbackSender_;
    bool waitingForPlayback_ = false;
};

} // namespace Aurora::Stream::Control

Q_DECLARE_METATYPE(Aurora::Stream::Control::Result)
