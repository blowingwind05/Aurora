// SPDX-License-Identifier: GPL-3.0-only
#include "EmbeddedStatusClient.h"
#include "../../../../shared/protocol/aurora_presence.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <QProcessEnvironment>

#include <algorithm>
#include <utility>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace aurora::tailscale {
namespace {

constexpr int requestTimeoutMs = 12000;
constexpr int presenceTimeoutMs = 900;
constexpr int pairCloseTimeoutMs = 3000;
constexpr int maxPresenceRequests = 8;
constexpr int maxStreamLeases = 32;
constexpr int maxPairingLeases = 16;
constexpr int pairingKeyBytes = 32;
constexpr int maxRequestBytes = 256 * 1024;
constexpr int sunshinePort = 48989;
constexpr int presenceSize = AURORA_PRESENCE_PACKET_SIZE;
constexpr int nonceOffset = PRESENCE_NONCE_OFFSET;
constexpr int nonceSize = AURORA_PRESENCE_NONCE_SIZE;

bool validPresence(const QByteArray &packet, char kind)
{
    return aurora_presence_matches(reinterpret_cast<const uint8_t *>(packet.constData()), packet.size(), kind);
}

QByteArray json(QJsonObject object)
{
    return QJsonDocument(std::move(object)).toJson(QJsonDocument::Compact);
}

QByteArray accountParams(QJsonObject fields, const AccountIdentity &account)
{
    fields.insert(QStringLiteral("nodeId"), account.nodeId);
    auto encoded = json(std::move(fields));
    // Serialize the Go UserID as a decimal JSON number even on Qt 5.
    encoded.chop(1);
    return encoded + ",\"owner\":" + QByteArray::number(account.ownerId) + '}';
}

bool tailnetIpv4(const QHostAddress &address)
{
    return address.protocol() == QAbstractSocket::IPv4Protocol && address.scopeId().isEmpty() &&
           aurora_ipv4_kind(address.toIPv4Address()) == AURORA_ADDRESS_TAILNET_NODE;
}

bool validPort(int port)
{
    return port > 0 && port <= 65535;
}

bool validLeaseId(const QString &id)
{
    if (id.size() != 32)
        return false;
    return std::all_of(id.cbegin(), id.cend(), [](QChar ch) {
        return (ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) || (ch >= QLatin1Char('a') && ch <= QLatin1Char('f'));
    });
}

} // namespace

struct EmbeddedStatusClient::Reply
{
    Reply(StatusError error = StatusError::None) : error(error) {}

    StatusError error;
    std::optional<Status> status;
    QString path;
    std::optional<bool> loginPending;
    QByteArray packet;
    QString remoteId;
    quint16 port = 0;
    quint16 agentPort = 0;
    bool verified = false;
};

StreamLease::StreamLease(EmbeddedStatusClient *client, quint64 token, quint16 port, quint16 agentPort)
    : client(client), token(token), relayPort(port), companionPort(agentPort)
{
}

StreamLease::~StreamLease()
{
    close();
}

bool StreamLease::isValid() const
{
    return client && client->leaseIsLive(token, false);
}

bool StreamLease::close()
{
    return client && client->requestClose(*this);
}

PairingLease::PairingLease(EmbeddedStatusClient *client, quint64 token, std::optional<quint16> port)
    : client(client), token(token), dialPort(port)
{
}

PairingLease::~PairingLease()
{
    close();
}

bool PairingLease::isValid() const
{
    return client && client->leaseIsLive(token, true);
}

bool PairingLease::close()
{
    return client && client->requestClose(*this);
}

EmbeddedStatusClient::EmbeddedStatusClient(QString executable, QString stateDirectory, QObject *parent, Mode mode)
    : QObject(parent), executable(std::move(executable)), stateDirectory(QDir::cleanPath(stateDirectory)), mode_(mode)
{
    qRegisterMetaType<StatusError>();
    qRegisterMetaType<StatusResult>();
    qRegisterMetaType<LoginResult>();
    qRegisterMetaType<PresenceResult>();
    qRegisterMetaType<OpenResult>();
    qRegisterMetaType<PairingLeaseResult>();
    qRegisterMetaType<PairSourceResult>();
    process.setStandardErrorFile(QProcess::nullDevice());
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *arguments) {
        arguments->flags |= CREATE_NO_WINDOW;
    });
#endif
    clock.start();
    dispatch.setSingleShot(true);
    deadline.setSingleShot(true);
    deadline.setTimerType(Qt::PreciseTimer);
    connect(&dispatch, &QTimer::timeout, this, &EmbeddedStatusClient::pump);
    connect(&deadline, &QTimer::timeout, this, &EmbeddedStatusClient::expireRequests);
    connect(&process, &QProcess::started, this, &EmbeddedStatusClient::pump);
    connect(&process, &QProcess::readyReadStandardOutput, this, &EmbeddedStatusClient::receive);
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            fail(StatusError::StartFailed);
        else if (error == QProcess::ReadError || error == QProcess::WriteError)
            fail(StatusError::Transport);
    });
    connect(&process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this] {
        stopping = false;
        fail(StatusError::Transport);
    });
}

EmbeddedStatusClient::~EmbeddedStatusClient()
{
    disconnect(&process, nullptr, this, nullptr);
    if (process.state() != QProcess::NotRunning) {
        process.closeWriteChannel();
        if (!process.waitForFinished(200))
            process.kill();
    }
}

QString EmbeddedStatusClient::bundledExecutable(const QString &applicationDirectory)
{
    if (!QDir::isAbsolutePath(applicationDirectory))
        return {};
    const QDir directory(applicationDirectory);
#ifdef Q_OS_WIN
    return directory.filePath(QStringLiteral("Components/Tailscale/AuroraTailnet.exe"));
#elif defined(Q_OS_MACOS)
    return directory.filePath(QStringLiteral("AuroraTailnet"));
#else
    return {};
#endif
}

bool EmbeddedStatusClient::isAvailable() const
{
    const QFileInfo file(executable);
    return file.isAbsolute() && file.isFile() && file.isExecutable();
}

quint64 EmbeddedStatusClient::requestPath(const QString &self, const QString &peerId, const QHostAddress &address)
{
    if (self.isEmpty() || peerId.isEmpty() || address.isNull() ||
        (mode_ == Mode::Embedded && process.state() != QProcess::Running) ||
        std::any_of(requests.cbegin(), requests.cend(), [](const Request &r) { return r.operation == Operation::Path; }))
        return 0;
    Request request{Operation::Path, 0};
    request.params = json({{"self", self}, {"peerId", peerId}, {"address", address.toString()}});
    return startRequest(std::move(request));
}

bool EmbeddedStatusClient::requestStatus(quint64 generation)
{
    return startRequest({Operation::Status, generation}) != 0;
}

bool EmbeddedStatusClient::requestLogin(quint64 generation)
{
    return startRequest({Operation::Login, generation}) != 0;
}

bool EmbeddedStatusClient::requestLogout(quint64 generation)
{
    return startRequest({Operation::Logout, generation}) != 0;
}

bool EmbeddedStatusClient::matchesAccount(quint64 generation) const
{
    return process.state() == QProcess::Running && verifiedStatus && verifiedGeneration == generation;
}

bool EmbeddedStatusClient::matchesPeer(quint64 generation, const QString &peerId, const QHostAddress &address) const
{
    if (!matchesAccount(generation) || peerId.isEmpty() || address.isNull() || !address.scopeId().isEmpty())
        return false;
    return std::any_of(verifiedStatus->peers.cbegin(), verifiedStatus->peers.cend(), [&](const Peer &peer) {
        return peer.nodeId == peerId && (peer.address.isEqual(address, QHostAddress::StrictConversion)
            || peer.alternateAddress.isEqual(address, QHostAddress::StrictConversion));
    });
}

bool EmbeddedStatusClient::requestHost(quint64 generation, bool enabled)
{
    if (process.state() != QProcess::Running || (enabled && !matchesAccount(generation)))
        return false;
    Request request{Operation::Host, generation};
    request.params = json({{"enabled", enabled}});
    request.enabled = enabled;
    return startRequest(std::move(request)) != 0;
}

bool EmbeddedStatusClient::requestPublish(quint64 generation, bool enabled, std::optional<AccountIdentity> account,
                                          const QByteArray &packet)
{
    if (process.state() != QProcess::Running)
        return false;
    Request request{Operation::Publish, generation};
    request.enabled = enabled;
    if (enabled) {
        if (!matchesAccount(generation) || !account || !(*account == *verifiedStatus->account) || !validPresence(packet, 2))
            return false;
        request.params = accountParams({{"enabled", true}, {"notify", true}, {"packet", QString::fromLatin1(packet.toBase64())}}, *account);
    } else {
        request.params = json({{"enabled", false}});
    }
    return startRequest(std::move(request)) != 0;
}

quint64 EmbeddedStatusClient::requestPresence(quint64 generation, const QString &peerId, const QHostAddress &address,
                                              const QByteArray &packet, bool once)
{
    if (!matchesPeer(generation, peerId, address) || !validPresence(packet, 1))
        return 0;
    Request request{Operation::Presence, generation};
    QJsonObject params{{"peerId", peerId}, {"address", address.toString()},
                       {"packet", QString::fromLatin1(packet.toBase64())}};
    if (once) params.insert("once", true);
    request.params = json(params);
    request.nonce = packet.mid(nonceOffset, nonceSize);
    return startRequest(std::move(request));
}

quint64 EmbeddedStatusClient::requestOpen(quint64 generation, const QString &peerId, const QHostAddress &address)
{
    if (address.protocol() != QAbstractSocket::IPv4Protocol || !matchesPeer(generation, peerId, address)
        || leaseCount(false) >= maxStreamLeases) {
        return 0;
    }
    // The Go RPC checks the current account's peer by address and accepts only this port.
    Request request{Operation::Open, generation};
    request.params = json({{"address", address.toString()}, {"port", sunshinePort}});
    return startRequest(std::move(request));
}

bool EmbeddedStatusClient::cancelOpen(quint64 requestId)
{
    return cancelRequest(requestId, false);
}

std::optional<EmbeddedStatusClient::PairingContext> EmbeddedStatusClient::pairingContext(
    quint64 generation, const QString &peerId, const QHostAddress &address) const
{
    if (!matchesAccount(generation) || !tailnetIpv4(verifiedStatus->localAddress))
        return std::nullopt;
    if (!peerId.isEmpty() && (!tailnetIpv4(address) || !matchesPeer(generation, peerId, address)))
        return std::nullopt;
    return PairingContext{*verifiedStatus->account, verifiedStatus->localAddress, peerId, address};
}

bool EmbeddedStatusClient::matchesPairingContext(quint64 generation, const PairingContext &context) const
{
    const auto current = pairingContext(generation, context.peerId, context.peerAddress);
    return current && current->account == context.account && current->localAddress == context.localAddress;
}

bool EmbeddedStatusClient::matchesPairingLease(const Lease &lease) const
{
    const auto &context = *lease.pairing;
    if (!context.peerId.isEmpty())
        return matchesPairingContext(lease.generation, context);
    // Status polling advances the request generation. Keep the already-registered
    // listener alive until a status reply changes its verified account or address.
    // Every new pair-source request still requires the current generation.
    return verifiedPairingHost && verifiedPairingHost->account == context.account &&
        verifiedPairingHost->localAddress == context.localAddress;
}

quint64 EmbeddedStatusClient::requestPairHost(quint64 generation, const AccountIdentity &account, int localPort,
                                               const QByteArray &key)
{
    auto context = pairingContext(generation);
    if (!context || !(context->account == account) || !validPort(localPort) || localPort == sunshinePort + 1
        || key.size() != pairingKeyBytes || leaseCount(true) >= maxPairingLeases) {
        return 0;
    }
    Request request{Operation::PairHost, generation};
    request.params = accountParams({{"localPort", localPort}, {"key", QString::fromLatin1(key.toBase64())}}, account);
    request.pairing = std::move(context);
    return startRequest(std::move(request));
}

quint64 EmbeddedStatusClient::requestPairOpen(quint64 generation, const QString &peerId, const QHostAddress &address,
                                               const QByteArray &key)
{
    auto context = pairingContext(generation, peerId, address);
    if (peerId.isEmpty() || !context || key.size() != pairingKeyBytes || leaseCount(true) >= maxPairingLeases)
        return 0;
    Request request{Operation::PairOpen, generation};
    request.params = json({{"peerId", peerId}, {"address", address.toString()}, {"key", QString::fromLatin1(key.toBase64())}});
    request.pairing = std::move(context);
    return startRequest(std::move(request));
}

quint64 EmbeddedStatusClient::requestPairSource(quint64 generation, const AccountIdentity &account, const QString &peerId,
                                                 const QHostAddress &address, int sourcePort)
{
    auto context = pairingContext(generation, peerId, address);
    if (peerId.isEmpty() || !context || !(context->account == account) || (sourcePort != 0 && !validPort(sourcePort)))
        return 0;
    Request request{Operation::PairSource, generation};
    request.params = accountParams({{"peerId", peerId}, {"address", address.toString()}, {"sourcePort", sourcePort}}, account);
    request.pairing = std::move(context);
    return startRequest(std::move(request));
}

bool EmbeddedStatusClient::cancelPairing(quint64 requestId)
{
    return cancelRequest(requestId, true);
}

bool EmbeddedStatusClient::cancelRequest(quint64 requestId, bool pairing)
{
    const auto request = requests.find(requestId);
    if (request == requests.end() || (pairing ? !request->pairing : request->operation != Operation::Open))
        return false;
    request->cancelled = true;
    dispatch.start(0);
    return true;
}

int EmbeddedStatusClient::leaseCount(bool auxiliary) const
{
    return int(std::count_if(leases.cbegin(), leases.cend(), [auxiliary](const Lease &lease) {
        return lease.pairing.has_value() == auxiliary;
    }));
}

bool EmbeddedStatusClient::leaseIsLive(quint64 token, bool auxiliary) const
{
    Q_ASSERT(thread() == QThread::currentThread());
    const auto lease = leases.constFind(token);
    return lease != leases.cend() && lease->pairing.has_value() == auxiliary && !lease->closing
        && process.state() == QProcess::Running
        && (!auxiliary || matchesPairingLease(*lease));
}

bool EmbeddedStatusClient::requestClose(const StreamLease &lease)
{
    return lease.client == this && closeOwnedLease(lease.token, false);
}

bool EmbeddedStatusClient::requestClose(const PairingLease &lease)
{
    return lease.client == this && closeOwnedLease(lease.token, true);
}

bool EmbeddedStatusClient::closeOwnedLease(quint64 token, bool auxiliary)
{
    Q_ASSERT(thread() == QThread::currentThread());
    const auto lease = leases.find(token);
    if (lease == leases.end() || lease->pairing.has_value() != auxiliary || lease->closing
        || process.state() != QProcess::Running)
        return false;
    lease->closing = true;
    enqueueClose(token, *lease);
    return true;
}

void EmbeddedStatusClient::retireStalePairingLeases()
{
    for (auto lease = leases.begin(); lease != leases.end(); ++lease) {
        if (lease->pairing && !lease->closing && !matchesPairingLease(*lease)) {
            lease->closing = true;
            enqueueClose(lease.key(), lease.value());
        }
    }
}

void EmbeddedStatusClient::enqueueClose(quint64 openRequestId, const Lease &lease)
{
    const bool auxiliary = lease.pairing.has_value();
    Request close{auxiliary ? Operation::PairClose : Operation::Close, lease.generation};
    close.params = json({{auxiliary ? "leaseId" : "lease", lease.remoteId}});
    close.expires = clock.elapsed() + (auxiliary ? pairCloseTimeoutMs : requestTimeoutMs);
    close.openRequestId = openRequestId;
    closes.enqueue(std::move(close));
    scheduleDeadline();
    dispatch.start(0);
}

quint64 EmbeddedStatusClient::startRequest(Request request)
{
    // Reserve space for the string ID, method, envelope and newline in Go's scanner limit.
    if (stopping || request.params.size() >= maxRequestBytes - 128)
        return 0;
    const auto operation = request.operation;
    const bool diagnostic = operation == Operation::Path;
    if (!diagnostic && mode_ == Mode::SystemPathOnly)
        return 0;
    const bool background = diagnostic || operation == Operation::Presence;
    if (operation == Operation::Presence) {
        const auto count = std::count_if(requests.cbegin(), requests.cend(), [](const Request &pending) {
            return pending.operation == Operation::Presence;
        });
        if (count >= maxPresenceRequests)
            return 0;
    } else if (!diagnostic && (foreground || !closes.isEmpty())) {
        return 0;
    }
    const quint64 id = ++serial;
    request.expires = clock.elapsed() + requestTimeoutMs;
    const bool changingAccount = operation == Operation::Login || operation == Operation::Logout;
    if (changingAccount || (operation == Operation::Status && verifiedGeneration != request.generation)) {
        verifiedStatus.reset();
        if (changingAccount)
            verifiedPairingHost.reset();
        retireStalePairingLeases();
    }
    requests.insert(id, std::move(request));
    if (!background)
        foreground = id;
    scheduleDeadline();
    dispatch.start(0);
    return id;
}

void EmbeddedStatusClient::pump()
{
    expireRequests();
    if (stopping)
        return;
    const auto active = requests.constFind(foreground);
    if (active != requests.cend() && active->cancelled && !active->sent)
        complete(foreground, StatusError::Cancelled);
    if (!foreground && !closes.isEmpty()) {
        foreground = ++serial;
        requests.insert(foreground, closes.dequeue());
        scheduleDeadline();
    }
    if (requests.isEmpty())
        return;
    if (process.state() == QProcess::NotRunning) {
        const auto pending = requests.constFind(foreground);
        if (pending != requests.cend() && (pending->pairing || pending->operation == Operation::PairClose
                || pending->operation == Operation::Close)) {
            return fail(StatusError::Transport);
        }
        if (!isAvailable())
            return fail(StatusError::Unavailable);
        if (mode_ == Mode::SystemPathOnly) {
            process.start(executable, {QStringLiteral("--system-path")});
            return;
        }
        if (!QDir::isAbsolutePath(stateDirectory) || QDir(stateDirectory).isRoot())
            return fail(StatusError::InvalidStateDirectory);
        // A shell or IDE may have proxy variables that would also reroute DERP
        // and control traffic. Only the embedded node gets a clean proxy scope.
        auto environment = QProcessEnvironment::systemEnvironment();
        for (const auto &key : environment.keys()) {
            const auto name = key.toUpper();
            if (name == "HTTP_PROXY" || name == "HTTPS_PROXY" || name == "ALL_PROXY" ||
                name == "SOCKS_PROXY" || name == "NO_PROXY")
                environment.remove(key);
        }
        process.setProcessEnvironment(environment);
        process.start(executable, {QStringLiteral("--state-dir"), stateDirectory});
        return;
    }
    if (process.state() != QProcess::Running)
        return;

    for (const auto id : requests.keys()) {
        auto request = requests.find(id);
        if (request == requests.end() || request->sent)
            continue;
        const char *method = nullptr;
        switch (request->operation) {
        case Operation::Status: method = "status"; break;
        case Operation::Path: method = "path"; break;
        case Operation::Login: method = "login"; break;
        case Operation::Logout: method = "logout"; break;
        case Operation::Host: method = "host"; break;
        case Operation::Publish: method = "publish"; break;
        case Operation::Presence: method = "presence"; break;
        case Operation::Open: method = "open"; break;
        case Operation::PairHost: method = "pair-host"; break;
        case Operation::PairOpen: method = "pair-open"; break;
        case Operation::PairSource: method = "pair-source"; break;
        case Operation::Close:
        case Operation::PairClose: method = "close"; break;
        }
        const auto bytes = "{\"id\":\"" + QByteArray::number(id) + "\",\"method\":\"" + method
            + "\",\"params\":" + request->params + "}\n";
        request->params.clear();
        request->sent = true;
        if (process.write(bytes) != bytes.size())
            return fail(StatusError::Transport);
    }
}

void EmbeddedStatusClient::scheduleDeadline()
{
    qint64 earliest = closes.isEmpty() ? -1 : closes.head().expires;
    for (const auto &request : requests) {
        // A slow observer cannot invalidate a playing stream's helper. Leave
        // at most one outstanding ID for a late reply; the UI expires its sample.
        if (request.operation == Operation::Path && mode_ == Mode::Embedded)
            continue;
        auto expires = request.expires;
        if (request.operation == Operation::Presence && !request.reportedTimeout)
            expires -= requestTimeoutMs - presenceTimeoutMs;
        earliest = earliest < 0 ? expires : std::min(earliest, expires);
    }
    if (earliest < 0)
        deadline.stop();
    else
        deadline.start(int(std::max<qint64>(0, earliest - clock.elapsed())));
}

void EmbeddedStatusClient::expireRequests()
{
    const auto now = clock.elapsed();
    if (!closes.isEmpty() && closes.head().expires <= now)
        return fail(StatusError::Timeout);
    for (const auto id : requests.keys()) {
        auto request = requests.find(id);
        if (request == requests.end())
            continue;
        if (request->operation == Operation::Path && mode_ == Mode::Embedded)
            continue;
        if (request->expires <= now)
            return fail(StatusError::Timeout);
        if (request->operation != Operation::Presence || request->reportedTimeout
            || now < request->expires - (requestTimeoutMs - presenceTimeoutMs)) {
            continue;
        }
        if (!request->sent) {
            complete(id, StatusError::Timeout);
        } else {
            // Hold the slot until Go's reply arrives, even though the caller's probe timed out.
            request->reportedTimeout = true;
            emit presenceFinished(request->generation, id, {StatusError::Timeout, {}});
        }
    }
    scheduleDeadline();
}

void EmbeddedStatusClient::receive()
{
    expireRequests();
    while (!stopping && process.bytesAvailable() > 0) {
        const auto sent = std::count_if(requests.cbegin(), requests.cend(), [](const Request &request) { return request.sent; });
        const auto primary = requests.constFind(foreground);
        const int limit = primary != requests.cend() && primary->sent && primary->operation == Operation::Status
            ? maxStatusReplyBytes : maxActionReplyBytes;
        output += process.readLine(limit + 2 - output.size());
        if (!output.endsWith('\n')) {
            if (output.size() > limit)
                fail(StatusError::ResponseTooLarge);
            return;
        }
        if (output.size() > limit + 1)
            return fail(StatusError::ResponseTooLarge);
        auto line = std::exchange(output, {});
        line.chop(1);

        const auto frame = QJsonDocument::fromJson(line).object();
        if (frame.value("event") == QJsonValue("presence-inquiry") && frame.size() == 4) {
            const auto peer = frame.value("peerId").toString();
            const QHostAddress address(frame.value("address").toString());
            if (verifiedStatus && verifiedStatus->account &&
                verifiedStatus->account->nodeId == frame.value("self").toString() &&
                matchesPeer(verifiedGeneration, peer, address))
                emit peerInquiry(verifiedGeneration, peer);
            continue;
        }
        const auto id = frame.value("id").toString().toULongLong();
        const auto request = requests.constFind(id);
        if (!id || request == requests.cend() || !request->sent
            || (sent == 1 && process.bytesAvailable() != 0 &&
                !QByteArrayLiteral("{\"event\"").startsWith(process.peek(8)))) {
            return fail(StatusError::InvalidResponse);
        }
        if (request->operation != Operation::Status && line.size() > maxActionReplyBytes)
            return fail(StatusError::ResponseTooLarge);

        const auto error = detail::validateEnvelope(frame, QString::number(id), request->operation == Operation::Status);
        auto reply = error == StatusError::None ? decode(*request, line, frame) : Reply(error);
        if (request->operation != Operation::Path && clock.elapsed() >= request->expires)
            return fail(StatusError::Timeout);
        if (reply.error == StatusError::InvalidResponse || reply.error == StatusError::ResponseTooLarge
            || ((request->operation == Operation::Close || request->operation == Operation::PairClose)
                && reply.error != StatusError::None)) {
            return fail(reply.error);
        }
        complete(id, std::move(reply));
    }
}

EmbeddedStatusClient::Reply EmbeddedStatusClient::decode(const Request &request, const QByteArray &line,
                                                         const QJsonObject &frame)
{
    // Normalize only after checking the original RPC envelope. Stream ports retain Qt conversion.
    const bool exact = request.operation == Operation::Status || request.operation == Operation::PairOpen;
    const auto result = (exact ? detail::exactIntegerObject(line, frame) : frame).value("result");
    Reply reply;
    if (request.operation == Operation::Status) {
        auto status = detail::readStatus(result.toObject());
        reply.error = status.error;
        reply.status = std::move(status.status);
    } else if (request.operation == Operation::Login) {
        const auto login = detail::readLogin(result);
        reply.error = login.error;
        reply.loginPending = login.pending;
    } else if (request.operation == Operation::Logout || request.operation == Operation::Close || request.operation == Operation::PairClose) {
        return result == QJsonObject{} ? StatusError::None : StatusError::InvalidResponse;
    } else if (request.operation == Operation::Path) {
        const auto value = result.toString();
        if (value == "direct" || value == "derp" || value == "peer-relay")
            reply.path = value;
    } else if (request.operation == Operation::Presence) {
        const auto encoded = result.toString().toLatin1();
        if (encoded.size() != presenceSize / 3 * 4)
            return StatusError::InvalidResponse;
        reply.packet = QByteArray::fromBase64(encoded, QByteArray::AbortOnBase64DecodingErrors);
        if (!validPresence(reply.packet, 2) || reply.packet.toBase64() != encoded
            || reply.packet.mid(nonceOffset, nonceSize) != request.nonce) {
            return StatusError::InvalidResponse;
        }
    } else if (request.operation == Operation::Open || request.operation == Operation::PairHost || request.operation == Operation::PairOpen) {
        const auto lease = result.toObject();
        const bool pairing = request.operation != Operation::Open;
        reply.remoteId = lease.value(pairing ? "leaseId" : "lease").toString();
        if (!validLeaseId(reply.remoteId) || std::any_of(leases.cbegin(), leases.cend(), [&](const Lease &owned) {
                return owned.pairing.has_value() == pairing && owned.remoteId == reply.remoteId;
            }))
            return StatusError::InvalidResponse;
        if (pairing) {
            const bool dial = request.operation == Operation::PairOpen;
            if (lease.size() != (dial ? 2 : 1))
                return StatusError::InvalidResponse;
            if (dial) {
                const auto port = detail::decodePairLocalPort(lease);
                if (!port)
                    return StatusError::InvalidResponse;
                reply.port = *port;
            }
            return reply;
        }
        const auto port = lease.value("port");
        const int number = port.toInt();
        const auto agent = lease.value("agentPort");
        if (agent.isDouble() && agent.toInt() > 0 && agent.toInt() <= 65535)
            reply.agentPort = quint16(agent.toInt());
        if (lease.size() != (agent.isUndefined() ? 2 : 3) || port.toDouble() != number || number <= 5 || number > 65535 - 21)
            return StatusError::InvalidResponse;
        reply.port = quint16(number);
    } else if (request.operation == Operation::PairSource) {
        const auto state = result.toObject();
        const auto verified = state.value("verified");
        if (state.size() != 1 || !verified.isBool())
            return StatusError::InvalidResponse;
        reply.verified = verified.toBool();
    } else {
        const auto state = result.toObject();
        const auto enabled = state.value("enabled");
        if (state.size() != 1 || !enabled.isBool() || enabled.toBool() != request.enabled)
            return StatusError::InvalidResponse;
    }
    return reply;
}

void EmbeddedStatusClient::complete(quint64 id, Reply reply)
{
    const auto completed = requests.take(id);
    if (foreground == id)
        foreground = 0;
    scheduleDeadline();
    if (!closes.isEmpty())
        dispatch.start(0);
    notify(id, completed, std::move(reply));
}

void EmbeddedStatusClient::notify(quint64 id, const Request &completed, Reply reply)
{
    switch (completed.operation) {
    case Operation::Status:
        if (reply.status && reply.status->state == BackendState::Connected && reply.status->account
            && !reply.status->localAddress.isNull()) {
            verifiedStatus = reply.status;
            verifiedGeneration = completed.generation;
        } else {
            verifiedStatus.reset();
        }
        verifiedPairingHost = pairingContext(completed.generation);
        retireStalePairingLeases();
        emit statusFinished(completed.generation, {reply.error, std::move(reply.status)});
        break;
    case Operation::Login:
        emit loginFinished(completed.generation, {reply.error, reply.loginPending});
        break;
    case Operation::Logout:
        if (reply.error == StatusError::None)
            invalidateLeases();
        emit logoutFinished(completed.generation, reply.error);
        break;
    case Operation::Host:
        emit hostFinished(completed.generation, reply.error);
        break;
    case Operation::Publish:
        emit publishFinished(completed.generation, reply.error);
        break;
    case Operation::Path:
        emit pathFinished(id, reply.path);
        break;
    case Operation::Presence:
        if (!completed.reportedTimeout)
            emit presenceFinished(completed.generation, id, {reply.error, std::move(reply.packet)});
        break;
    case Operation::Open:
    case Operation::PairHost:
    case Operation::PairOpen: {
        const bool cancelled = completed.cancelled || (reply.error == StatusError::None && completed.pairing
            && !matchesPairingContext(completed.generation, *completed.pairing));
        if (reply.error == StatusError::None) {
            const Lease lease{completed.generation, std::move(reply.remoteId), cancelled, completed.pairing};
            leases.insert(id, lease);
            if (cancelled)
                enqueueClose(id, lease);
        }
        if (cancelled)
            reply.error = StatusError::Cancelled;
        if (completed.operation == Operation::Open) {
            OpenResult result{reply.error, {}};
            if (reply.error == StatusError::None)
                result.lease.reset(new StreamLease(this, id, reply.port, reply.agentPort));
            emit openFinished(completed.generation, id, result);
            break;
        }
        PairingLeaseResult result{reply.error, {}};
        if (reply.error == StatusError::None) {
            const auto port = completed.operation == Operation::PairOpen ? std::optional<quint16>(reply.port) : std::nullopt;
            result.lease.reset(new PairingLease(this, id, port));
        }
        if (completed.operation == Operation::PairHost)
            emit pairHostFinished(completed.generation, id, result);
        else
            emit pairOpenFinished(completed.generation, id, result);
        break;
    }
    case Operation::PairSource:
        if (completed.cancelled || (reply.error == StatusError::None
                && !matchesPairingContext(completed.generation, *completed.pairing))) {
            reply.error = StatusError::Cancelled;
        }
        emit pairSourceFinished(completed.generation, id, {reply.error, reply.error == StatusError::None && reply.verified});
        break;
    case Operation::PairClose:
        leases.remove(completed.openRequestId);
        emit pairCloseFinished(completed.generation, completed.openRequestId, reply.error);
        break;
    case Operation::Close:
        leases.remove(completed.openRequestId);
        emit closeFinished(completed.generation, completed.openRequestId, reply.error);
        break;
    }
}

void EmbeddedStatusClient::invalidateLeases()
{
    if (leases.isEmpty())
        return;
    leases.clear();
    emit leasesInvalidated();
}

void EmbeddedStatusClient::fail(StatusError error)
{
    const auto pending = std::exchange(requests, {});
    const auto cleanup = std::exchange(closes, {});
    foreground = 0;
    output.clear();
    verifiedStatus.reset();
    verifiedPairingHost.reset();
    dispatch.stop();
    deadline.stop();
    if (!stopping && process.state() != QProcess::NotRunning) {
        stopping = true;
        process.kill();
    }
    invalidateLeases();
    for (auto entry = pending.cbegin(); entry != pending.cend(); ++entry)
        notify(entry.key(), entry.value(), error);
    for (const auto &close : cleanup)
        notify(0, close, error);
}

} // namespace aurora::tailscale
