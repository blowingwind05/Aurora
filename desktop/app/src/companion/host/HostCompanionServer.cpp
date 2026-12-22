// SPDX-License-Identifier: GPL-3.0-only
#include "HostCompanionServer.h"
#include "AuroraHostWebSocket_p.h"
#include "../ClipboardEndpoint.h"
#include <QCoreApplication>
#include <atomic>
#include "aurora_session.h"
#include "CompanionRpc.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QSslKey>
#include <QSslSocket>
#include <QSysInfo>
#include <QTimer>
#include <iterator>
#include <string_view>

namespace Aurora::Host {
namespace {
constexpr int messageLimit = 4 * 1024 * 1024;

bool clipboardUnlocked(const CompanionPlatform &platform)
{
    bool locked = true, supported = false;
    return platform.lockState && platform.lockState(locked, supported).isEmpty() && supported && !locked;
}

QByteArray readBounded(const QString &path, int limit)
{
    const QFileInfo info(path);
    QFile file(path);
    if (!info.isFile() || info.isSymLink() || !file.open(QIODevice::ReadOnly))
        return {};
    auto bytes = file.read(limit + 1);
    return bytes.size() <= limit && file.atEnd() && file.error() == QFile::NoError ? bytes : QByteArray{};
}

// QJsonDocument accepts some non-JSON escapes and number spellings. Validate
// the lexical forms here and leave nesting, separators and values to Qt.
bool strictTokens(const QByteArray &bytes)
{
    std::string_view input(bytes.constData(), size_t(bytes.size()));
    auto digit = [](char c){ return c >= '0' && c <= '9'; };
    auto peek = [&]{ return input.empty() ? '\0' : input.front(); };
    auto digits = [&]{
        const auto before = input.size();
        while (digit(peek())) input.remove_prefix(1);
        return before != input.size();
    };
    while (!input.empty()) {
        char c = input.front();
        input.remove_prefix(1);
        if (c == '"') {
            while (peek() != '"') {
                if (static_cast<unsigned char>(peek()) < 0x20) return false;
                c = peek();
                input.remove_prefix(1);
                if (c != '\\') continue;
                c = peek();
                if (std::string_view("\"\\/bfnrtu").find(c) == std::string_view::npos) return false;
                input.remove_prefix(1);
                if (c == 'u') {
                    for (int i = 0; i < 4; ++i) {
                        const char h = peek();
                        if (!digit(h) && !(h >= 'a' && h <= 'f') && !(h >= 'A' && h <= 'F')) return false;
                        input.remove_prefix(1);
                    }
                }
            }
            input.remove_prefix(1);
        } else if (c == '-' || digit(c)) {
            if (c == '-') {
                if (!digit(peek())) return false;
                c = peek();
                input.remove_prefix(1);
            }
            if (c == '0' && digit(peek())) return false;
            digits();
            if (peek() == '.') {
                input.remove_prefix(1);
                if (!digits()) return false;
            }
            if (peek() == 'e' || peek() == 'E') {
                input.remove_prefix(1);
                if (peek() == '+' || peek() == '-') input.remove_prefix(1);
                if (!digits()) return false;
            }
        } else if (std::string_view(" \t\r\n{},:[]truefalsn").find(c) == std::string_view::npos) {
            return false;
        }
    }
    return true;
}

bool flag(const QJsonValue &value, bool expected)
{
    // Sunshine's property_tree serializes booleans as strings.
    return value == expected || value == (expected ? QStringLiteral("true") : QStringLiteral("false"));
}
}

struct ClipboardSession::State {
    std::atomic<bool> active{true};
    std::shared_ptr<ClipboardEndpoint> endpoint;

    void cancel()
    {
        auto old = std::move(endpoint);
        if (old) old->cancel();
    }
};

ClipboardSession::ClipboardSession() : state_(std::make_shared<State>()) {}

ClipboardSession::~ClipboardSession()
{
    state_->active = false;
    if (auto *app = QCoreApplication::instance())
        QMetaObject::invokeMethod(app, [state = state_] { state->cancel(); }, Qt::AutoConnection);
}

bool ClipboardSession::submit(const CompanionPlatform &platform, QJsonObject params,
                              std::function<void(QJsonObject)> complete, std::shared_ptr<QByteArray> body)
{
    auto *app = QCoreApplication::instance();
    return app && QMetaObject::invokeMethod(app, [state = state_, platform, params, complete, body] {
        const QJsonObject failed{{"ok", false}};
        const bool unlocked = state->active && clipboardUnlocked(platform);
        if (!unlocked || !state->active) {
            state->cancel();
            complete(failed);
            return;
        }
        if (!state->endpoint) state->endpoint = platform.clipboardEndpoint
            ? platform.clipboardEndpoint() : std::make_shared<ClipboardEndpoint>();
        // Delayed file rendering can pump events, including cancellation and another RPC.
        const auto endpoint = state->endpoint;
        const auto result = endpoint->exchange(params, body.get());
        if (!state->active || !clipboardUnlocked(platform)) state->cancel();
        complete(state->active && state->endpoint == endpoint ? result : failed);
    }, Qt::QueuedConnection);
}

HostCompanionServer::HostCompanionServer(HostLayout layout, QString shareRoot, CompanionPlatform platform,
                                         CompanionTimeouts timeouts)
    : certificateFile_(layout.certificateFile()), privateKeyFile_(layout.privateKeyFile()), stateFile_(layout.stateFile()),
      shareRoot_(shareRoot.isEmpty() ? QDir::home().filePath("Downloads/AuroraShare") : shareRoot),
      platform_(std::move(platform)), timeouts_(timeouts)
{}

HostCompanionServer::HostCompanionServer(const QDir &serviceProfile)
    : certificateFile_(serviceProfile.filePath("credentials/cacert.pem")),
      privateKeyFile_(serviceProfile.filePath("credentials/cakey.pem")),
      stateFile_(serviceProfile.filePath("sunshine_state.json")),
      shareRoot_(QDir::home().filePath("Downloads/AuroraShare")), platform_(nativeCompanionPlatform())
{}

HostCompanionServer::~HostCompanionServer()
{
    close();
    for (auto *subscription : subscriptions_.values()) subscription->stop();
    for (auto *socket : sockets_.keys()) {
        socket->disconnect(this);
        socket->abort();
        delete socket;
    }
}

bool HostCompanionServer::start(QString &error, const QHostAddress &address, quint16 port,
                                const QByteArray &expectedHostDigest)
{
    const QSslCertificate cert(readBounded(certificateFile_, 65536));
    auto pem = readBounded(privateKeyFile_, 65536);
    QSslKey key(pem, QSsl::Rsa);
    if (key.isNull())
        key = QSslKey(pem, QSsl::Ec);
    pem.fill(0);
    if (timeouts_.requestMs <= 0 || timeouts_.idleMs <= 0) {
        error = QStringLiteral("Invalid companion timeouts");
        return false;
    }
    if (!QSslSocket::supportsSsl() || cert.isNull() || key.isNull() ||
        (!expectedHostDigest.isEmpty() && cert.digest(QCryptographicHash::Sha256) != expectedHostDigest)) {
        error = QStringLiteral("Companion TLS identity unavailable or mismatched");
        return false;
    }
    identity_ = QSslConfiguration::defaultConfiguration();
    identity_.setProtocol(QSsl::TlsV1_2OrLater);
    identity_.setPeerVerifyMode(QSslSocket::VerifyPeer);
    identity_.setCaCertificates({});
    identity_.setLocalCertificate(cert);
    identity_.setPrivateKey(key);
    identity_.setSslOption(QSsl::SslOptionDisableSessionTickets, true);
    identity_.setSslOption(QSsl::SslOptionDisableSessionSharing, true);
    setProxy(QNetworkProxy::NoProxy);
    if (!listen(address, port)) {
        error = errorString();
        return false;
    }
    return true;
}

void HostCompanionServer::clearGrants()
{
    grants_.clear();
    for (auto *subscription : subscriptions_.values()) subscription->stop();
    // abort() can synchronously remove the socket from sockets_.
    const auto sockets = sockets_.keys();
    for (auto *socket : sockets)
        socket->abort();
}

void HostCompanionServer::acceptGrant(const QByteArray &digest, const QByteArray &scope, QDeadlineTimer expiry)
{
    for (auto it = grants_.begin(); it != grants_.end(); )
        it = it.value().hasExpired() ? grants_.erase(it) : std::next(it);
    if (digest.size() == 32 && scope.size() == 64 && !expiry.hasExpired())
        grants_.insert(digest + scope, expiry);
}

bool HostCompanionServer::paired(const QSslCertificate &peer, bool requireFreshGrant, QByteArray *connectionScope) const
{
    if (peer.isNull() || peer.isBlacklisted() || peer.effectiveDate() > QDateTime::currentDateTimeUtc() ||
        peer.expiryDate() < QDateTime::currentDateTimeUtc())
        return false;
    const auto digest = peer.digest(QCryptographicHash::Sha256);
    const auto root = QJsonDocument::fromJson(readBounded(stateFile_, 4 * 1024 * 1024)).object()["root"].toObject();
    const auto devices = root["named_devices"].toArray();
    for (const auto &entry : devices) {
        const auto device = entry.toObject();
        if ((device.contains("enabled") && !flag(device["enabled"], true)) ||
            (device.contains("aurora_unpaired") && !flag(device["aurora_unpaired"], false)))
            continue;
        QByteArray scope;
        if (device.contains("aurora_tailnet_scope") && device["aurora_tailnet_scope"] != QStringLiteral("")) {
            scope = device["aurora_tailnet_scope"].toString().toLatin1();
            const auto lease = grants_.constFind(digest + scope);
            if (scope.size() != 64 || (requireFreshGrant && (lease == grants_.cend() || lease.value().hasExpired())))
                continue;
        }
        // A pairing reassigned to another scope needs a new handshake and proof.
        if (!requireFreshGrant && (!connectionScope || *connectionScope != scope)) continue;
        const auto cert = device.value(device.contains("cert") ? "cert" : "certificate");
        const auto certificates = QSslCertificate::fromData(cert.toString().toLatin1());
        if (certificates.size() == 1 && certificates.first().digest(QCryptographicHash::Sha256) == digest) {
            if (connectionScope && requireFreshGrant) *connectionScope = scope;
            return true;
        }
    }
    return false;
}

void HostCompanionServer::incomingConnection(qintptr descriptor)
{
    auto *socket = new QSslSocket(this);
    if (!socket->setSocketDescriptor(descriptor) || sockets_.size() >= 32) {
        delete socket;
        return;
    }
    sockets_.insert(socket, {});
    socket->setReadBufferSize(messageLimit + 14);
    socket->setSslConfiguration(identity_);
    connect(socket, &QSslSocket::disconnected, this, [this, socket] {
        if (auto *sub = subscriptions_.take(socket)) sub->stop();
        sockets_.remove(socket);
        socket->deleteLater();
    });
    auto timer = [this, socket](int interval) {
        auto *t = new QTimer(socket);
        t->setInterval(interval);
        t->setSingleShot(true);
        QObject::connect(t, &QTimer::timeout, socket, &QSslSocket::abort);
        return t;
    };
    auto *idle = timer(timeouts_.idleMs);
    auto *deadline = timer(timeouts_.requestMs);
    deadline->start();
    connect(socket, qOverload<const QList<QSslError> &>(&QSslSocket::sslErrors), this,
            [this, socket](const QList<QSslError> &errors) {
        const auto peer = socket->peerCertificate();
        // Schannel reports both CertificateUntrusted and SelfSignedCertificate for a pinned leaf.
        if (!peer.isSelfSigned() || !paired(peer, true))
            return;
        for (const auto &err : errors) {
            if ((err.error() != QSslError::SelfSignedCertificate && err.error() != QSslError::CertificateUntrusted) ||
                    err.certificate() != peer)
                return;
        }
        socket->ignoreSslErrors(errors);
    });
    connect(socket, &QSslSocket::encrypted, this, [this, socket, deadline, idle] {
        QByteArray scope;
        if (!paired(socket->peerCertificate(), true, &scope)) {
            socket->abort();
            return;
        }
        socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        sockets_[socket] = scope;
        deadline->stop();
        idle->start();
    });
    // Yield between batches so lifecycle cancellation and other sockets get an
    // event-loop turn even when a peer pipelines a full read buffer.
    auto *drain = new QTimer(socket);
    drain->setSingleShot(true);
    connect(socket, &QSslSocket::readyRead, this, [drain] {
        if (!drain->signalsBlocked()) drain->start(0);
    });
    auto wire = std::make_shared<CompanionWire>();
    connect(drain, &QTimer::timeout, this, [this, socket, idle, deadline, drain, wire] {
        if (!socket->isEncrypted() || socket->state() != QAbstractSocket::ConnectedState)
            return;
        idle->start();
        for (int i = 0; i < 8 && socket->bytesAvailable(); ++i) {
            if (!deadline->isActive())
                deadline->start();
            QJsonObject response;
            QJsonValue id(QJsonValue::Null);
            bool fatal = true;
            auto scope = sockets_.value(socket);
            if (!wire->upgraded) {
                const auto bytes = socket->peek(16384);
                if (!bytes.startsWith('G') && !bytes.startsWith('P')) {
                    socket->abort();
                    return;
                }
                ws::Http header;
                size_t used = 0;
                const auto status = ws::parseHttp(viewBytes(bytes), header, used);
                if (status == ws::Status::More && bytes.size() < 16384) return;
                if (status != ws::Status::Ready || header.status != 0 ||
                    !paired(socket->peerCertificate(), false, &scope)) {
                    socket->abort();
                    return;
                }
                socket->read(qint64(used));
                if (header.method == "GET" && header.path == "/rpc" && !header.key.empty()) {
                    if (!writeWire(socket, ws::upgradeResponse(header.key))) return;
                    wire->upgraded = true;
                    deadline->stop();
                    continue;
                }
                drain->blockSignals(true);
                for (auto *sub : subscriptions_.values()) {
                    if (sub->attach(socket, header, idle, deadline)) return;
                }
                writeWire(socket, ws::response(403, 0));
                socket->disconnectFromHost();
                return;
            }
            const auto bytes = socket->peek(messageLimit + 14);
            size_t used = 0;
            int opcode = 0;
            std::string payload;
            const auto status = wire->reader.next(viewBytes(bytes), used, opcode, payload);
            if (status == ws::Status::More && bytes.size() < messageLimit + 14) return;
            if (status != ws::Status::Ready || !used || payload.size() > messageLimit) {
                writeWire(socket, ws::frame(8, "\x03\xea"));
                socket->disconnectFromHost();
                return;
            }
            socket->read(qint64(used));
            if (opcode == 0) {
                wire->fragmented = true;
                continue;
            }
            if (opcode == 8 || opcode == 9 || opcode == 10) {
                if (opcode != 10 && !writeWire(socket, ws::frame(opcode == 8 ? 8 : 10, payload))) return;
                if (opcode == 8) {
                    socket->disconnectFromHost();
                    return;
                }
                if (!wire->fragmented) deadline->stop();
                continue;
            }
            if (opcode != 1) {
                socket->abort();
                return;
            }
            wire->fragmented = false;
            if (!paired(socket->peerCertificate(), false, &scope)) {
                response = rpcError(-32001, "unauthorized");
            } else {
                const auto message = QByteArray::fromStdString(payload);
                QJsonParseError error;
                const auto doc = QJsonDocument::fromJson(message, &error);
                const auto request = doc.object();
                const auto method = request["method"].toString();
                const bool sync = method == "clipboard.sync";
                const auto rid = request.value("id");
                const auto params = request.value("params");
                if (message.contains('\n') || message.contains('\r') || !strictTokens(message) ||
                    QString::fromUtf8(message.constData(), message.size()).toUtf8() != message || error.error != QJsonParseError::NoError) {
                    response = rpcError(-32700, "parse error");
                } else if (!doc.isObject() || request["jsonrpc"] != QStringLiteral(AURORA_AGENT_JSONRPC) || method.isEmpty() ||
                           !(rid.isUndefined() || rid.isString() || rid.isDouble() || rid.isNull()) ||
                           !(params.isUndefined() || params.isObject() || params.isArray())) {
                    response = rpcError(-32600, "invalid request");
                } else if (sync && message.size() > ClipboardFrameLimit) {
                    response = rpcError(-32600, "clipboard frame too large");
                } else if ((sync || method == "clipboard.subscribe") && !params.isArray() &&
                           platform_.readClipboard && platform_.writeClipboard && platform_.lockState) {
                    auto *sub = subscriptions_.value(socket);
                    if (!sub) {
                        sub = new Subscription(this, socket, drain, deadline);
                        subscriptions_.insert(socket, sub);
                    }
                    sub->request(!sync, rid, params);
                    return;
                } else {
                    fatal = false;
                    id = rid;
                    response = params.isArray() ? rpcError(-32602, "params must be an object") :
                                                  dispatch(method, params.toObject());
                }
            }
            if (!id.isUndefined() || fatal) {
                response.insert("id", id);
                response.insert("jsonrpc", AURORA_AGENT_JSONRPC);
                const auto json = QJsonDocument(response).toJson(QJsonDocument::Compact);
                if (!writeWire(socket, ws::frame(1, viewBytes(json)))) return;
            }
            if (fatal) {
                socket->disconnectFromHost();
                return;
            }
            deadline->stop();
        }
        if (socket->bytesAvailable()) drain->start(0);
    });
    socket->startServerEncryption();
}

QJsonObject HostCompanionServer::dispatch(const QString &method, const QJsonObject &params) const
{
    constexpr auto protocol = AURORA_AGENT_PROTOCOL;
    if (method == "ping")
        return rpcResult({{"protocol", protocol}});
    if (method == "system.capabilities") {
        QJsonArray features;
        if (platform_.readClipboard && platform_.writeClipboard) features.append(AURORA_AGENT_CLIPBOARD);
        features.append(AURORA_AGENT_FILES);
        if (platform_.power) features.append(AURORA_AGENT_POWER);
        if (platform_.lockState) features.append(AURORA_AGENT_LOCK_STATE);
        if (platform_.readClipboard && platform_.writeClipboard && platform_.lockState) features.append("clipboardV3");
        auto os = QSysInfo::kernelType();
        if (os == "winnt") os = "windows";
        auto arch = QSysInfo::currentCpuArchitecture();
        if (arch == "x86_64") arch = "amd64";
        return rpcResult({{"protocol", protocol}, {"hostname", QSysInfo::machineHostName()}, {"os", os},
                          {"arch", arch}, {"agentVersion", "0.8.0"}, {"displays", QJsonArray{}}, {"features", features}});
    }
    if (method.startsWith("terminal."))
        return rpcError(-32601, "terminal feature disabled");
    if (method == "fs.list" || method == "fs.download" || method == "fs.upload")
        return companionFiles(shareRoot_, method, params);
    if (method == AURORA_AGENT_LOCK_METHOD) {
        if (!params.isEmpty()) return rpcError(-32602, "lockState takes no parameters");
        bool locked = false, supported = false;
        const auto error = platform_.lockState ? platform_.lockState(locked, supported) : QString{};
        if (!error.isEmpty()) return rpcError(-32000, error);
        QJsonObject result{{"locked", locked}, {"supported", supported}, {"sessionStateKnown", supported}};
        if (locked && platform_.passwordFocus) {
            if (const auto focused = platform_.passwordFocus()) {
                result.insert("focusSupported", true);
                result.insert("passwordFocused", *focused);
            }
        }
        return rpcResult(result);
    }
    if (method == "system.power") {
        if (!platform_.power) return rpcError(-32601, "power unavailable");
        const auto action = params["action"].toString();
        if (!QStringList{"lock", "sleep", "restart", "shutdown"}.contains(action) ||
            (params.contains("dryRun") && !params["dryRun"].isBool()))
            return rpcError(-32602, "invalid power parameters");
        const auto error = params["dryRun"].toBool() ? QString{} : platform_.power(action);
        return error.isEmpty() ? rpcResult({{"accepted", true}, {"action", action}}) : rpcError(-32000, error);
    }
    if (method == "clipboard.set" || method == "clipboard.get") {
        if (!platform_.readClipboard || !platform_.writeClipboard) return rpcError(-32601, "clipboard unavailable");
        const bool writing = method == "clipboard.set";
        QString text = params["text"].toString();
        if (writing && (!params["text"].isString() || text.contains(QChar::Null) || text.toUtf8().size() > CompanionChunkLimit))
            return rpcError(-32602, "invalid clipboard text");
        const auto error = writing ? platform_.writeClipboard(text) : platform_.readClipboard(text);
        if (!error.isEmpty() || text.toUtf8().size() > CompanionChunkLimit)
            return rpcError(-32000, error.isEmpty() ? QStringLiteral("clipboard exceeds size limit") : error);
        return writing ? rpcResult({{"ok", true}}) : rpcResult({{"text", text}});
    }
    return rpcError(-32601, "method not found");
}
}
