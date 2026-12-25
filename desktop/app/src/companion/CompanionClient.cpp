// SPDX-License-Identifier: GPL-3.0-only
#include "CompanionClient.h"
#include "../platform/DirectNetwork.h"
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
#include <QRandomGenerator>
#include <QUuid>
#include "../../../runtime/host/aurora_ws.h"

namespace ws = aurora::ws;

namespace Aurora {
namespace {
constexpr int frameLimit = 4 * 1024 * 1024;

bool validUuid(const QString &value)
{
    const QUuid uuid(value);
    return !uuid.isNull() && uuid.toString(QUuid::WithoutBraces) == value.toLower();
}

bool validClipboardText(const QString &text)
{
    if (text.size() > ACB_MAX_BYTES) return false;
    const auto bytes = text.toUtf8();
    return aurora_clipboard_valid_text(bytes.constData(), bytes.size());
}
}

struct CompanionClient::Wire {
    ws::Reader reader{false};
    std::string expectedAccept;
    QByteArray input;
};

CompanionClient::~CompanionClient()
{
    cancelTransfer();
    if (socket_) socket_->disconnect(this);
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
    idle_.setSingleShot(true);
    idle_.setInterval(20000);
    idle_.setTimerType(Qt::PreciseTimer);
    connect(&idle_, &QTimer::timeout, this, [this] {
        if (ready_) ping([](QString, QString) {});
    });
    reconnect_.setSingleShot(true);
    handshake_.setSingleShot(true);
    connect(&reconnect_, &QTimer::timeout, this, &CompanionClient::connectSocket);
    connect(&handshake_, &QTimer::timeout, this, [this]{ dropSocket("TLS handshake timed out"); });
}

void CompanionClient::start()
{
    if (running_) return;
    if (pin_.size() != 32 || identity_.localCertificate().isNull() || identity_.privateKey().isNull() ||
        host_.isEmpty() || host_.contains('\r') || host_.contains('\n') || !port_) {
        emit connectionError("Missing companion endpoint, certificate pin or client identity");
        return;
    }
    running_ = true;
    connectSocket();
}

std::string CompanionClient::authority() const
{
    const auto host = host_.contains(':') ? "[" + host_ + "]" : host_;
    return (host + ":" + QString::number(port_)).toStdString();
}

// Use the very same client identity and peer pin for every data connection.
QSslSocket *CompanionClient::newSocket(std::function<void()> encrypted, std::function<void(QString)> failed)
{
    auto *socket = new QSslSocket(this);
    socket->setProxy(QNetworkProxy::NoProxy);
    socket->setReadBufferSize(frameLimit + 1);
    socket->setSslConfiguration(identity_);
    const auto pinned = [this, socket] {
        const auto peer = socket->peerCertificate();
        return !peer.isNull() && peer.digest(QCryptographicHash::Sha256) == pin_;
    };
    connect(socket, qOverload<const QList<QSslError> &>(&QSslSocket::sslErrors), this,
            [socket, pinned, failed](const QList<QSslError> &errors) {
        if (!pinned()) {
            failed("Host certificate pin mismatch");
            return;
        }
        // The pinned host may be reached via an IP address or relay alias.
        const auto peer = socket->peerCertificate();
        for (const auto &error : errors) {
            if (error.error() == QSslError::HostNameMismatch) continue;
            if (error.certificate() != peer ||
                (error.error() != QSslError::SelfSignedCertificate && error.error() != QSslError::CertificateUntrusted))
                return;
        }
        socket->ignoreSslErrors(errors);
    });
    connect(socket, &QSslSocket::encrypted, this, [socket, pinned, failed, encrypted] {
        if (!pinned()) {
            failed("Host certificate pin mismatch");
            return;
        }
        socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        encrypted();
    });
    connect(socket, &QSslSocket::errorOccurred, this, [socket, failed]{ failed(socket->errorString()); });
    connect(socket, &QSslSocket::disconnected, this, [failed]{ failed("Companion disconnected"); });
    return socket;
}

void CompanionClient::connectSocket()
{
    wire_ = std::make_unique<Wire>();
    socket_ = newSocket([this] {
        quint32 random[4];
        QRandomGenerator::system()->fillRange(random, 4);
        const auto key = QByteArray(reinterpret_cast<const char *>(random), sizeof(random)).toBase64().toStdString();
        wire_->expectedAccept = ws::acceptKey(key);
        const auto header = QByteArray::fromStdString(ws::upgradeRequest(authority(), key));
        if (header.isEmpty() || socket_->write(header) != header.size()) dropSocket("Companion write failed");
    }, [this](QString error) { dropSocket(error); });
    if (!DirectNetwork::prepareTcp(*socket_, QHostAddress(host_)))
        return dropSocket("No physical route to companion");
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
    idle_.stop();
    cancelTransfer();
    wire_.reset();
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
    const auto data = QJsonDocument(frame).toJson(QJsonDocument::Compact);
    if (data.size() > frameLimit || socket_->bytesToWrite() + socket_->encryptedBytesToWrite() > 6 * frameLimit) {
        reply({}, "Companion request exceeds buffer limit");
        return;
    }
    pending_.insert(id, std::move(reply));
    QTimer::singleShot(timeoutMs_, this, [this, id] {
        if (pending_.contains(id)) dropSocket("Companion request timed out");
    });
    idle_.start();
    if (!sendFrame(1, data)) dropSocket("Companion write failed");
}

bool CompanionClient::sendFrame(int opcode, const QByteArray &data)
{
    const auto bytes = ws::frame(opcode, data.toStdString(), QRandomGenerator::system()->generate());
    return !bytes.empty() && socket_->write(bytes.data(), qint64(bytes.size())) == qint64(bytes.size());
}

void CompanionClient::readReplies()
{
    QPointer<CompanionClient> self(this);
    auto *source = socket_;
    wire_->input += source->readAll();
    while (self && source == socket_) {
        auto &input = wire_->input;
        const std::string_view view(input.constData(), size_t(input.size()));
        size_t consumed = 0;
        if (!ready_) {
            ws::Http response;
            const auto status = ws::parseHttp(view, response, consumed);
            if (status == ws::Status::More && input.size() <= 16384) return;
            if (status != ws::Status::Ready || response.status != 101 ||
                response.key != wire_->expectedAccept)
                return dropSocket("Invalid companion response");
            input.remove(0, int(consumed));
            handshake_.stop();
            ready_ = true;
            idle_.start();
            emit connected();
            continue;
        }
        int opcode = 0;
        std::string payload;
        const auto status = wire_->reader.next(view, consumed, opcode, payload);
        if (status == ws::Status::More && input.size() <= frameLimit + 14) return;
        if (status != ws::Status::Ready || !consumed || payload.size() > frameLimit)
            return dropSocket("Invalid companion response");
        input.remove(0, int(consumed));
        if (opcode == 0 || opcode == 10) continue;
        const auto data = QByteArray::fromStdString(payload);
        if (opcode == 9) {
            if (!sendFrame(10, data)) return dropSocket("Companion write failed");
            continue;
        }
        if (opcode == 8) {
            sendFrame(8, data);
            if (self && source == socket_) source->flush();
            if (self && source == socket_) dropSocket("Companion disconnected");
            return;
        }
        if (opcode != 1 || data.contains('\n') || data.contains('\r') ||
            QString::fromUtf8(data.constData(), data.size()).toUtf8() != data)
            return dropSocket("Invalid companion response");
        idle_.start();
        const auto frame = QJsonDocument::fromJson(data).object();
        if (!frame.contains("id") && frame.value("jsonrpc") == AURORA_AGENT_JSONRPC &&
            frame.value("method") == "clipboard.changed" && frame.value("params").isObject() &&
            !frame.contains("result") && !frame.contains("error")) {
            emit clipboardChanged(frame.value("params").toObject());
            continue;
        }
        const auto id = frame.value("id").toString();
        const auto result = frame.value("result"), error = frame.value("error");
        const auto version = frame.value("jsonrpc").toString().toUtf8();
        const auto kind = aurora_agent_response(version.constData(), version.size(), pending_.contains(id),
            !result.isUndefined(), result.isObject(), !error.isUndefined(), error.isObject());
        if (frame.contains("method") || kind == AURORA_RPC_INVALID) {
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
}

void CompanionClient::requestPower(const QString &action, std::function<bool()> stillCurrent, Reply<bool> reply)
{
    if (action != "lock" && action != "restart" && action != "shutdown")
        return reply(false, QStringLiteral("unsupported"));
    capabilities([this, action, stillCurrent, reply](QJsonObject caps, QString error) {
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

void CompanionClient::subscribeClipboard(Reply<QJsonObject> reply)
{
    request("clipboard.subscribe", {}, [reply](QJsonObject result, QString error) {
        if (error.isEmpty() && (!result.value("ok").toBool() || !validUuid(result.value("session").toString())))
            error = "Invalid clipboard response";
        reply(result, error);
    });
}

// ClipboardEndpoint owns one current item. A replacement invalidates its data
// socket immediately, without disturbing the WebSocket or any pending RPC.
struct CompanionClient::Transfer : QObject {
    QSslSocket *socket = nullptr;
    QString id;
    qint64 size = 0, offset = 0, responseLength = -1;
    QByteArray input;
    QTimer deadline, resume;
    std::function<QByteArray(qint64)> readBlock;
};

void CompanionClient::cancelTransfer()
{
    auto *t = std::exchange(transfer_, nullptr);
    if (!t) return;
    t->deadline.stop();
    t->resume.stop();
    t->socket->disconnect(this);
    t->socket->abort();
    t->deleteLater();
}

void CompanionClient::failTransfer()
{
    if (!transfer_) return;
    const auto id = transfer_->id;
    cancelTransfer();
    emit clipboardFailed(id);
}

void CompanionClient::transferClipboard(const QString &session, const QString &id, qint64 size,
                                       std::function<QByteArray(qint64)> readBlock)
{
    cancelTransfer();
    if (!ready_ || !validUuid(session) || !validUuid(id) || size <= 0 || size > (16LL << 30)) {
        emit clipboardFailed(id);
        return;
    }
    auto *t = transfer_ = new Transfer;
    t->setParent(this);
    t->id = id;
    t->size = size;
    t->readBlock = std::move(readBlock);
    t->deadline.setSingleShot(true);
    t->resume.setSingleShot(true);
    connect(&t->deadline, &QTimer::timeout, this, &CompanionClient::failTransfer);
    connect(&t->resume, &QTimer::timeout, this, &CompanionClient::writeTransfer);
    t->socket = newSocket([this, t, session] {
        const auto header = QByteArray::fromStdString(ws::request(t->readBlock ? "PUT" : "GET",
            authority(), t->id.toStdString(), session.toStdString(), t->readBlock ? t->size : 0));
        t->deadline.start();
        if (header.isEmpty() || t->socket->write(header) != header.size()) return failTransfer();
        if (t->readBlock) t->resume.start(0);
    }, [this](QString) { failTransfer(); });
    t->socket->setParent(t);
    if (!DirectNetwork::prepareTcp(*t->socket, QHostAddress(host_)))
        return failTransfer();
    connect(t->socket, &QSslSocket::readyRead, this, &CompanionClient::readTransfer);
    connect(t->socket, &QSslSocket::encryptedBytesWritten, this, [t](qint64 count) {
        if (count <= 0 || !t->socket->isEncrypted() || !t->readBlock) return;
        t->deadline.start();
        if (t->offset < t->size && !t->resume.isActive()) t->resume.start(0);
    });
    t->deadline.start(timeoutMs_);
    t->socket->connectToHostEncrypted(host_, port_);
}

void CompanionClient::writeTransfer()
{
    auto *t = transfer_;
    if (!t || !t->readBlock || t->offset == t->size) return;
    if (t->socket->bytesToWrite() + t->socket->encryptedBytesToWrite() >= 2 * ACB_BLOCK_BYTES) return;
    // One local block per event-loop turn. Clipboard access can re-enter Qt.
    QPointer<CompanionClient> self(this);
    const auto read = t->readBlock;
    const auto bytes = read(t->offset);
    if (!self || t != transfer_) return;
    if (!acb_valid_chunk(t->size, t->offset, t->offset, bytes.size())) return failTransfer();
    t->offset += bytes.size();
    if (t->socket->write(bytes) != bytes.size()) return failTransfer();
    if (t->offset < t->size) t->resume.start(0);
}

void CompanionClient::readTransfer()
{
    auto *t = transfer_;
    t->input += t->socket->readAll();
    if (t->responseLength < 0) {
        ws::Http response;
        size_t consumed = 0;
        const auto status = ws::parseHttp({t->input.constData(), size_t(t->input.size())}, response, consumed);
        if (status == ws::Status::More && t->input.size() <= 16384) return;
        if (status != ws::Status::Ready || response.status != 200 ||
            (t->readBlock ? (t->offset != t->size || !response.length || response.length > 4096)
                          : response.length != uint64_t(t->size))) return failTransfer();
        const auto type = t->readBlock ? "application/json" : "application/octet-stream";
        int matches = 0;
        for (const auto &line : t->input.left(int(consumed)).toLower().split('\n')) {
            if (!line.startsWith("content-type:")) continue;
            if (line.mid(13).split(';').first().trimmed() != type) return failTransfer();
            ++matches;
        }
        if (matches != 1) return failTransfer();
        t->responseLength = qint64(response.length);
        t->input.remove(0, int(consumed));
    }
    t->deadline.start();
    const auto id = t->id;
    if (t->readBlock) {
        if (t->input.size() < t->responseLength) return;
        const auto reply = QJsonDocument::fromJson(t->input).object();
        if (t->input.size() != t->responseLength || !reply.value("ok").toBool() ||
            reply.value("applied").toString() != id) return failTransfer();
        cancelTransfer();
        emit clipboardUploaded(id);
        return;
    }
    if (t->input.size() > t->size - t->offset) return failTransfer();
    QPointer<CompanionClient> self(this);
    while (self && t == transfer_ && !t->input.isEmpty()) {
        const auto bytes = t->input.left(ACB_BLOCK_BYTES);
        t->input.remove(0, bytes.size());
        const auto offset = t->offset;
        t->offset += bytes.size();
        if (t->offset == t->size) cancelTransfer();
        emit clipboardBlock(id, offset, bytes);
    }
}

void CompanionClient::syncClipboard(const QJsonObject &message, Reply<QJsonObject> reply)
{
    if (message.isEmpty() || message.contains("chunk") || message.contains("pull") ||
        message.value("offer").toObject().contains("inline"))
        return reply({}, "Invalid clipboard request");
    request("clipboard.sync", message, std::move(reply));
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
