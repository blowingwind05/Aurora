// SPDX-License-Identifier: GPL-3.0-only
#include "ControlAdapter.h"

#include "ClientProtocol.h"

#include "EmbeddedStatusClient.h"
#include "StreamProcess.h"
#include "../../../../../runtime/stream/AuroraStreamSessionProtocol.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QThread>
#include <QtEndian>

#include <utility>

namespace Aurora::Stream::Control {
namespace {

Q_LOGGING_CATEGORY(controlDiagnostics, "aurora.stream.control", QtWarningMsg)

// Worker output can contain session tokens, artwork or host-provided text.
// Emit only fixed labels for recognized outcomes.
const char *replyDetail(const Result &result, int exitCode, const QByteArray &output)
{
    if (result.safety)
        return result.safety->starting ? "starting" : "confirmed";
    if (result.audioGain)
        return "gain";
    if (exitCode == 4) {
        if (output.endsWith("host certificate did not match.")) return "certificate mismatch";
        if (output.endsWith("could not confirm the paired control endpoint.")) return "endpoint unconfirmed";
        if (output.endsWith("request was not accepted by the host.")) return "host rejected request";
        if (output.endsWith("request failed or the host is unavailable.")) return "network request failed";
    }
    return output.isEmpty() ? "empty" : "received";
}

const char *operationName(Operation operation)
{
    switch (operation) {
    case Operation::Restart: return "Restart";
    case Operation::Shutdown: return "Shutdown";
    case Operation::PrivacyStatus: return "PrivacyStatus";
    case Operation::PrivacyOn: return "PrivacyOn";
    case Operation::PrivacyOff: return "PrivacyOff";
    case Operation::PrivacyDisplayOff: return "PrivacyDisplayOff";
    case Operation::AppearanceRead: return "AppearanceRead";
    case Operation::AppearanceSave: return "AppearanceSave";
    case Operation::AppearanceReset: return "AppearanceReset";
    case Operation::BitrateStatus: return "BitrateStatus";
    case Operation::BitrateSet: return "BitrateSet";
    case Operation::DisplayControl: return "DisplayControl";
    case Operation::SessionSafety: return "SessionSafety";
    }
    return "Unknown";
}

const char *statusName(Status status)
{
    switch (status) {
    case Status::Accepted: return "Accepted";
    case Status::PrivacyReported: return "PrivacyReported";
    case Status::AppearanceReported: return "AppearanceReported";
    case Status::AppearanceRefreshQueued: return "AppearanceRefreshQueued";
    case Status::BitrateReported: return "BitrateReported";
    case Status::BitrateApplied: return "BitrateApplied";
    case Status::BitrateStale: return "BitrateStale";
    case Status::BitrateBusy: return "BitrateBusy";
    case Status::BitratePending: return "BitratePending";
    case Status::BitrateExpired: return "BitrateExpired";
    case Status::BitrateRejected: return "BitrateRejected";
    case Status::BitrateFailed: return "BitrateFailed";
    case Status::DisplayReported: return "DisplayReported";
    case Status::SafetyReported: return "SafetyReported";
    case Status::SafetyUnavailable: return "SafetyUnavailable";
    case Status::SafetyRejected: return "SafetyRejected";
    case Status::SafetyFailed: return "SafetyFailed";
    case Status::SafetyPending: return "SafetyPending";
    case Status::CapabilityUnavailable: return "CapabilityUnavailable";
    case Status::InvalidAuthorization: return "InvalidAuthorization";
    case Status::InvalidImage: return "InvalidImage";
    case Status::RouteChanged: return "RouteChanged";
    case Status::RuntimeUnavailable: return "RuntimeUnavailable";
    case Status::PairingRequired: return "PairingRequired";
    case Status::RelayProbeFailed: return "RelayProbeFailed";
    case Status::StartFailed: return "StartFailed";
    case Status::TimedOut: return "TimedOut";
    case Status::WorkerCrashed: return "WorkerCrashed";
    case Status::OutputLimitExceeded: return "OutputLimitExceeded";
    case Status::Unconfirmed: return "Unconfirmed";
    case Status::Cancelled: return "Cancelled";
    }
    return "Unknown";
}

constexpr int powerTimeoutMs = 12000;
constexpr int privacyTimeoutMs = 8000;
constexpr int privacyStatusTimeoutMs = 4000;
constexpr int safetyTimeoutMs = 2000;
constexpr int safetyFinishTimeoutMs = 1500;
constexpr int relayProbeTimeoutMs = 4000;
constexpr int maxOutputBytes = 1024;
constexpr int maxDisplayOutput = StreamSession::DisplaySnapshotMaxBytes + 2;
constexpr int maxAppearanceBytes = 8 * 1024 * 1024;
constexpr int maxAppearanceOutput = ((maxAppearanceBytes + 2) / 3) * 4 + 8;
constexpr int appearanceTimeoutMs = 20000;

bool isPower(Operation operation)
{
    return operation == Operation::Restart || operation == Operation::Shutdown;
}

bool warrantsDiagnostics(const Result &result)
{
    switch (result.status) {
    case Status::Accepted:
    case Status::AppearanceReported:
    case Status::AppearanceRefreshQueued:
    case Status::BitrateApplied:
    case Status::BitrateReported:
    case Status::BitratePending:
    case Status::Cancelled:
    case Status::SafetyPending:
    case Status::SafetyReported:
        return false;
    case Status::PrivacyReported:
        return result.privacy == PrivacyState::Unavailable || result.privacy == PrivacyState::Unsupported;
    case Status::DisplayReported:
        // The host's display snapshot can carry a rejected operation.
        return QJsonDocument::fromJson(result.displaySnapshot).object().value(QStringLiteral("status")).toString() !=
            QLatin1String("ok");
    default:
        return true;
    }
}

bool isBitrate(Operation operation)
{
    return operation == Operation::BitrateStatus || operation == Operation::BitrateSet;
}

bool isAppearance(Operation operation)
{
    return operation == Operation::AppearanceRead || operation == Operation::AppearanceSave ||
           operation == Operation::AppearanceReset;
}

bool canUsePlayback(const Authorization &grant)
{
    switch (grant.operation) {
    case Operation::PrivacyStatus:
    case Operation::PrivacyOn:
    case Operation::PrivacyOff:
    case Operation::PrivacyDisplayOff:
    case Operation::BitrateStatus:
    case Operation::BitrateSet:
    case Operation::DisplayControl:
        return true;
    case Operation::SessionSafety:
        return grant.safetyAction != SessionSafetyAction::Finish;
    default:
        return false;
    }
}

std::optional<Stream::Operation> moonlightOperation(Operation operation)
{
    switch (operation) {
    case Operation::Restart: return Stream::Operation::Restart;
    case Operation::Shutdown: return Stream::Operation::Shutdown;
    case Operation::PrivacyStatus: return Stream::Operation::PrivacyStatus;
    case Operation::PrivacyOn: return Stream::Operation::PrivacyOn;
    case Operation::PrivacyOff: return Stream::Operation::PrivacyOff;
    case Operation::PrivacyDisplayOff: return Stream::Operation::PrivacyDisplayOff;
    case Operation::BitrateStatus: return Stream::Operation::BitrateStatus;
    case Operation::BitrateSet: return Stream::Operation::BitrateSet;
    case Operation::AppearanceRead: return Stream::Operation::AppearanceRead;
    case Operation::AppearanceSave: return Stream::Operation::AppearanceSave;
    case Operation::AppearanceReset: return Stream::Operation::AppearanceReset;
    case Operation::DisplayControl: return Stream::Operation::DisplayControl;
    case Operation::SessionSafety: return Stream::Operation::SessionSafety;
    }
    return std::nullopt;
}

bool sameEndpoint(const Discovery::Endpoint &a, const Discovery::Endpoint &b)
{
    return a.port == b.port && a.address.protocol() == b.address.protocol() &&
        a.address.scopeId() == b.address.scopeId() && a.address == b.address;
}

Result parseBitrateResult(const Authorization &grant, const QByteArray &response)
{
    if (response == "unsupported")
        return {Status::CapabilityUnavailable};
    if (response == "stale")
        return {Status::BitrateStale};
    if (response == "busy")
        return {Status::BitrateBusy};
    if (response == "pending")
        return {Status::BitratePending};
    if (response == "expired")
        return {Status::BitrateExpired};
    if (response == "rejected")
        return {Status::BitrateRejected};
    if (response == "failed")
        return {Status::BitrateFailed};

    const bool setting = grant.operation == Operation::BitrateSet;
    AuroraBitrate::Request request;
    if (setting) {
        if (!grant.bitrateChange)
            return {Status::Unconfirmed};
        const auto &change = *grant.bitrateChange;
        request = {change.session.toLatin1(), QByteArray::number(change.kbps), change.revision};
    }
    AuroraBitrate::Confirmation reply;
    if (!AuroraBitrate::parseConfirmation(request, response, reply))
        return {Status::Unconfirmed};

    return {setting ? Status::BitrateApplied : Status::BitrateReported, {},
            VideoBitrate{QString::fromLatin1(reply.session), reply.requestedKbps, reply.encoderKbps,
                         reply.maximumKbps, reply.revision}};
}

Result parseAppearanceResult(Operation operation, const QByteArray &response)
{
    constexpr char binaryImage[] = "png\n";
    QByteArray encoded;
    QByteArray png;
    if (operation == Operation::AppearanceRead && response.startsWith(binaryImage)) {
        png = response.mid(sizeof(binaryImage) - 1);
    } else {
        const auto text = response.trimmed();
        if (text == "unsupported")
            return {Status::CapabilityUnavailable};
        if (operation != Operation::AppearanceRead) {
            if (text == "saved-live") return {Status::AppearanceRefreshQueued};
            return {text == "saved" ? Status::Accepted : Status::Unconfirmed};
        }
        if (text == "default")
            return {Status::AppearanceReported};
        if (!text.startsWith("image="))
            return {Status::Unconfirmed};

        encoded = text.mid(6);
        png = QByteArray::fromBase64(encoded);
        if (encoded != png.toBase64())
            return {Status::InvalidImage};
    }
    if (png.size() < 33 || png.size() > maxAppearanceBytes ||
        !png.startsWith(QByteArray::fromHex("89504e470d0a1a0a0000000d49484452")))
        return {Status::InvalidImage};
    const auto width = qFromBigEndian<quint32>(png.constData() + 16);
    const auto height = qFromBigEndian<quint32>(png.constData() + 20);
    if (!width || !height || width > 2880 || height > 2880)
        return {Status::InvalidImage};
    return {Status::AppearanceReported, {}, {}, encoded.isEmpty() ? png.toBase64() : encoded};
}

Result parseSafetyResult(const QByteArray &response, bool gainRequest)
{
    if (response == "unavailable")
        return {Status::SafetyUnavailable};
    if (response == "rejected")
        return {Status::SafetyRejected};
    if (response == "failed")
        return {Status::SafetyFailed};
    if (response == "pending")
        return {Status::SafetyPending};
    if (response == "unsupported")
        return {Status::CapabilityUnavailable};

    const std::string_view reply(response.constData(), static_cast<std::size_t>(response.size()));
    if (gainRequest) {
        const auto gain = StreamSession::parseCaptureGain(reply);
        if (!gain)
            return {Status::Unconfirmed};
        Result result{Status::SafetyReported};
        result.audioGain = gain;
        return result;
    }
    const auto state = StreamSession::parseSafetyState(reply);
    if (!state)
        return {Status::Unconfirmed};
    return {Status::SafetyReported, {}, {}, {}, {}, state};
}

Result parseResult(const Authorization &grant, int exitCode, const QByteArray &output)
{
    const auto operation = grant.operation;
    if (exitCode == 3 && (isPower(operation) || isBitrate(operation) || isAppearance(operation) ||
        operation == Operation::DisplayControl || operation == Operation::SessionSafety))
        return {Status::PairingRequired};
    if (isAppearance(operation) && exitCode == 5)
        return {Status::InvalidImage};
    if (exitCode != 0)
        return {Status::Unconfirmed};

    if (operation == Operation::DisplayControl) {
        const auto response = output.trimmed();
        if (response == "unsupported")
            return {Status::CapabilityUnavailable};
        return {Status::DisplayReported, {}, {}, {}, response};
    }
    if (operation == Operation::SessionSafety) {
        const bool gainRequest = grant.safetyAction == SessionSafetyAction::GainStatus ||
                                 grant.safetyAction == SessionSafetyAction::GainSet;
        if (!gainRequest)
            return parseSafetyResult(output.trimmed(), false);
        auto response = output;
        if (response.endsWith("\r\n"))
            response.chop(2);
        else if (response.endsWith('\n'))
            response.chop(1);
        return parseSafetyResult(response, true);
    }
    if (isBitrate(operation))
        return parseBitrateResult(grant, output.trimmed());
    if (isAppearance(operation))
        return parseAppearanceResult(operation, output);
    const auto response = QString::fromUtf8(output.constData(), output.size()).trimmed();
    if (isPower(operation))
        return {response == QLatin1String("accepted") ? Status::Accepted : Status::Unconfirmed};
    if (response == QLatin1String("off"))
        return {Status::PrivacyReported, PrivacyState::Off};
    if (response == QLatin1String("on"))
        return {Status::PrivacyReported, PrivacyState::On};
    if (response == QLatin1String("display-off"))
        return {Status::PrivacyReported, PrivacyState::DisplayOff};
    if (response == QLatin1String("unavailable"))
        return {Status::PrivacyReported, PrivacyState::Unavailable};
    if (operation == Operation::PrivacyStatus && response == QLatin1String("unsupported"))
        return {Status::PrivacyReported, PrivacyState::Unsupported};
    return {Status::Unconfirmed};
}

} // namespace

Adapter::Adapter(QObject *parent) : QObject(parent)
{
    qRegisterMetaType<Result>();
    watchdog_.setTimerType(Qt::PreciseTimer);
    watchdog_.setInterval(25);
    connect(&watchdog_, &QTimer::timeout, this, [this] { checkCurrent(); });
}

Adapter::~Adapter()
{
    // StreamProcess kills and reaps in its destructor. Keep the grant and
    // its relay alive until the worker has exited.
    delete worker_;
}

bool Adapter::start(Authorization authorization)
{
    if (QThread::currentThread() != thread() || busy() || authorization.token.isNull())
        return false;

    const auto operation = authorization.operation;
    int timeout = privacyTimeoutMs;
    if (operation == Operation::PrivacyStatus)
        timeout = privacyStatusTimeoutMs;
    else if (operation == Operation::SessionSafety)
        timeout = authorization.safetyAction == SessionSafetyAction::Finish ? safetyFinishTimeoutMs : safetyTimeoutMs;
    else if (isAppearance(operation) || operation == Operation::DisplayControl)
        timeout = appearanceTimeoutMs;
    else if (isPower(operation))
        timeout = powerTimeoutMs;
    deadline_.setRemainingTime(timeout, Qt::PreciseTimer);
    authorization_ = std::move(authorization);
    QTimer::singleShot(0, this, &Adapter::begin);
    return true;
}

bool Adapter::cancel(const QUuid &token)
{
    if (QThread::currentThread() != thread() || !authorization_ || authorization_->token != token || stopped_)
        return false;

    if (worker_ || waitingForPlayback_)
        stop(Status::Cancelled);
    else
        stopped_ = Status::Cancelled; // begin() will complete asynchronously.
    return true;
}

void Adapter::setPlaybackSender(PlaybackSender sender, std::function<void()> logFailure)
{
    playbackSender_ = std::move(sender);
    logPlaybackFailure_ = std::move(logFailure);
}

void Adapter::playbackReply(const QUuid &token, int exitCode, const QByteArray &output)
{
    if (!waitingForPlayback_ || !authorization_ || authorization_->token != token || !checkCurrent())
        return;
    const int limit = authorization_->operation == Operation::DisplayControl ? maxDisplayOutput : maxOutputBytes;
    finish(output.size() > limit
        ? Result{Status::OutputLimitExceeded} : parseResult(*authorization_, exitCode, output), exitCode, output);
}

void Adapter::playbackRetired()
{
    if (waitingForPlayback_)
        stop(Status::WorkerCrashed);
}

void Adapter::begin()
{
    if (stopped_) {
        finish({*stopped_});
        return;
    }

    const auto &grant = *authorization_;
    const auto operation = moonlightOperation(grant.operation);
    if (!operation || !grant.stillCurrent) {
        finish({Status::InvalidAuthorization});
        return;
    }
    if (!checkCurrent())
        return;

    const auto &selected = grant.selected;
    const auto &check = grant.revalidated;
    const bool power = isPower(grant.operation);
    const bool pinnedPlayback = !check && selected.publicIpv6 && !selected.viaEmbeddedTailnet &&
        selected.endpoint.address.protocol() == QAbstractSocket::IPv6Protocol &&
        grant.certificateSha256.size() == 32 && !power;
    if (check && check->status == Discovery::ServerInfo::Status::PowerUnavailable && power) {
        finish({Status::CapabilityUnavailable});
        return;
    }
    if (!pinnedPlayback && (!check || check->status != Discovery::ServerInfo::Status::Complete || !check->current ||
        !sameEndpoint(selected.endpoint, check->current->endpoint) ||
        !Discovery::sameHostIdentity(selected.id, check->current->id) ||
        selected.viaEmbeddedTailnet != check->current->viaEmbeddedTailnet)) {
        finish({Status::RouteChanged});
        return;
    }
    const bool privacy = !power && !isBitrate(grant.operation) &&
        grant.operation != Operation::DisplayControl && grant.operation != Operation::SessionSafety;
    if (check && ((power && !check->current->supportsPower) || (privacy && !check->current->supportsSessionPrivacy))) {
        finish({Status::CapabilityUnavailable});
        return;
    }
    if (grant.operation == Operation::PrivacyDisplayOff &&
        !(check ? *check->current : selected).supportsSessionPrivacyDisplayOff) {
        finish({Status::CapabilityUnavailable});
        return;
    }

    auto endpoint = selected.endpoint;
    if (selected.viaEmbeddedTailnet) {
        if (!grant.lease || !grant.checkedRelay ||
            !sameEndpoint(*grant.checkedRelay, {grant.lease->address(), grant.lease->port()})) {
            finish({Status::RouteChanged});
            return;
        }
        endpoint = *grant.checkedRelay;
    } else if (grant.lease || grant.checkedRelay || endpoint.address.isLoopback()) {
        finish({Status::RouteChanged});
        return;
    }

    Request request;
    request.operation = *operation;
    request.route = {endpoint.address, endpoint.port, selected.id, selected.viaEmbeddedTailnet, grant.certificateSha256};
    request.bitrate = grant.bitrateChange;
    request.appearanceFile = grant.appearanceFile;
    request.display = grant.display;
    request.safetySessionId = grant.safetySessionId;
    request.safetyAction = grant.safetyAction;
    request.audioGain = grant.audioGain;
    auto command = makeCommand(grant.executable, request);
    if (!command.command) {
        const bool runtimeError = command.error == CommandError::UnsupportedPlatform ||
            command.error == CommandError::InvalidProgram || command.error == CommandError::BundledRuntimeRequired;
        finish({runtimeError ? Status::RuntimeUnavailable : Status::RouteChanged});
        return;
    }

    if (playbackSender_ && canUsePlayback(grant)) {
        if (!checkCurrent())
            return;
        switch (playbackSender_(grant.token, command.command->arguments.mid(1))) {
        case PlaybackDispatch::Sent:
            waitingForPlayback_ = true;
            watchdog_.start();
            return;
        case PlaybackDispatch::Failed:
            if (logPlaybackFailure_)
                logPlaybackFailure_();
            finish({Status::Unconfirmed});
            return;
        case PlaybackDispatch::Unavailable:
            break;
        }
    }

    if (selected.viaEmbeddedTailnet && power) {
        const auto probe = makeProbeCommand(grant.executable, Probe::GameStreamRelay);
        if (!probe.command) {
            finish({Status::RuntimeUnavailable});
            return;
        }
        pairedCommand_ = std::move(command.command);
        relayDeadline_.setRemainingTime(relayProbeTimeoutMs, Qt::PreciseTimer);
        probing_ = true;
        launch(*probe.command);
        return;
    }
    launch(*command.command);
}

void Adapter::launch(const Command &command)
{
    if (!checkCurrent())
        return;

    worker_ = new StreamProcess(this);
    connect(worker_, &QProcess::readyReadStandardOutput, this, [this] {
        if (!stopped_ && !drainOutput())
            stop(Status::OutputLimitExceeded);
    });
    connect(worker_, &QProcess::started, this, [this] {
        if (stopped_)
            worker_->cancel();
        else
            checkCurrent();
    });
    connect(worker_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            stop(probing_ ? Status::RelayProbeFailed : Status::StartFailed);
        else if (error == QProcess::ReadError)
            stop(probing_ ? Status::RelayProbeFailed : Status::Unconfirmed);
    });
    connect(worker_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, &Adapter::workerFinished);
    watchdog_.start();
    if (!worker_->launch(command))
        stop(probing_ ? Status::RelayProbeFailed : Status::StartFailed);
}

bool Adapter::drainOutput()
{
    const int limit = authorization_->operation == Operation::AppearanceRead ? maxAppearanceOutput
        : authorization_->operation == Operation::DisplayControl ? maxDisplayOutput : maxOutputBytes;
    const auto bytes = worker_->read(limit - output_.size() + 1);
    if (bytes.size() > limit - output_.size()) {
        worker_->closeReadChannel(QProcess::StandardOutput);
        return false;
    }
    output_.append(bytes);
    return true;
}

void Adapter::workerFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    if (stopped_) {
        finish({*stopped_});
        return;
    }
    if (!checkCurrent())
        return;
    if (!drainOutput()) {
        finish({Status::OutputLimitExceeded});
        return;
    }
    if (probing_) {
        if (exitStatus != QProcess::NormalExit || !probeSucceeded(Probe::GameStreamRelay, exitCode, output_)) {
            finish({Status::RelayProbeFailed});
            return;
        }
        worker_->disconnect(this);
        worker_->deleteLater();
        worker_ = nullptr;
        output_.clear();
        probing_ = false;
        launch(*pairedCommand_);
        return;
    }
    finish(exitStatus == QProcess::NormalExit ? parseResult(*authorization_, exitCode, output_)
                                             : Result{Status::WorkerCrashed}, exitCode, output_);
}

bool Adapter::checkCurrent()
{
    if (!authorization_ || stopped_)
        return false;

    const auto &grant = *authorization_;
    if (!grant.stillCurrent(grant.token))
        stop(Status::Cancelled);
    else if (grant.lease && !grant.lease->isValid())
        stop(Status::RouteChanged);
    else if (deadline_.hasExpired())
        stop(Status::TimedOut);
    else if (probing_ && relayDeadline_.hasExpired())
        stop(Status::RelayProbeFailed);
    else
        return true;
    return false;
}

void Adapter::stop(Status status)
{
    if (!stopped_)
        stopped_ = status;
    watchdog_.stop();
    if (worker_ && worker_->state() != QProcess::NotRunning)
        worker_->cancel();
    else
        finish({*stopped_});
}

void Adapter::finish(Result result, int exitCode, const QByteArray &reply)
{
    watchdog_.stop();
    qCInfo(controlDiagnostics) << "control" << operationName(authorization_->operation)
        << "viaPlayback=" << waitingForPlayback_ << "status=" << statusName(result.status)
        << "exitCode=" << exitCode << "replyBytes=" << reply.size()
        << "detail=" << replyDetail(result, exitCode, reply);
    if (warrantsDiagnostics(result)) {
        if (worker_)
            worker_->logDiagnosticTail("stream control failed");
        else if (waitingForPlayback_ && logPlaybackFailure_)
            logPlaybackFailure_();
    }
    if (worker_) {
        worker_->disconnect(this);
        worker_->deleteLater();
        worker_ = nullptr;
    }
    const auto token = authorization_->token;
    authorization_.reset();
    stopped_.reset();
    pairedCommand_.reset();
    output_.clear();
    probing_ = false;
    waitingForPlayback_ = false;
    emit finished(token, result);
}

} // namespace Aurora::Stream::Control
