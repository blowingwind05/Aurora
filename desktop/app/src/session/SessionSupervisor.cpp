// SPDX-License-Identifier: GPL-3.0-only
#include "SessionSupervisor.h"
#include "aurora_preferences.h"
#include "aurora_bitrate.h"
#include "LocalSecretStore.h"
#include "ControlAdapter.h"
#include "StreamProcess.h"
#include "../../../runtime/stream/AuroraStreamStartup.h"

#include <QCloseEvent>
#include <QJsonDocument>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QPlatformSurfaceEvent>
#include <QProcessEnvironment>
#include <QThread>

#include <algorithm>
#include <utility>

namespace Aurora::Session {
namespace {

Q_LOGGING_CATEGORY(sessionControlDiag, "aurora.session.control", QtWarningMsg)

constexpr int runtimeDeadlineMs = 4000;
constexpr int videoReadyDeadlineMs = 15000;
constexpr int stopGraceMs = 6000;
constexpr int maxProbeBytes = 256;
constexpr int maxLineBytes = AURORA_CONNECTION_REPORT_LIMIT;

bool parseSample(const QByteArray &line, QVariantMap &metrics, SessionControl::NetworkSample &sample, QSize &videoSize)
{
    aurora_connection_report_t report{};
    if (!aurora_connection_parse(line.constData(), line.size(), &report)) return false;
    sample = report.network;
    if (report.width > 0 && report.height > 0) {
        videoSize = QSize(report.width, report.height);
        metrics.insert("resolution", QStringLiteral("%1 \u00d7 %2").arg(report.width).arg(report.height));
    }
    const QStringList codecs{QStringLiteral("H.264"), QStringLiteral("HEVC"), QStringLiteral("AV1")};
    if (report.codec >= 1 && report.codec <= codecs.size())
        metrics.insert("codec", codecs.at(report.codec - 1));
    if (sample.fpsHundredths > 0)
        metrics.insert("frameRate", QString::number(sample.fpsHundredths / 100.0, 'f', 1) + " FPS");
    if (sample.receivedKbps > 0)
        metrics.insert("bitrate", QString::number(sample.receivedKbps / 1000.0, 'f', 1) + " Mbps");
    if (sample.lossHundredths >= 0 && sample.lossHundredths <= 10000)
        metrics.insert("networkLoss", QString::number(sample.lossHundredths / 100.0, 'f', 1) + '%');
    if (sample.decodeUs >= 0)
        metrics.insert("decodeTime", QString::number(sample.decodeUs / 1000.0, 'f', 1) + " ms");
    if (sample.rttMs > 0)
        metrics.insert("latency", QString::number(sample.rttMs) + " ms");
    return true;
}

} // namespace

SessionSupervisor::SessionSupervisor(QString bundledExecutable, aurora::tailscale::EmbeddedStatusClient *tailnet,
                                     QObject *parent)
    : SessionSupervisor(std::move(bundledExecutable), tailnet, parent, Stream::currentPlatform())
{
}

SessionSupervisor::SessionSupervisor(QString bundledExecutable, aurora::tailscale::EmbeddedStatusClient *tailnet,
                                     QObject *parent, Stream::RuntimePlatform platform)
    : QObject(parent), executable_(std::move(bundledExecutable)), platform_(platform), tailnet_(tailnet)
{
    qRegisterMetaType<PreparedSession>();
    qRegisterMetaType<SessionResult>();
    initializeControlTransport();
    startupDeadline_.setSingleShot(true);
    stopDeadline_.setSingleShot(true);
    startupDeadline_.setTimerType(Qt::PreciseTimer);
    stopDeadline_.setTimerType(Qt::PreciseTimer);
    connect(&startupDeadline_, &QTimer::timeout, this, [this] {
        if (!worker_)
            return;
        if (probing_)
            beginStop(SessionEnd::RuntimeProbeFailed);
        else
            playbackFailed({SessionEnd::WorkerStartFailed});
    });
    connect(&stopDeadline_, &QTimer::timeout, this, [this] {
        if (worker_ && worker_->state() != QProcess::NotRunning) {
            forcedStop_ = true;
            worker_->cancel();
        }
    });
    connect(&surface_, &StreamSurface::fullscreenRequested, this, [this] { setFullScreen(!fullScreen()); });
    connect(&surface_, &StreamSurface::clientPixelSizeChanged, this, &SessionSupervisor::clientPixelSizeChanged);
    connect(&surface_, &StreamSurface::surfaceLost, this, [this] { beginStop(SessionEnd::SurfaceLost); });
    connect(this, &SessionSupervisor::phaseChanged, this, &SessionSupervisor::videoReadyChanged);
    connect(&surface_, &StreamSurface::stateChanged, this, &SessionSupervisor::videoReadyChanged);
    connect(&surface_, &StreamSurface::stateChanged, this, [this] {
        if (surface_.videoReady() && phase_ == Phase::Connecting)
            playbackReady();
        else if (surface_.attachmentFailed() && worker_ && worker_->state() != QProcess::NotRunning)
            playbackFailed({SessionEnd::AttachmentFailed});
    });

    if (!tailnet_)
        return;
    connect(tailnet_, &aurora::tailscale::EmbeddedStatusClient::openFinished, this,
            [this](quint64 generation, quint64 id, const aurora::tailscale::OpenResult &result) {
        if (!pendingOpen_ || pendingOpen_ != id || candidate_.generation != generation)
            return;
        pendingOpen_ = 0;
        if (phase_ == Phase::Stopping) {
            if (result.lease)
                result.lease->close();
            finish({stopReason_});
        } else if (!result.lease || !result.lease->isValid()) {
            finish({SessionEnd::RelayUnavailable, {}, false, Stream::CommandError::None, result.error});
        } else {
            lease_ = result.lease;
            resolved_ = {lease_->address(), lease_->port(), candidate_.hostId, true};
            publishPrepared();
        }
    });
    connect(tailnet_, &aurora::tailscale::EmbeddedStatusClient::leasesInvalidated, this, [this] {
        if (lease_ && !lease_->isValid())
            beginStop(SessionEnd::RelayLost);
    });
    connect(tailnet_, &QObject::destroyed, this, [this] {
        if (pendingOpen_) {
            pendingOpen_ = 0;
            finish({phase_ == Phase::Stopping ? stopReason_ : SessionEnd::RelayUnavailable});
        } else if (lease_) {
            beginStop(SessionEnd::RelayLost);
        }
    });
}

SessionSupervisor::~SessionSupervisor()
{
    closeMacStartup();
    for (auto &adapter : controlAdapters_)
        adapter.reset();
    disconnect(&surface_, nullptr, this, nullptr);
    if (tailnet_) {
        disconnect(tailnet_, nullptr, this, nullptr);
        if (pendingOpen_)
            tailnet_->cancelOpen(pendingOpen_);
    }
    if (worker_) {
        disconnect(worker_, nullptr, this, nullptr);
        surface_.requestStop();
        delete worker_; // StreamProcess reaps the child before the relay is released.
    }
    if (lease_)
        lease_->close();
}

QUuid SessionSupervisor::prepare(SessionCandidate candidate)
{
    Q_ASSERT(thread() == QThread::currentThread());
    if (phase_ != Phase::Idle)
        return {};
    const auto token = QUuid::createUuid();
    attempt_ = token;
    resumeAfterRelayStop_ = false;
    candidate_ = std::move(candidate);
    setPhase(Phase::Probing);
    QTimer::singleShot(0, this, [this, token] {
        if (attempt_ == token && phase_ == Phase::Probing)
            beginPreparation();
    });
    return token;
}

void SessionSupervisor::beginPreparation()
{
    if (candidate_.hostId.trimmed().isEmpty())
        return finish({SessionEnd::InvalidCandidate});

    const QFileInfo program(executable_);
    if (platform_ == Stream::RuntimePlatform::Unsupported || !program.isAbsolute() || !program.isFile()
        || !program.isExecutable() || !Stream::isBundledStreamRuntime(executable_)) {
        return finish({SessionEnd::RuntimeUnavailable});
    }

    if (const auto *embedded = std::get_if<EmbeddedRoute>(&candidate_.route)) {
        if (embedded->peerId.isEmpty() || embedded->address.isNull())
            return finish({SessionEnd::InvalidCandidate});
        if (!tailnet_ || tailnet_->thread() != thread())
            return finish({SessionEnd::RelayUnavailable});
    } else {
        const auto &direct = std::get<DirectRoute>(candidate_.route);
        if (direct.address.isNull() || !direct.port)
            return finish({SessionEnd::InvalidCandidate});
    }

    verifiesHostIdentity_ = false;
    probes_.enqueue(Stream::Probe::HostIdentity);
    if (std::holds_alternative<EmbeddedRoute>(candidate_.route))
        probes_.enqueue(Stream::Probe::GameStreamRelay);
    nextProbe();
}

void SessionSupervisor::nextProbe()
{
    if (probes_.isEmpty())
        return resolveRoute();
    currentProbe_ = probes_.dequeue();
    const auto probe = Stream::makeProbeCommand(executable_, currentProbe_, platform_);
    if (!probe.command)
        return finish({SessionEnd::RuntimeProbeFailed, {}, false, probe.error});
    launchWorker(*probe.command, true, false);
}

void SessionSupervisor::resolveRoute()
{
    if (const auto *direct = std::get_if<DirectRoute>(&candidate_.route)) {
        resolved_ = {direct->address, direct->port, candidate_.hostId, false};
        return publishPrepared();
    }
    const auto &embedded = std::get<EmbeddedRoute>(candidate_.route);
    pendingOpen_ = tailnet_ ? tailnet_->requestOpen(candidate_.generation, embedded.peerId, embedded.address) : 0;
    if (!pendingOpen_)
        return finish({SessionEnd::RelayUnavailable});
    setPhase(Phase::OpeningRelay);
}

void SessionSupervisor::publishPrepared()
{
    const PreparedSession session{attempt_, candidate_.generation, executable_, resolved_, verifiesHostIdentity_};
    setPhase(Phase::AwaitingAuthorization);
    if (attempt_ == session.attempt && phase_ == Phase::AwaitingAuthorization)
        emit prepared(session);
}

bool SessionSupervisor::start(const SessionAuthorization &authorization, SessionView view)
{
    Q_ASSERT(thread() == QThread::currentThread());
    if (phase_ != Phase::AwaitingAuthorization || attempt_ != authorization.attempt
        || candidate_.generation != authorization.generation) {
        return false;
    }

    if ((authorization.resumeOnly || !authorization.certificateSha256.isEmpty()) &&
        (!verifiesHostIdentity_ || authorization.certificateSha256.size() != 32))
        return false;

    resolved_.certificateSha256 = authorization.certificateSha256;
    resumeOnly_ = authorization.resumeOnly;
    safetySessionId_ = authorization.safetySessionId;
    const auto safetyId = safetySessionId_.toLatin1();
    sasAuthorized_ = authorization.inputAllowed && verifiesHostIdentity_ &&
        candidate_.hostPlatform.compare("windows", Qt::CaseInsensitive) == 0 &&
        resolved_.certificateSha256.size() == 32 && aurora_valid_session_hex32(safetyId.constData(), safetyId.size());
    view_ = std::move(view);
    controls_.initializePreferences(view_.sessionPreferences);
    if (platform_ == Stream::RuntimePlatform::MacOS)
        view_.owner.clear();
    if (platform_ == Stream::RuntimePlatform::Windows && authorization.controls && matchesControlRoute(*authorization.controls))
        controlRoute_ = authorization.controls;
    const auto token = attempt_;
    setPhase(Phase::Starting);
    QTimer::singleShot(0, this, [this, token] {
        if (attempt_ == token && phase_ == Phase::Starting)
            launchPlayback();
    });
    return true;
}

void SessionSupervisor::launchPlayback()
{
    if (resolved_.viaEmbeddedTailnet && (!lease_ || !lease_->isValid()))
        return finish({SessionEnd::RelayLost});

    reportedVideoSize_ = {};
    const bool embed = platform_ == Stream::RuntimePlatform::Windows;
    const auto token = attempt_;
    Stream::Request request;
    request.route = resolved_;
    const bool macReplacement = platform_ == Stream::RuntimePlatform::MacOS && videoChange_ &&
        (videoChange_->step == VideoStep::Applying || videoChange_->step == VideoStep::Restoring);
    request.resumeOnly = resumeOnly_ || macReplacement;
    request.safetySessionId = safetySessionId_;
    request.allowSas = sasAuthorized_;
    request.readConnectionDetails = true;
    request.deviceName = candidate_.deviceName;
    if (videoChange_ && videoChange_->step == VideoStep::Applying) {
        request.launchOptions = videoChange_->requested.launchOptions;
        request.sessionPreferences = videoChange_->requested.sessionPreferences;
    } else {
        request.launchOptions = view_.launchOptions;
        request.sessionPreferences = view_.sessionPreferences;
    }
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.remove(StreamSession::SwitchChannel);
    environment.remove(StreamSession::DisplayChannel);
    if (embed)
        environment.insert(StreamSession::DisplayChannel, QStringLiteral("1"));
    if (platform_ == Stream::RuntimePlatform::MacOS && resolved_.certificateSha256.size() == 32)
        environment.insert(StreamSession::SwitchChannel, QStringLiteral("1"));
    if (!environment.contains("AURORA_QT_SESSION"))
        environment.insert("AURORA_QT_SESSION", "1");

    if (embed) {
        if (!view_.owner || view_.owner->thread() != thread())
            return finish({SessionEnd::SurfaceLost});

        if (!videoChange_) {
            previousWindowState_ = view_.owner->windowState() == Qt::WindowMaximized
                ? Qt::WindowMaximized : Qt::WindowNoState;
            view_.owner->installEventFilter(this);
            ownerDestroyed_ = connect(view_.owner, &QObject::destroyed, this,
                                      [this] { beginStop(SessionEnd::SurfaceLost); });
            ownerStateChanged_ = connect(view_.owner, &QWindow::windowStateChanged, this,
                                         [this](Qt::WindowState state) {
                if (state == Qt::WindowNoState || state == Qt::WindowMaximized)
                    previousWindowState_ = state;
                emit fullScreenChanged();
            });
        }
        request.embeddedInvitation = surface_.prepare(view_.owner, view_.viewport);
        if (attempt_ != token || phase_ != Phase::Starting)
            return;
        if (request.embeddedInvitation.isEmpty())
            return playbackFailed({SessionEnd::AttachmentFailed});
        surface_.setViewport(view_.viewport, view_.suppressSurface);
        if (attempt_ != token || phase_ != Phase::Starting)
            return;
    }

    auto command = Stream::makeCommand(executable_, request, platform_, environment);
    if (attempt_ != token || phase_ != Phase::Starting)
        return;
    if (resolved_.viaEmbeddedTailnet && (!lease_ || !lease_->isValid()))
        return finish({SessionEnd::RelayLost});
    if (!command.command)
        return playbackFailed({SessionEnd::InvalidLaunch, {}, false, command.error});
    quitAfterPlayback_ = request.launchOptions.value(QStringLiteral("quit-after")).toString() == QLatin1String("on");
    launchWorker(*command.command, false, embed);
}

void SessionSupervisor::setSystemKeyMode(const QString &mode)
{
    if (mode != "always" && mode != "fullscreen" && mode != "never") return;
    view_.launchOptions.insert("capture-system-keys", mode);
    if (!probing_ && worker_ && worker_->state() != QProcess::NotRunning &&
        phase_ != Phase::Stopping && phase_ != Phase::Idle) {
        worker_->write(QByteArray(StreamSession::SystemKeys) + mode.toLatin1() + '\n');
    }
}

void SessionSupervisor::publishCompanionState(const QVariantMap &state)
{
    const bool adaptive = state.value("adaptiveBitrateEnabled", true).toBool();
    controls_.bitrate().setAdaptiveEnabled(adaptive);
    if (!companionUiReady_ || phase_ != Phase::Streaming || !worker_ || worker_->state() != QProcess::Running)
        return;
    // This worker channel carries only display flags and bounded, non-secret status text.
    QJsonObject fields;
    fields.insert("unlockDialogRevision", state.value("unlockDialogRevision").toInt());
    fields.insert("networkPath", state.value("networkPath").toString().left(32));
    fields.insert("adaptiveBitrateEnabled", adaptive);
    for (const auto *key : {"clipboardEnabled", "autoUnlockEnabled", "hasUnlockPassword"})
        fields.insert(key, state.value(key).toBool());
    fields.insert("fullScreenFloatingBall", state.value("fullScreenFloatingBall", true).toBool());
    fields.insert("fullScreenTopBarReveal", state.value("fullScreenTopBarReveal", true).toBool());
    for (const auto *key : {"floatingBallFeedback", "topBarRevealFeedback", "autoUnlockMessage", "clipboardSyncMessage"})
        fields.insert(key, QString());
    const auto encode = [&fields] {
        return StreamSession::CompanionUiState + QJsonDocument(fields).toJson(QJsonDocument::Compact);
    };
    for (const auto *key : {"floatingBallFeedback", "topBarRevealFeedback", "autoUnlockMessage", "clipboardSyncMessage"}) {
        auto message = state.value(key).toString().left(40);
        fields.insert(key, message);
        while (!message.isEmpty() && encode().size() > StreamSession::PairedControlRequestLimit) {
            message.chop(1);
            if (!message.isEmpty() && message.at(message.size() - 1).isHighSurrogate())
                message.chop(1);
            fields.insert(key, message);
        }
    }
    worker_->write(encode() + '\n');
}

quint16 SessionSupervisor::companionPort() const
{
    if (phase_ != Phase::Streaming || resolved_.certificateSha256.size() != 32)
        return 0;
    if (resolved_.viaEmbeddedTailnet)
        return lease_ && lease_->isValid() && resolved_.address == lease_->address() ? lease_->agentPort() : 0;
    return 43827;
}

bool SessionSupervisor::canSendUnlockCommand() const
{
    return companionPort() && videoReady() && !probing_ && worker_ && worker_->state() == QProcess::Running &&
        worker_->inputChannelMode() == QProcess::ManagedInputChannel;
}

bool SessionSupervisor::sendUnlockWake()
{
    if (unlockWakeAckPending_ || unlockAckPending_ || !canSendUnlockCommand())
        return false;
    const auto frame = QByteArray(StreamSession::UnlockWakeCommand) + '\n';
    unlockWakeAckPending_ = worker_->write(frame) == frame.size();
    return unlockWakeAckPending_;
}

bool SessionSupervisor::sendUnlockInput(const QByteArray &passwordUtf8, UnlockInputMode mode)
{
    if (unlockAckPending_ || unlockWakeAckPending_ || !canSendUnlockCommand() || passwordUtf8.isEmpty() ||
        passwordUtf8.size() > StreamSession::UnlockInputLimit)
        return false;
    const char *prefix = StreamSession::UnlockInputPrefix;
    if (mode == UnlockInputMode::Direct)
        prefix = StreamSession::UnlockDirectInputPrefix;
    else if (mode == UnlockInputMode::WindowsFallback)
        prefix = StreamSession::UnlockWindowsInputPrefix;
    auto encoded = passwordUtf8.toBase64();
    QByteArray frame(prefix);
    frame.reserve(frame.size() + encoded.size() + 1);
    frame.append(encoded).append('\n');
    wipeBytes(encoded);
    const bool sent = worker_->write(frame.constData(), frame.size()) == frame.size();
    wipeBytes(frame);
    unlockAckPending_ = sent;
    return sent;
}

bool SessionSupervisor::openMacWindow(const QString &deviceName)
{
    if (platform_ != Stream::RuntimePlatform::MacOS || macStartup_ || phase_ != Phase::Idle
        || !Stream::isBundledStreamRuntime(executable_) || !QFileInfo(executable_).isExecutable())
        return false;
    auto *child = new Stream::StreamProcess(this);
    macStartup_ = child;
    child->setInputChannelMode(QProcess::ManagedInputChannel);
    const auto closed = [this, child](bool failed) {
        if (child != macStartup_) return;
        macStartup_ = nullptr;
        child->deleteLater();
        emit macStartupClosed(failed);
    };
    connect(child, &QProcess::errorOccurred, this, [closed](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) closed(true);
    });
    connect(child, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [closed](int code, QProcess::ExitStatus status) { closed(code != 0 || status != QProcess::NormalExit); });
    if (!child->launch(Stream::macStartupCommand(executable_, deviceName))) {
        closeMacStartup();
        return false;
    }
    return child == macStartup_;
}

void SessionSupervisor::showMacProgress(const QString &message)
{
    if (macStartup_)
        macStartup_->write(QJsonDocument(QJsonObject{{"progress", message}}).toJson(QJsonDocument::Compact) + '\n');
}

void SessionSupervisor::closeMacStartup()
{
    if (auto *child = std::exchange(macStartup_, nullptr)) {
        disconnect(child, nullptr, this, nullptr);
        child->cancel();
        child->deleteLater();
    }
}

void SessionSupervisor::launchWorker(const Stream::Command &command, bool probing, bool bindSurface)
{
    probing_ = probing;
    decoderChromaAvailable_ = false;
    confirmedChroma_.clear();
    confirmedFormat_ = 0;
    initialChromaPending_ = !probing && platform_ == Stream::RuntimePlatform::Windows;
    if (initialChromaPending_)
        controls_.display().reset();
    unlockAckPending_ = false;
    unlockWakeAckPending_ = false;
    companionUiReady_ = false;
    pinnedControlAvailable_ = false;
    pairedPlaybackControlAvailable_ = false;
    switchState_ = SwitchState::Unavailable;
    output_.clear();
    discardLine_ = false;
    const bool reuseWindow = !probing && macStartup_;
    auto *child = reuseWindow ? std::exchange(macStartup_, nullptr) : new Stream::StreamProcess(this);
    if (reuseWindow)
        disconnect(child, nullptr, this, nullptr);
    else if (!probing && (command.environment.contains(StreamSession::SwitchChannel) ||
                     command.environment.contains(StreamSession::DisplayChannel)))
        child->setInputChannelMode(QProcess::ManagedInputChannel);
    worker_ = child;
    if (bindSurface && !surface_.bindWorker(child))
        return playbackFailed({SessionEnd::AttachmentFailed});

    connect(child, &QProcess::readyReadStandardOutput, this, &SessionSupervisor::drainOutput);
    connect(child, &QProcess::started, this, [this, reuseWindow] {
        if (reuseWindow || probing_ || phase_ != Phase::Starting)
            return;
        startupDeadline_.stop();
        if (videoChange_)
            startupDeadline_.start(videoReadyDeadlineMs);
        setPhase(platform_ == Stream::RuntimePlatform::Windows ? Phase::Connecting : Phase::Standalone);
        // The renderer can become ready during StreamSurface's started handler.
        if (phase_ == Phase::Connecting && surface_.videoReady())
            playbackReady();
        else if (phase_ == Phase::Connecting)
            refreshSessionSafety();
    });
    connect(child, &QProcess::errorOccurred, this, [this, reuseWindow](QProcess::ProcessError error) {
        if (reuseWindow && error == QProcess::WriteError && phase_ == Phase::Starting)
            return playbackFailed({SessionEnd::WorkerStartFailed});
        if (error != QProcess::FailedToStart)
            return;
        if (phase_ == Phase::Stopping || probing_)
            finish({phase_ == Phase::Stopping ? stopReason_ : SessionEnd::RuntimeProbeFailed});
        else
            playbackFailed({SessionEnd::WorkerStartFailed});
    });
    connect(child, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, &SessionSupervisor::workerFinished);

    startupDeadline_.start(runtimeDeadlineMs);
    if (reuseWindow) {
        const auto launch = Stream::startupLaunch(command.arguments.value(2), command.environment);
        if (child->state() == QProcess::NotRunning || child->write(launch) != launch.size()) {
            child->cancel();
            return playbackFailed({SessionEnd::WorkerStartFailed});
        }
        return;
    }
    if (!child->launch(command)) {
        if (probing_)
            finish({SessionEnd::RuntimeProbeFailed});
        else
            playbackFailed({SessionEnd::WorkerStartFailed});
    }
}

Stream::Control::Adapter::PlaybackDispatch SessionSupervisor::sendPairedPlaybackControl(
    const QUuid &token, const QStringList &arguments)
{
    using Dispatch = Stream::Control::Adapter::PlaybackDispatch;
    if (!pairedPlaybackControlAvailable_ || !worker_ || worker_->state() != QProcess::Running ||
        worker_->inputChannelMode() != QProcess::ManagedInputChannel || !canUseSessionControls()) {
        qCInfo(sessionControlDiag) << "sendPairedPlaybackControl unavailable"
            << "ready=" << pairedPlaybackControlAvailable_
            << "canUse=" << canUseSessionControls();
        return Dispatch::Unavailable;
    }
    if (arguments.value(0) == QLatin1String("session-safety") &&
        (safetySessionId_.isEmpty() || arguments.value(3) != safetySessionId_)) {
        qCInfo(sessionControlDiag) << "sendPairedPlaybackControl safety session mismatch";
        return Dispatch::Failed;
    }

    QByteArray frame = StreamSession::PairedControlRequest;
    frame += token.toByteArray(QUuid::WithoutBraces);
    for (const auto &argument : arguments) {
        const auto field = argument.toLatin1();
        if (field.isEmpty() || QString::fromLatin1(field) != argument ||
            std::any_of(field.cbegin(), field.cend(), [](char ch) { return ch < '!' || ch > '~'; }))
            return Dispatch::Failed;
        frame += '\t';
        frame += field;
    }
    if (frame.size() > StreamSession::PairedControlRequestLimit)
        return Dispatch::Failed;
    frame += '\n';
    return worker_->write(frame) == frame.size() ? Dispatch::Sent : Dispatch::Failed;
}

bool SessionSupervisor::handlePairedPlaybackControlLine(const QByteArray &line)
{
    if (line == StreamSession::PairedControlAvailable) {
        pairedPlaybackControlAvailable_ = !probing_ && controlRoute_ && worker_ &&
            worker_->inputChannelMode() == QProcess::ManagedInputChannel &&
            worker_->processEnvironment().contains(StreamSession::DisplayChannel);
        emit sessionSafetyChanged();
        qCInfo(sessionControlDiag) << "PairedControlAvailable"
            << "enabled=" << pairedPlaybackControlAvailable_
            << "hasControlRoute=" << controlRoute_.has_value();
        return true;
    }
    if (!line.startsWith(StreamSession::PairedControlResponse))
        return false;
    if (!pairedPlaybackControlAvailable_ || line.size() > StreamSession::PairedControlResponseLimit)
        return true;

    const auto fields = line.mid(sizeof(StreamSession::PairedControlResponse) - 1).split('\t');
    if (fields.size() != 3)
        return true;
    const auto token = QUuid::fromString(QString::fromLatin1(fields[0]));
    bool validExit = false;
    const int exitCode = fields[1].toInt(&validExit);
    if (token.isNull() || token.toByteArray(QUuid::WithoutBraces) != fields[0] ||
        !validExit || exitCode < 0 || exitCode > 255 || QByteArray::number(exitCode) != fields[1])
        return true;
    const auto output = QByteArray::fromBase64(fields[2]);
    if (output.toBase64() != fields[2])
        return true;
    for (const auto &adapter : controlAdapters_)
        adapter->playbackReply(token, exitCode, output);
    return true;
}

void SessionSupervisor::drainOutput()
{
    auto *source = worker_;
    while (source == worker_ && source && source->bytesAvailable()) {
        const auto chunk = source->readLine(4096);
        if (chunk.isEmpty())
            break;
        if (probing_) {
            if (output_.size() + chunk.size() > maxProbeBytes) {
                beginStop(SessionEnd::RuntimeProbeFailed);
                return;
            }
            output_ += chunk;
            continue;
        }

        const int limit = pairedPlaybackControlAvailable_ ? StreamSession::PairedControlResponseLimit : maxLineBytes;
        if (!discardLine_ && output_.size() + chunk.size() <= limit + 2)
            output_ += chunk;
        else
            discardLine_ = true;
        if (!chunk.endsWith('\n'))
            continue;
        const bool accepted = !std::exchange(discardLine_, false);
        auto line = std::exchange(output_, {});
        if (accepted)
            handleLine(std::move(line));
    }
}

void SessionSupervisor::handleLine(QByteArray line)
{
    if (line.endsWith('\n'))
        line.chop(1);
    if (line.endsWith('\r'))
        line.chop(1);
    if (line.contains('\0') || phase_ == Phase::Stopping)
        return;
    if (platform_ == Stream::RuntimePlatform::MacOS && line.startsWith(StreamSession::ControlSummary)) {
        if (const auto result = Stream::Control::Adapter::playbackDiagnostic(line))
            emit controlResult(*result);
        return;
    }
    if (line == StreamSession::UnlockInputDelivered || line == StreamSession::UnlockInputRejected) {
        if (std::exchange(unlockAckPending_, false))
            emit unlockInputAcknowledged(line == StreamSession::UnlockInputDelivered);
        return;
    }
    if (line == StreamSession::UnlockWakeDelivered || line == StreamSession::UnlockWakeRejected) {
        if (std::exchange(unlockWakeAckPending_, false))
            emit unlockWakeAcknowledged(line == StreamSession::UnlockWakeDelivered);
        return;
    }
    if (platform_ == Stream::RuntimePlatform::Windows && handlePairedPlaybackControlLine(line))
        return;
    if (line.size() > maxLineBytes)
        return;

    if (platform_ == Stream::RuntimePlatform::MacOS && phase_ == Phase::Starting &&
        (line == StreamSession::LaunchAccepted || line == StreamSession::PlaybackReady || line == StreamSession::SwitchReady)) {
        startupDeadline_.stop();
        setPhase(Phase::Standalone);
        if (line == StreamSession::LaunchAccepted) return;
    }
    if (platform_ == Stream::RuntimePlatform::MacOS &&
        line == StreamSession::SwitchDenied && switchState_ == SwitchState::Requested) {
        switchState_ = SwitchState::Ready;
        if (videoChange_ && videoChange_->step == VideoStep::Draining)
            rejectMacVideoChange(tr("当前播放无法安全交接，已保留原设置。"));
        else
            emit routeSwitchDenied(attempt_);
        return;
    }
    if (platform_ == Stream::RuntimePlatform::MacOS && line.startsWith(StreamSession::Reconfigure)) {
        if (line.size() <= AURORA_SETTING_LINE_MAX && canChangeMacPlayback())
            emit playbackReconfigureRequested(QString::fromUtf8(line));
        else
            denyPlaybackReconfigure();
        return;
    }
    if (videoChange_ && (videoChange_->step == VideoStep::Draining || videoChange_->step == VideoStep::Discarding))
        return;

    if (platform_ == Stream::RuntimePlatform::Windows) {
        if (line == StreamSession::PlaybackEnding) {
            // Keep the shell for an in-session video replacement. A terminal
            // playback exit should hide the owner before the child destroys its video.
            if (!videoChange_ && view_.owner && phase_ == Phase::Streaming)
                view_.owner->hide();
            return;
        }
        if (line.startsWith(StreamSession::VideoFormatsAvailable)) {
            const auto fields = line.mid(sizeof(StreamSession::VideoFormatsAvailable) - 1).split(',');
            if (fields.size() != 2 && fields.size() != 3) return;
            const auto actual = fields[0].toUInt();
            const auto mask = fields[1].toUInt();
            if (fields[0] != QByteArray::number(actual) || fields[1] != QByteArray::number(mask) ||
                !aurora_video_base_format(actual) || !(mask & actual))
                return;
            if (!controls_.display().switchActive() && !videoChange_) {
                confirmedFormat_ = actual;
                confirmedChroma_ = QString::number(aurora_video_format_chroma(actual));
            }
            controls_.display().setPresentedVideoFormat(actual);
            const auto hardware = fields.size() == 3 ? fields[2].toUInt() : 0u;
            controls_.display().setVideoFormats(mask, hardware);
            updateVideoChroma();
            return;
        }
        if (line == StreamSession::VideoChromaAvailable) {
            decoderChromaAvailable_ = true;
            updateVideoChroma();
            return;
        }
        if (line == StreamSession::DisplayPaused || line == StreamSession::DisplayPauseDenied) {
            controls_.display().beginPausedDisplaySwitch(line == StreamSession::DisplayPaused);
            return;
        }
        if (line == StreamSession::DisplayReleased || line == StreamSession::DisplayReleaseDenied) {
            controls_.display().confirmDisplayRelease(line == StreamSession::DisplayReleased);
            return;
        }
        if (line == StreamSession::VideoFormatPrepared || line == StreamSession::VideoFormatPrepareDenied) {
            controls_.display().beginPreparedVideoFormat(line == StreamSession::VideoFormatPrepared);
            return;
        }
        if (line == StreamSession::PinnedControlAvailable && controlRoute_ && !controlRoute_->revalidated) {
            if (!std::exchange(pinnedControlAvailable_, true)) {
                refreshPrivacyScreen();
                refreshVideoBitrate();
                refreshSessionSafety();
                controls_.display().discover();
            }
            return;
        }
        if (surface_.handleWorkerLine(worker_, line))
            return;
    }
    if (platform_ == Stream::RuntimePlatform::MacOS) {
        if (phase_ == Phase::Standalone &&
            (line == StreamSession::PlaybackReady || line == StreamSession::SwitchReady)) {
            if (line == StreamSession::SwitchReady && worker_->inputChannelMode() == QProcess::ManagedInputChannel)
                switchState_ = SwitchState::Ready;
            playbackReady();
            return;
        }
    }

    if (platform_ == Stream::RuntimePlatform::Windows && phase_ == Phase::Streaming && line == "aurora-stream-reveal-bar/1") {
        emit topBarRevealRequested();
        return;
    }

    QVariantMap metrics;
    SessionControl::NetworkSample sample;
    const bool awaitingSize = reportedVideoSize_.isEmpty();
    if (parseSample(line, metrics, sample, reportedVideoSize_)) {
        if (awaitingSize && !reportedVideoSize_.isEmpty())
            emit initialVideoSize(reportedVideoSize_);
        const bool poor = sample.poor;
        if (!networkClock_.isValid()) networkClock_.start();
        if (platform_ == Stream::RuntimePlatform::Windows && phase_ == Phase::Streaming &&
            !controls_.display().switchActive() && !controls_.safety().hasPendingAudioGainWrite()) {
            controls_.bitrate().observeNetwork(networkClock_.elapsed(), sample);
        }
        if (metrics != metrics_ || poor != networkPoor_) {
            metrics_ = std::move(metrics);
            if (poor != networkPoor_) {
                if (poor)
                    networkPoorSince_.start();
                else
                    networkPoorSince_.invalidate();
            }
            networkPoor_ = poor;
            emit connectionChanged();
        }
        return;
    }

    if (platform_ == Stream::RuntimePlatform::MacOS) {
        if (line == StreamSession::CompanionUiReady) {
            companionUiReady_ = true;
            emit companionUiReady();
            return;
        }
        if (phase_ == Phase::Streaming && line == StreamSession::PlaybackActivated) {
            emit playbackActivated();
            return;
        }
        if (phase_ == Phase::Streaming && (line == StreamSession::ManageUnlockPassword || line == StreamSession::EnableAfterPasswordSave)) {
            emit manageUnlockPasswordRequested(line == StreamSession::EnableAfterPasswordSave);
            return;
        }
        const QByteArray prefix("aurora-stream-setting/1\t");
        if (line.size() > AURORA_SETTING_LINE_MAX || !line.startsWith(prefix))
            return;
        const auto fields = line.mid(prefix.size()).split('\t');
        if (fields.size() != 2 || fields.last().isEmpty()) return;
        static const QList<QByteArray> desktopOptions{
            "auto-unlock", "lock-on-end",
            "fullscreen-floating-ball", "fullscreen-top-bar-reveal", "adaptive-bitrate"
        };
        const auto *spec = aurora_preference_find(fields.first().constData());
        if (desktopOptions.contains(fields.first()) ||
            (spec && spec->scope != AURORA_PREF_STARTUP && fields.first() != "display-mode"))
            emit preferenceChangeRequested(QString::fromLatin1(fields.first()), QString::fromUtf8(fields.last()));
    }
}

void SessionSupervisor::workerFinished(int code, QProcess::ExitStatus status)
{
    auto *old = worker_;
    if (phase_ != Phase::Stopping && !probing_ &&
        (status != QProcess::NormalExit || (code != 0 && code != StreamSession::RouteSwitched)))
        old->logDiagnosticTail("playback worker exited abnormally");
    drainOutput();
    if (old != worker_)
        return;
    if (phase_ == Phase::Stopping) {
        const auto reason = stopReason_ == SessionEnd::RouteSwitched &&
                (forcedStop_ || status != QProcess::NormalExit || code != 0)
            ? SessionEnd::WorkerStartFailed : stopReason_;
        return finish({reason, code, forcedStop_});
    }

    if (probing_) {
        const bool supported = status == QProcess::NormalExit && Stream::probeSucceeded(currentProbe_, code, output_);
        const bool legacy = currentProbe_ == Stream::Probe::HostIdentity &&
            status == QProcess::NormalExit && code == 2 && output_.trimmed().isEmpty();
        retireWorker();
        if (legacy) {
            probes_.prepend(platform_ == Stream::RuntimePlatform::Windows
                ? Stream::Probe::EmbeddedWindow : Stream::Probe::Runtime);
        } else if (!supported) {
            return finish({SessionEnd::RuntimeProbeFailed, code});
        } else if (currentProbe_ == Stream::Probe::HostIdentity) {
            verifiesHostIdentity_ = true;
        }
        return nextProbe();
    }
    const bool normal = status == QProcess::NormalExit;
    const bool acknowledged = normal && code == StreamSession::RouteSwitched && switchState_ == SwitchState::Requested;
    switch (aurora_playback_exit(playbackStage(), platform_ == Stream::RuntimePlatform::MacOS,
                                acknowledged, normal && code == 0, forcedStop_ || !normal)) {
    case AURORA_PLAY_START_NEW: return restartVideo(VideoStep::Applying);
    case AURORA_PLAY_START_OLD: return restartVideo(VideoStep::Restoring);
    case AURORA_PLAY_DRAIN_FAILED: return finish({SessionEnd::WorkerStartFailed, code, forcedStop_});
    case AURORA_PLAY_HANDOFF: return finish({SessionEnd::RouteSwitched, code});
    default: break;
    }
    if (status == QProcess::NormalExit && code == StreamSession::TransportLost)
        return playbackFailed({SessionEnd::TransportLost, code});
    if (surface_.attachmentFailed())
        return playbackFailed({SessionEnd::AttachmentFailed, code});
    playbackFailed({status == QProcess::NormalExit ? SessionEnd::Exited : SessionEnd::WorkerCrashed, code});
}

bool SessionSupervisor::requestRouteSwitch(const QUuid &attempt)
{
    if (attempt.isNull() || attempt != attempt_ || resolved_.certificateSha256.size() != 32 || !canChangeRoute())
        return false;
    if (platform_ == Stream::RuntimePlatform::Windows) {
        beginStop(SessionEnd::RouteSwitched);
        return true;
    }

    return sendMacSwitchRequest();
}

void SessionSupervisor::denyPlaybackReconfigure()
{
    if (platform_ == Stream::RuntimePlatform::MacOS && phase_ != Phase::Stopping && !probing_ &&
        resolved_.certificateSha256.size() == 32 && worker_ && worker_->state() == QProcess::Running &&
        worker_->inputChannelMode() == QProcess::ManagedInputChannel) {
        worker_->write(StreamSession::ReconfigureDenied, sizeof(StreamSession::ReconfigureDenied) - 1);
    }
}

bool SessionSupervisor::sendMacSwitchRequest()
{
    switchState_ = SwitchState::Requested;
    constexpr qint64 requestBytes = sizeof(StreamSession::SwitchRequest) - 1;
    if (worker_->write(StreamSession::SwitchRequest, requestBytes) == requestBytes)
        return true;
    // Keep the running playback intact if its control pipe is no longer usable.
    switchState_ = SwitchState::Unavailable;
    return false;
}

bool SessionSupervisor::cancel(const QUuid &attempt)
{
    if (attempt.isNull() || attempt != attempt_)
        return false;
    beginStop(SessionEnd::Cancelled);
    return true;
}

void SessionSupervisor::requestStop()
{
    if (controls_.safety().canUseActiveSafetyControls())
        finishSafetyOnStop_ = true;
    beginStop(SessionEnd::Cancelled);
}

void SessionSupervisor::cancelVideoChange()
{
    controls_.bitrate().reset();
    if (videoChange_) {
        videoChange_.reset();
        videoOption_.clear();
        videoMessage_.clear();
        emit videoSettingsApplied(false, attempt_);
        emit videoSettingsChanged();
    }
}

void SessionSupervisor::beginStop(SessionEnd reason)
{
    if (reason == SessionEnd::Cancelled && platform_ == Stream::RuntimePlatform::Windows && view_.owner)
        view_.owner->hide();
    if (phase_ == Phase::Stopping && stopReason_ == SessionEnd::RouteSwitched && reason == SessionEnd::Cancelled)
        stopReason_ = SessionEnd::Cancelled;
    if (phase_ == Phase::Idle || phase_ == Phase::Stopping || pendingFinish_)
        return;
    stopReason_ = reason;
    resumeAfterRelayStop_ = reason == SessionEnd::RelayLost && canKeepApplication();
    startupDeadline_.stop();
    setPhase(Phase::Stopping);
    controls_.privacy().revoke();
    cancelVideoChange();

    if (pendingOpen_ && tailnet_) {
        tailnet_->cancelOpen(pendingOpen_);
    } else if (!worker_ || worker_->state() == QProcess::NotRunning) {
        finish({reason});
    } else if (probing_) {
        worker_->cancel();
    } else {
        stopPlaybackWorker();
    }
}

void SessionSupervisor::stopPlaybackWorker()
{
    startupDeadline_.stop();
    stopDeadline_.start(stopGraceMs);
    if (platform_ == Stream::RuntimePlatform::Windows)
        surface_.requestStop();
    else
        worker_->terminate();
}

void SessionSupervisor::retireWorker()
{
    startupDeadline_.stop();
    stopDeadline_.stop();
    pairedPlaybackControlAvailable_ = false;
    if (auto *child = std::exchange(worker_, nullptr)) {
        disconnect(child, nullptr, this, nullptr);
        child->deleteLater();
    }
    if (platform_ == Stream::RuntimePlatform::Windows) {
        for (const auto &adapter : controlAdapters_)
            adapter->playbackRetired();
    }
}

void SessionSupervisor::finish(SessionResult result)
{
    if (pendingFinish_)
        return;
    result.canResumeAfterLoss = resolved_.certificateSha256.size() == 32 &&
        (result.reason == SessionEnd::RelayLost || result.reason == SessionEnd::TransportLost) &&
        (resumeAfterRelayStop_ || canKeepApplication());
    if (platform_ == Stream::RuntimePlatform::Windows && view_.owner &&
        result.reason != SessionEnd::RouteSwitched && !result.canResumeAfterLoss)
        view_.owner->hide();
    pendingFinish_ = std::move(result);
    retireWorker();
    if (sessionControlBusy())
        setPhase(Phase::Stopping);
    controls_.privacy().revoke();
    controls_.display().reset();
    cancelVideoChange();
    completeFinish();
}

void SessionSupervisor::completeFinish()
{
    if (!pendingFinish_ || sessionControlBusy())
        return;

    // Playback has drained. Keep its authenticated route and lease until this best-effort command completes.
    if (std::exchange(finishSafetyOnStop_, false) && pendingFinish_->reason == SessionEnd::Cancelled &&
        controls_.safety().finishSession()) {
        return;
    }

    const auto token = attempt_;
    const auto generation = candidate_.generation;
    const auto result = *pendingFinish_;
    controls_.privacy().clearRequest();
    controls_.display().clearRequest();
    controlRoute_.reset();
    safetySessionId_.clear();
    sasAuthorized_ = false;
    surface_.requestStop();
    if (lease_) {
        lease_->close();
        lease_.reset();
    }
    probes_.clear();
    output_.clear();
    if (view_.owner)
        view_.owner->removeEventFilter(this);
    disconnect(ownerStateChanged_);
    disconnect(ownerDestroyed_);
    view_ = {};
    previousWindowState_ = Qt::WindowNoState;
    attempt_ = {};
    pendingOpen_ = 0;
    candidate_ = {};
    resolved_ = {};
    forcedStop_ = false;
    metrics_.clear();
    networkPoor_ = false;
    networkPoorSince_.invalidate();
    switchState_ = SwitchState::Unavailable;
    confirmedVideoSettings_ = {};
    confirmedChroma_.clear();
    confirmedFormat_ = 0;
    initialChromaPending_ = decoderChromaAvailable_ = false;
    videoOption_.clear();
    videoMessage_.clear();
    pendingFinish_.reset();
    setPhase(Phase::Idle);
    emit videoSettingsChanged();
    emit fullScreenChanged();
    emit connectionChanged();
    emit finished(token, generation, result);
}

void SessionSupervisor::setPhase(Phase phase)
{
    if (phase_ == phase)
        return;
    const bool wasStreaming = phase_ == Phase::Streaming;
    const bool wasConnecting = phase_ == Phase::Connecting;
    phase_ = phase;
    if (wasStreaming || (wasConnecting && phase_ != Phase::Streaming))
        controls_.safety().revoke();
    emit phaseChanged();
    if (wasStreaming || phase_ == Phase::Streaming) {
        emit sessionSafetyChanged();
        emit audioGainChanged();
    }
    if (phase_ == Phase::Streaming)
        refreshPrivacyScreen();
}

void SessionSupervisor::setViewport(const QRect &viewport, bool suppressed)
{
    view_.viewport = viewport;
    view_.suppressSurface = suppressed;
    surface_.setViewport(viewport, suppressed);
}

bool SessionSupervisor::fullScreen() const
{
    return view_.owner && view_.owner->windowState() == Qt::WindowFullScreen;
}

void SessionSupervisor::setFullScreen(bool enabled)
{
    if (phase_ != Phase::Streaming || !view_.owner || fullScreen() == enabled)
        return;
    view_.owner->setWindowState(enabled ? Qt::WindowFullScreen : previousWindowState_);
}

bool SessionSupervisor::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == view_.owner && videoChange_ && event->type() == QEvent::PlatformSurface &&
        static_cast<QPlatformSurfaceEvent *>(event)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed) {
        beginStop(SessionEnd::SurfaceLost);
    }
    if (watched == view_.owner && event->type() == QEvent::Close && phase_ != Phase::Idle) {
        static_cast<QCloseEvent *>(event)->ignore();
        requestStop();
        return true;
    }
    return QObject::eventFilter(watched, event);
}

} // namespace Aurora::Session
