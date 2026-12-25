// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "ControlAdapter.h"
#include "StreamCommand.h"
#include "ServerInfoClient.h"
#include "StreamSurface.h"
#include "EmbeddedStatusClient.h"
#include "SessionControlCore.h"
#include "aurora_video.h"
#include "../../../runtime/stream/AuroraStreamSessionProtocol.h"

#include <QQueue>
#include <QElapsedTimer>
#include <QUuid>
#include <QUrl>
#include <QVariantMap>

#include <array>
#include <cstddef>
#include <variant>

namespace Aurora::Stream { class StreamProcess; }

namespace Aurora::Session {

struct DirectRoute
{
    QHostAddress address;
    quint16 port = 0;
};

struct EmbeddedRoute
{
    QString peerId;
    QHostAddress address;
};

struct SessionCandidate
{
    quint64 generation = 0;
    QString hostId;
    QString deviceName;
    std::variant<DirectRoute, EmbeddedRoute> route;
    QString hostPlatform;
};

struct PreparedSession
{
    QUuid attempt;
    quint64 generation = 0;
    QString executable;
    Stream::Route route;
    bool verifiesHostIdentity = false;
};

// The selected host for this prepared attempt. A public route uses the authenticated
// playback endpoint. Other routes carry the discovery check (and any checked relay).
struct SessionControlRoute
{
    Discovery::StreamHost selected;
    std::optional<Discovery::ServerInfo::CheckResult> revalidated;
    std::optional<Discovery::Endpoint> checkedRelay;
    bool pinnedPlayback = false;
};

// The coordinator issues this for a PreparedSession after current-route and
// existing pairing/trust checks succeed for its exact executable and endpoint.
struct SessionAuthorization
{
    QUuid attempt;
    quint64 generation;
    std::optional<SessionControlRoute> controls;
    QByteArray certificateSha256;
    bool resumeOnly = false;
    QString safetySessionId;
    // Only the interactive desktop coordinator can opt in. Viewer sessions
    // and other callers remain ineligible even when safety reads are allowed.
    bool inputAllowed = false;
};

struct SessionPlaybackSettings
{
    QJsonObject launchOptions;
    QJsonObject sessionPreferences;
};

struct SessionView
{
    QPointer<QWindow> owner;
    QRect viewport;
    bool startFullScreen = false;
    bool suppressSurface = false;
    QJsonObject launchOptions;
    QJsonObject sessionPreferences;
};

enum class SessionEnd { Exited, Cancelled, InvalidCandidate, RuntimeUnavailable, RuntimeProbeFailed,
                        RelayUnavailable, RelayLost, TransportLost, RouteSwitched, AttachmentFailed, SurfaceLost,
                        InvalidLaunch, WorkerStartFailed, WorkerCrashed };

struct SessionResult
{
    SessionEnd reason = SessionEnd::InvalidCandidate;
    std::optional<int> exitCode;
    bool forced = false;
    Stream::CommandError commandError = Stream::CommandError::None;
    aurora::tailscale::StatusError relayError = aurora::tailscale::StatusError::None;
    bool canResumeAfterLoss = false;
};

// One attempt at a time, on the GUI thread shared with the tailnet client.
class SessionSupervisor final : public QObject, private SessionControl::SessionControlTransport
{
    Q_OBJECT
    Q_PROPERTY(Phase phase READ phase NOTIFY phaseChanged)
    Q_PROPERTY(bool videoReady READ videoReady NOTIFY videoReadyChanged)
    Q_PROPERTY(bool fullScreen READ fullScreen NOTIFY fullScreenChanged)
    Q_PROPERTY(QVariantMap connectionMetrics READ connectionMetrics NOTIFY connectionChanged)
    Q_PROPERTY(bool networkPoor READ networkPoor NOTIFY connectionChanged)
    Q_PROPERTY(QVariant privacyScreen READ privacyScreen NOTIFY privacyScreenChanged)
    Q_PROPERTY(QString privacyScreenMessage READ privacyScreenMessage NOTIFY privacyScreenChanged)
    Q_PROPERTY(QVariantMap privacyAppearance READ privacyAppearance NOTIFY privacyAppearanceChanged)
    Q_PROPERTY(QVariantMap sessionSafety READ sessionSafety NOTIFY sessionSafetyChanged)
    Q_PROPERTY(QVariantMap audioGain READ audioGain NOTIFY audioGainChanged)
    Q_PROPERTY(QVariantMap displayState READ displayState NOTIFY displaysChanged)
    Q_PROPERTY(QVariantMap controlState READ controlState NOTIFY videoSettingsChanged)
    Q_PROPERTY(QVariantMap videoSettings READ videoSettings NOTIFY videoSettingsChanged)
    Q_PROPERTY(bool videoSettingsPending READ videoSettingsPending NOTIFY videoSettingsChanged)
    Q_PROPERTY(QString videoSettingsMessage READ videoSettingsMessage NOTIFY videoSettingsChanged)

public:
    enum class Phase { Idle, Probing, OpeningRelay, AwaitingAuthorization, Starting,
                       Connecting, Streaming, Standalone, Stopping };
    Q_ENUM(Phase)

    explicit SessionSupervisor(QString bundledExecutable, aurora::tailscale::EmbeddedStatusClient *tailnet = nullptr,
                               QObject *parent = nullptr);
    SessionSupervisor(QString bundledExecutable, aurora::tailscale::EmbeddedStatusClient *tailnet,
                      QObject *parent, Stream::RuntimePlatform platform);
    ~SessionSupervisor() override;

    // A null token means an attempt is already owned by this supervisor.
    QUuid prepare(SessionCandidate candidate);
    bool openMacWindow(const QString &deviceName);
    void showMacProgress(const QString &message);
    void closeMacStartup();
    // A grant is accepted once, and only for the current prepared attempt.
    bool start(const SessionAuthorization &authorization, SessionView view = {});
    bool cancel(const QUuid &attempt);
    bool sendUnlockWake();
    bool sendUnlockInput(const QByteArray &passwordUtf8, UnlockInputMode mode = UnlockInputMode::Generic);
    quint16 companionPort() const;
    void setSystemKeyMode(const QString &mode);
    void publishCompanionState(const QVariantMap &state);
    const Stream::Route &activeRoute() const { return resolved_; }
    bool canChangeRoute() const;
    bool requestRouteSwitch(const QUuid &attempt);

    Phase phase() const { return phase_; }
    bool videoReady() const
    {
        return platform_ == Stream::RuntimePlatform::MacOS ? phase_ == Phase::Streaming :
            surface_.videoReady() && (!videoSettingsPending() || phase_ == Phase::Streaming);
    }
    bool fullScreen() const;
    QVariantMap connectionMetrics() const { return metrics_; }
    bool networkPoor() const { return networkPoor_; }
    qint64 networkPoorDurationMs() const
    {
        return networkPoorSince_.isValid() ? networkPoorSince_.elapsed() : 0;
    }
    QVariant privacyScreen() const;
    QString privacyScreenMessage() const;
    QVariantMap privacyAppearance() const;
    QVariantMap sessionSafety() const;
    QVariantMap audioGain() const;
    QVariantMap displayState() const;
    QVariantMap videoSettings() const;
    QVariantMap controlState() const;
    bool videoSettingsPending() const { return videoChange_.has_value(); }
    QString videoSettingsMessage() const { return videoMessage_; }
    // True accepts an asynchronous change. Completion follows encoder confirmation or video attachment.
    bool reconfigureVideo(SessionPlaybackSettings settings, const QString &option = {});
    void synchronizePlaybackPreferences(SessionPlaybackSettings settings, const QString &changedOption);
    void denyPlaybackReconfigure();

    Q_INVOKABLE void setViewport(const QRect &viewport, bool suppressed);
    Q_INVOKABLE void setFullScreen(bool enabled);
    Q_INVOKABLE void requestStop();
    Q_INVOKABLE void refreshPrivacyScreen();
    Q_INVOKABLE void refreshSessionSafety();
    Q_INVOKABLE void requestSessionSafety(const QString &option, bool enabled);
    Q_INVOKABLE void requestAudioGain(int gain);
    Q_INVOKABLE void setPrivacyScreen(bool enabled);
    Q_INVOKABLE void setPrivacyMode(const QString &mode);
    Q_INVOKABLE bool requestDisplay(const QString &operation, const QString &id = {});
    Q_INVOKABLE bool requestPrivacyAppearance(const QString &action, const QUrl &image = {});
    Q_INVOKABLE void requestVideoSetting(QString option, QString value);
    Q_INVOKABLE void rememberHostAudio(bool muted);
    Q_INVOKABLE void rememberInputPreference(const QString &option, bool enabled);
    Q_INVOKABLE void refreshVideoBitrate();

signals:
    void macStartupClosed(bool failed);
    void controlResult(const Aurora::Stream::Control::Diagnostic &result);
    void prepared(const Aurora::Session::PreparedSession &session);
    void finished(const QUuid &attempt, quint64 generation, const Aurora::Session::SessionResult &result);
    void routeSwitchDenied(const QUuid &attempt);
    void phaseChanged();
    void videoReadyChanged();
    void initialVideoSize(const QSize &size);
    void unlockInputAcknowledged(bool delivered);
    void unlockWakeAcknowledged(bool delivered);
    void companionUiReady();
    void topBarRevealRequested();
    void manageUnlockPasswordRequested(bool enableAfterSave);
    void playbackActivated();
    void fullScreenChanged();
    void connectionChanged();
    void clientPixelSizeChanged(const QSize &size);
    void privacyScreenChanged();
    void privacyAppearanceChanged();
    void displaysChanged();
    void sessionSafetyChanged();
    void audioGainChanged();
    void videoSettingsChanged();
    void videoSettingsApplied(bool success, const QUuid &attempt);
    void videoSettingRequested(QString option, QString value);
    void playbackReconfigureRequested(const QString &line);
    // The preference owner validates the value and handles persistence.
    void preferenceChangeRequested(const QString &option, const QString &value);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    enum class VideoStep { Draining, Applying, Discarding, Restoring, UpdatingBitrate, UpdatingFormat };
    aurora_playback_stage_t playbackStage() const;
    struct VideoChange
    {
        SessionPlaybackSettings requested;
        VideoStep step = VideoStep::Draining;
        int bitrateAfterFormat = 0;
    };

    void beginPreparation();
    void nextProbe();
    void resolveRoute();
    void publishPrepared();
    void launchPlayback();
    void playbackReady();
    void playbackFailed(SessionResult result);
    void updateVideoChroma();
    bool canConfigureChroma() const;
    bool canConfigureHdr() const;
    bool canChangeFormat() const;
    bool applyVideoSettings(SessionPlaybackSettings settings, bool allowHotFormat);
    bool beginVideoReplacement();
    void finishVideoFormatChange(bool applied, bool fallback, const QString &message);
    void stopPlaybackWorker();
    bool hasWindowsVideo() const;
    bool canKeepApplication() const;
    bool canRestartVideo() const;
    bool canChangeMacPlayback() const;
    bool sendMacSwitchRequest();
    void rejectMacVideoChange(const QString &message);
    void restartVideo(VideoStep step);
    void launchWorker(const Stream::Command &command, bool probing, bool bindSurface);
    bool canSendUnlockCommand() const;
    Stream::Control::Adapter::PlaybackDispatch sendPairedPlaybackControl(const QUuid &token, const QStringList &arguments);
    bool handlePairedPlaybackControlLine(const QByteArray &line);
    void drainOutput();
    void handleLine(QByteArray line);
    void workerFinished(int code, QProcess::ExitStatus status);
    void retireWorker();
    void cancelVideoChange();
    void beginStop(SessionEnd reason);
    void finish(SessionResult result);
    void completeFinish();
    void setPhase(Phase phase);
    bool matchesControlRoute(const SessionControlRoute &route) const;
    bool canUseSessionControls() const;
    bool canQueryPrivacy() const;
    bool canTurnOffPrivacyDisplay() const;
    bool sessionControlBusy() const;
    void initializeControlTransport();
    SessionControl::Context context() const override;
    const QJsonObject &preferences() const override { return view_.sessionPreferences; }
    bool startRequest(SessionControl::Channel channel, const SessionControl::Request &request) override;
    void cancelRequest(SessionControl::Channel channel, const QUuid &token) override;
    bool sendDisplayCommand(const QByteArray &command) override;
    bool displayReleaseNeedsReply() const override { return true; }
    void finishVideoBitrateChange(bool applied, const QString &message);

    const QString executable_;
    const Stream::RuntimePlatform platform_;
    QPointer<aurora::tailscale::EmbeddedStatusClient> tailnet_;
    StreamSurface surface_{this};
    QTimer startupDeadline_{this};
    QTimer stopDeadline_{this};
    // Probes still use worker_ while the window waits for the authorized launch.
    Stream::StreamProcess *macStartup_ = nullptr;
    Stream::StreamProcess *worker_ = nullptr;
    bool quitAfterPlayback_ = false;
    QQueue<Stream::Probe> probes_;
    Stream::Probe currentProbe_ = Stream::Probe::Runtime;
    QByteArray output_;
    bool probing_ = false;
    bool unlockAckPending_ = false;
    bool unlockWakeAckPending_ = false;
    bool companionUiReady_ = false;
    bool verifiesHostIdentity_ = false;
    bool resumeOnly_ = false;
    bool resumeAfterRelayStop_ = false;
    enum class SwitchState { Unavailable, Ready, Requested };
    SwitchState switchState_ = SwitchState::Unavailable;
    bool discardLine_ = false;
    bool forcedStop_ = false;

    QUuid attempt_;
    Phase phase_ = Phase::Idle;
    SessionEnd stopReason_ = SessionEnd::Cancelled;
    SessionCandidate candidate_;
    Stream::Route resolved_;
    quint64 pendingOpen_ = 0;
    std::shared_ptr<aurora::tailscale::StreamLease> lease_;
    std::optional<SessionControlRoute> controlRoute_;
    bool pinnedControlAvailable_ = false;
    bool pairedPlaybackControlAvailable_ = false;
    QString safetySessionId_;
    bool sasAuthorized_ = false;
    bool finishSafetyOnStop_ = false;
    std::array<std::unique_ptr<Stream::Control::Adapter>, static_cast<std::size_t>(SessionControl::Channel::Count)> controlAdapters_;
    SessionControl::SessionControlCore controls_{*this, {}, this};
    std::optional<SessionResult> pendingFinish_;
    SessionView view_;
    std::optional<VideoChange> videoChange_;
    QJsonObject confirmedVideoSettings_;
    QString confirmedChroma_;
    quint32 confirmedFormat_ = 0;
    bool decoderChromaAvailable_ = false;
    bool initialChromaPending_ = false;
    QString videoOption_;
    QString videoMessage_;
    QMetaObject::Connection ownerStateChanged_;
    QMetaObject::Connection ownerDestroyed_;
    Qt::WindowState previousWindowState_ = Qt::WindowNoState;
    QVariantMap metrics_;
    QElapsedTimer networkClock_;
    QSize reportedVideoSize_;
    bool networkPoor_ = false;
    QElapsedTimer networkPoorSince_;
};

} // namespace Aurora::Session

Q_DECLARE_METATYPE(Aurora::Session::PreparedSession)
Q_DECLARE_METATYPE(Aurora::Session::SessionResult)
