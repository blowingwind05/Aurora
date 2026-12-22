// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "StreamCommand.h"
#include "ControlDiagnostic.h"
#include "ServerInfoClient.h"

#include <QDeadlineTimer>
#include <QProcess>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>

namespace aurora::tailscale { class StreamLease; }
namespace Aurora::Stream { class StreamProcess; }

namespace Aurora::Stream::Control {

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
    bool pinnedPlayback = false;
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
    void setPlaybackSender(PlaybackSender sender, std::function<void()> logFailure = {});
    void playbackReply(const QUuid &token, int exitCode, const QByteArray &output);
    void playbackRetired();
    static std::optional<Diagnostic> playbackDiagnostic(const QByteArray &line);

signals:
    void controlResult(const Aurora::Stream::Control::Diagnostic &result);
    void finished(const QUuid &token, const Aurora::Stream::Control::Result &result);

private:
    void begin();
    void launch(const Command &command);
    bool drainOutput();
    void workerFinished(int exitCode, QProcess::ExitStatus exitStatus);
    bool checkCurrent();
    void stop(Status status);
    void finish(Result result, int exitCode = -1, const QByteArray &reply = {});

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
    std::function<void()> logPlaybackFailure_;
    bool waitingForPlayback_ = false;
};

} // namespace Aurora::Stream::Control
