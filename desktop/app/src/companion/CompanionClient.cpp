// SPDX-License-Identifier: GPL-3.0-only
#include "CompanionClient.h"
#include "aurora_clipboard.h"
#include "aurora_session.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonArray>
#include <QNetworkProxy>
#include <QPointer>
#include <QSslKey>
#include <QSslSocket>
#include <utility>

namespace Aurora {
namespace {
constexpr int frameLimit = 4 * 1024 * 1024;

bool validClipboardText(const QString &text)
{
    if (text.size() > ACB_MAX_BYTES) return false;
    const auto bytes = text.toUtf8();
    return aurora_clipboard_valid_text(bytes.constData(), bytes.size());
}
}

CompanionClient::CompanionClient(QString host, quint16 port, QByteArray pin, QSslConfiguration identity,
                                 QObject *parent, int timeoutMs)
    : QObject(parent), host_(std::move(host)), port_(port), pin_(std::move(pin)),
      identity_(std::move(identity)), timeoutMs_(qMax(1, timeoutMs))
{
    identity_.setProtocol(QSsl::TlsV1_2OrLater);
    identity_.setPeerVerifyMode(QSslSocket::VerifyPeer);
    identity_.setSslOption(QSsl::SslOptionDisableSessionTickets, true);
    identity_.setSslOption(QSsl::SslOptionDisableSessionSharing, true);
    reconnect_.setSingleShot(true);
    handshake_.setSingleShot(true);
    connect(&reconnect_, &QTimer::timeout, this, &CompanionClient::connectSocket);
    connect(&handshake_, &QTimer::timeout, this, [this]{ dropSocket("TLS handshake timed out"); });
}

void CompanionClient::start()
{
    if (running_) return;
    if (pin_.size() != 32 || identity_.localCertificate().isNull() || identity_.privateKey().isNull() ||
        host_.isEmpty() || !port_) {
        emit connectionError("Missing companion endpoint, certificate pin or client identity");
        return;
    }
    running_ = true;
    connectSocket();
}

void CompanionClient::connectSocket()
{
    socket_ = new QSslSocket(this);
    socket_->setProxy(QNetworkProxy::NoProxy);
    socket_->setReadBufferSize(frameLimit + 1);
    socket_->setSslConfiguration(identity_);
    const auto pinned = [this] {
        const auto peer = socket_->peerCertificate();
        return !peer.isNull() && peer.digest(QCryptographicHash::Sha256) == pin_;
    };
    connect(socket_, qOverload<const QList<QSslError> &>(&QSslSocket::sslErrors), this,
            [this, pinned](const QList<QSslError> &errors) {
        if (!pinned()) {
            dropSocket("Host certificate pin mismatch");
            return;
        }
        // The pinned host may be reached via an IP address or relay alias.
        const auto peer = socket_->peerCertificate();
        for (const auto &error : errors) {
            if (error.error() == QSslError::HostNameMismatch) continue;
            if (error.certificate() != peer ||
                (error.error() != QSslError::SelfSignedCertificate && error.error() != QSslError::CertificateUntrusted))
                return;
        }
        socket_->ignoreSslErrors(errors);
    });
    connect(socket_, &QSslSocket::encrypted, this, [this, pinned] {
        if (!pinned()) {
            dropSocket("Host certificate pin mismatch");
            return;
        }
        handshake_.stop();
        ready_ = true;
        emit connected();
    });
    connect(socket_, &QSslSocket::errorOccurred, this, [this]{ dropSocket(socket_->errorString()); });
    connect(socket_, &QSslSocket::disconnected, this, [this]{ dropSocket("Companion disconnected"); });
    connect(socket_, &QSslSocket::readyRead, this, &CompanionClient::readReplies);
    handshake_.start(timeoutMs_);
    socket_->connectToHostEncrypted(host_, port_);
}

bool CompanionClient::isReady() const { return ready_; }

void CompanionClient::stop()
{
    running_ = false;
    reconnect_.stop();
    backoffMs_ = 250;
    dropSocket("Companion stopped");
}

void CompanionClient::dropSocket(const QString &error)
{
    if (!socket_) return;
    ready_ = false;
    handshake_.stop();
    auto *socket = std::exchange(socket_, nullptr);
    socket->disconnect(this);
    socket->abort();
    socket->deleteLater();
    auto pending = std::exchange(pending_, {});
    if (running_) {
        reconnect_.start(backoffMs_);
        backoffMs_ = qMin(8000, backoffMs_ * 2);
        emit connectionError(error);
    }
    for (auto &reply : pending) reply({}, error);
}

void CompanionClient::request(const QString &method, const QJsonObject &params, Reply<QJsonObject> reply)
{
    if (!ready_ || pending_.size() >= 32) {
        reply({}, ready_ ? "Too many companion requests" : "Companion disconnected");
        return;
    }
    const auto id = QString::number(++nextId_);
    const QJsonObject frame{{"jsonrpc",AURORA_AGENT_JSONRPC},{"id",id},{"method",method},{"params",params}};
    const auto data = QJsonDocument(frame).toJson(QJsonDocument::Compact) + '\n';
    if (data.size() > frameLimit || socket_->bytesToWrite() + socket_->encryptedBytesToWrite() > frameLimit) {
        reply({}, "Companion request exceeds buffer limit");
        return;
    }
    pending_.insert(id, std::move(reply));
    QTimer::singleShot(timeoutMs_, socket_, [this, id] {
        if (pending_.contains(id)) dropSocket("Companion request timed out");
    });
    if (socket_->write(data) != data.size()) dropSocket("Companion write failed");
}

void CompanionClient::readReplies()
{
    QPointer<CompanionClient> self(this);
    const auto *source = socket_;
    while (self && source == socket_ && ready_ && socket_->canReadLine()) {
        const auto line = socket_->readLine(frameLimit + 1);
        const auto frame = QJsonDocument::fromJson(line).object();
        const auto id = frame.value("id").toString();
        const auto result = frame.value("result"), error = frame.value("error");
        const auto version = frame.value("jsonrpc").toString().toUtf8();
        const auto kind = aurora_agent_response(version.constData(), version.size(), pending_.contains(id),
            !result.isUndefined(), result.isObject(), !error.isUndefined(), error.isObject());
        if (!line.endsWith('\n') || kind == AURORA_RPC_INVALID) {
            dropSocket("Invalid companion response");
            return;
        }
        backoffMs_ = 250;
        auto reply = pending_.take(id);
        QString message;
        if (kind == AURORA_RPC_ERROR) {
            message = error.toObject().value("message").toString();
            if (message.isEmpty()) message = "Companion request failed";
        }
        reply(result.toObject(), message);
    }
    if (self && source == socket_ && ready_ && socket_->bytesAvailable() > frameLimit)
        dropSocket("Oversized companion response");
}

void CompanionClient::requestPower(bool restart, std::function<bool()> stillCurrent, Reply<bool> reply)
{
    capabilities([this, restart, stillCurrent, reply](QJsonObject caps, QString error) {
        if (!error.isEmpty()) return reply(false, error);
        const auto protocol = caps.value("protocol").toString().toUtf8();
        auto supported = aurora_agent_capabilities(protocol.constData(), protocol.size());
        for (const auto &value : caps.value("features").toArray()) {
            const auto feature = value.toString().toUtf8();
            aurora_agent_feature(&supported, feature.constData(), feature.size());
        }
        if (!supported.verified || !supported.power)
            return reply(false, QStringLiteral("unsupported"));
        if (!stillCurrent || !stillCurrent())
            return reply(false, QStringLiteral("cancelled"));
        const auto action = restart ? QStringLiteral("restart") : QStringLiteral("shutdown");
        request("system.power", {{"action", action}}, [reply, action](QJsonObject result, QString error) {
            const bool accepted = error.isEmpty() && result.value("accepted").toBool() &&
                                  result.value("action").toString() == action;
            reply(accepted, error);
        });
    });
}

void CompanionClient::capabilities(Reply<QJsonObject> reply)
{
    request("system.capabilities", {}, std::move(reply));
}

void CompanionClient::ping(Reply<QString> reply)
{
    request("ping", {}, [reply](QJsonObject result, QString error) {
        const auto value = result.value("protocol");
        if (error.isEmpty() && !value.isString()) error = "Invalid protocol response";
        reply(value.toString(), error);
    });
}

void CompanionClient::lockState(Reply<LockState> reply)
{
    request(AURORA_AGENT_LOCK_METHOD, {}, [reply](QJsonObject result, QString error) {
        const auto locked = result.value("locked"), supported = result.value("supported");
        if (error.isEmpty() && !(locked.isBool() && supported.isBool())) error = "Invalid lock state response";
        if (error.isEmpty() && supported.toBool() && !locked.toBool() && result.value("lockCurtain").toBool()) {
            // The session is locked and still needs a wake key before we can check password focus.
            reply({true, true, true, false}, {});
            return;
        }
        reply({locked.toBool(), error.isEmpty() && supported.toBool(),
               result.value("focusSupported").toBool(), result.value("passwordFocused").toBool(),
               error.isEmpty() && result.value("sessionStateKnown").toBool()}, error);
    });
}

void CompanionClient::readClipboard(Reply<QString> reply)
{
    request("clipboard.get", {}, [reply](QJsonObject result, QString error) {
        const auto value = result.value("text");
        const auto text = value.toString();
        if (error.isEmpty() && (!value.isString() || !validClipboardText(text)))
            error = "Invalid clipboard response";
        reply(error.isEmpty() ? text : QString{}, error);
    });
}

void CompanionClient::writeClipboard(const QString &text, Reply<bool> reply)
{
    if (!validClipboardText(text)) {
        reply(false, "Invalid clipboard text");
        return;
    }
    request("clipboard.set", {{"text",text}}, [reply](QJsonObject result, QString error) {
        const bool ok = error.isEmpty() && result.value("ok").toBool(false);
        if (!ok && error.isEmpty()) error = "Clipboard write failed";
        reply(ok, error);
    });
}
}
