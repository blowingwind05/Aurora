// SPDX-License-Identifier: GPL-3.0-only
#include "CompanionSession.h"
#include "aurora_session.h"
#include <QDebug>
#include <QJsonArray>
#include <QPointer>
#include <QUuid>
#include <utility>

namespace Aurora::Session {
namespace {
const char *safeConnectionError(const QString &error)
{
    // TLS backends can include arbitrary text. Only emit known, fixed diagnostics.
    for (const char *reason : {"TLS handshake timed out", "Host certificate pin mismatch",
             "Missing companion endpoint, certificate pin or client identity", "Companion disconnected",
             "No physical route to companion", "Companion request timed out", "Companion write failed", "Invalid companion response",
             "Oversized companion response", "Too many companion requests", "Companion request exceeds buffer limit",
             "Invalid clipboard response", "Clipboard write failed", "Connection refused", "Host not found",
             "The remote host closed the connection", "Network operation timed out"}) {
        if (error == QLatin1String(reason))
            return reason;
    }
    return "Unrecognized companion error";
}
}

CompanionSession::CompanionSession(QString address, quint16 port, QByteArray pin, QSslConfiguration identity,
                                   LocalClipboardAdapter local, LocalSecretStore &store, DeviceSecretKey key,
                                   AutoUnlockController::SendUnlockSecret send, AutoUnlockController::SendUnlockWake wake)
    : makeEndpoint_(local.endpoint),
      client_(std::move(address), port, std::move(pin), std::move(identity)),
      clipboard_(std::move(local), {}),
      unlock_(store, [this](AutoUnlockController::LockReply reply) {
          client_.lockState([reply](CompanionClient::LockState state, QString error) {
              reply(state.locked, state.supported, state.focusSupported, state.passwordFocused,
                    std::move(error), state.sessionStateKnown);
          });
      }, std::move(send), std::move(wake)), key_(std::move(key))
{
    pump_.setSingleShot(true);
    connect(&pump_, &QTimer::timeout, this, [this] { pumpClipboard(); });
    retry_.setSingleShot(true);
    connect(&retry_, &QTimer::timeout, this, &CompanionSession::applyPreferences);
    connect(&client_, &CompanionClient::clipboardChanged, this, &CompanionSession::receiveClipboard);
    connect(&client_, &CompanionClient::clipboardBlock, this,
            [this](const QString &id, qint64 offset, const QByteArray &bytes) {
        if (id != incoming_) return;
        // HTTP is streamed in bounded blocks. The endpoint decodes one complete
        // PNG, while file data goes straight to the manifest-backed store.
        if (png_) {
            if (!acb_valid_chunk(itemSize_, downloadPng_.size(), offset, bytes.size()))
                return clipboardFailure();
            if (!offset) downloadPng_.reserve(int(itemSize_));
            downloadPng_.append(bytes);
            if (downloadPng_.size() < itemSize_) return;
            pumpClipboard({{"chunk", QJsonObject{{"id",id}, {"offset",0}}}},
                          std::exchange(downloadPng_, QByteArray{}));
        } else {
            pumpClipboard({{"chunk", QJsonObject{{"id",id}, {"offset",double(offset)}}}}, bytes);
        }
    });
    connect(&client_, &CompanionClient::clipboardUploaded, this, [this](const QString &id) {
        if (id == outgoing_) pumpClipboard({{"applied",id}});
    });
    connect(&client_, &CompanionClient::clipboardFailed, this, [this](const QString &id) {
        if (id != incoming_ && id != outgoing_) return;
        resetItem();
        sendClipboard({{"reject",id}});
        pumpClipboard({{"reject",id}});
    });
    connect(&client_, &CompanionClient::connected, this, [this] {
        loggedConnectionErrors_.clear();
        client_.capabilities([this](QJsonObject caps, QString error) {
            if (!client_.isReady()) return; // A disconnect already set the connection message.
            if (!error.isEmpty()) {
                qWarning() << "Companion capability query failed:" << safeConnectionError(error);
                reportConnectionFailure(tr("无法读取被控端辅助功能"));
                return;
            }
            const auto protocol = caps.value("protocol").toString().toUtf8();
            auto features = aurora_agent_capabilities(protocol.constData(), protocol.size());
            if (!features.verified) {
                reportConnectionFailure(tr("无法读取被控端辅助功能"));
                return;
            }
            for (const auto &value : caps.value("features").toArray()) {
                const auto name = value.toString().toUtf8();
                aurora_agent_feature(&features, name.constData(), name.size());
            }
            capabilitiesKnown_ = true;
            clipboardSupported_ = makeEndpoint_ && caps.value("features").toArray().contains(QStringLiteral("clipboardV3"));
            lockSupported_ = features.lock_state;
            unlock_.setRemoteIsWindows(caps.value("os").toString().compare("windows", Qt::CaseInsensitive) == 0);
            connectionMessageTimer_.stop();
            connectionMessage_.clear();
            applyPreferences();
        });
    });
    connect(&client_, &CompanionClient::connectionError, this, [this](const QString &error) {
        const auto reason = safeConnectionError(error);
        if (!loggedConnectionErrors_.contains(reason)) {
            loggedConnectionErrors_.insert(reason);
            qWarning() << "Companion connection failed:" << reason;
            reportConnectionFailure(error == QLatin1String("No physical route to companion")
                ? tr("当前 Wi-Fi 或有线网络无法直连被控端辅助服务") : tr("无法连接到被控端辅助服务"));
        }
    });
    for (auto *timer : {&connectionMessageTimer_, &clipboardStatusTimer_, &unlockStatusTimer_}) {
        timer->setSingleShot(true);
        timer->setTimerType(Qt::PreciseTimer);
        timer->setInterval(4500);
    }
    connect(&connectionMessageTimer_, &QTimer::timeout, this, [this] {
        connectionMessage_.clear();
        emit stateChanged();
    });
    connect(&clipboardStatusTimer_, &QTimer::timeout, this, [this] {
        clipboardStatus_.clear();
        emit stateChanged();
    });
    connect(&unlockStatusTimer_, &QTimer::timeout, this, [this] {
        unlockStatus_.clear();
        emit stateChanged();
    });
    connect(&unlock_, &AutoUnlockController::status, this, [this](const QString &message) {
        unlockStatusTimer_.stop();
        if (message == QStringLiteral("远端桌面已解锁")) {
            qInfo() << "Companion auto-unlock:" << message;
            unlockStatus_.clear();
        } else {
            // Secret-store backends can provide their own error text.
            unlockStatus_ = message;
            if (message == QStringLiteral("播放进程拒绝了自动解锁请求，密码未发送") ||
                message == QStringLiteral("无法确认远端锁屏状态，请手动解锁") ||
                message == QStringLiteral("未检测到锁屏密码框聚焦，请手动解锁") ||
                message == QStringLiteral("自动解锁未成功，请手动输入密码") ||
                message == QStringLiteral("无法读取已保存的密码，请手动解锁"))
                qWarning() << "Companion auto-unlock:" << message;
            else if (!message.isEmpty()) {
                qWarning() << "Companion auto-unlock: credential store operation failed";
                unlockStatus_ = tr("无法读取已保存的密码，请手动解锁");
            }
            if (!unlockStatus_.isEmpty())
                unlockStatusTimer_.start();
        }
        emit stateChanged();
    });
}

CompanionSession::~CompanionSession()
{
    // Teardown must not publish UI changes into a retiring desktop connection.
    blockSignals(true);
    unlockStatusTimer_.stop();
    unlock_.resetSession();
    clipboardEnabled_ = unlockEnabled_ = false;
    enableRichClipboard(false);
    clipboard_.setEnabled(false);
    client_.stop(); // Drain callbacks while their receivers still exist.
}

void CompanionSession::start(bool clipboardEnabled, bool unlockEnabled)
{
    loggedConnectionErrors_.clear();
    // Retry an earlier synchronous connection failure on an explicit start.
    if ((clipboardEnabled_ || unlockEnabled_) && (clipboardEnabled || unlockEnabled))
        client_.start();
    setPreferences(clipboardEnabled, unlockEnabled);
}

void CompanionSession::reportConnectionFailure(const QString &message)
{
    capabilitiesKnown_ = clipboardSupported_ = lockSupported_ = false;
    connectionMessage_ = message;
    connectionMessageTimer_.start();
    applyPreferences();
}

void CompanionSession::setVideoReady(bool ready)
{
    if (videoReady_ == ready) return;
    videoReady_ = ready;
    applyPreferences();
}

void CompanionSession::setPreferences(bool clipboardEnabled, bool unlockEnabled)
{
    const bool wasNeeded = clipboardEnabled_ || unlockEnabled_;
    clipboardEnabled_ = clipboardEnabled;
    unlockEnabled_ = unlockEnabled;
    if (!unlockEnabled_) {
        unlockStatusTimer_.stop();
        unlockStatus_.clear();
    }
    const bool needed = clipboardEnabled_ || unlockEnabled_;
    if (needed && !wasNeeded) {
        connectionMessage_ = tr("正在连接被控端辅助服务…");
        client_.start();
    } else if (!needed && wasNeeded) {
        client_.stop();
        capabilitiesKnown_ = clipboardSupported_ = lockSupported_ = false;
        connectionMessageTimer_.stop();
        connectionMessage_.clear();
    }
    applyPreferences();
}

void CompanionSession::resetItem()
{
    client_.cancelTransfer();
    outgoing_.clear();
    incoming_.clear();
    png_ = false;
    downloadPng_.clear();
    uploadBlock_.clear();
    uploadOffset_ = 0;
    itemSize_ = 0;
}

void CompanionSession::enableRichClipboard(bool enabled)
{
    if (!enabled) retry_.stop();
    if (enabled == bool(endpoint_) || retry_.isActive()) return;
    const auto generation = ++clipboardGeneration_;
    pump_.stop();
    resetItem();
    session_.clear();
    if (endpoint_) {
        endpoint_->wake = {};
        endpoint_->cancel();
        endpoint_.reset();
        if (client_.isReady())
            client_.syncClipboard({{"stop",true}}, [](QJsonObject,QString){});
        return;
    }

    // Snapshot the current revision before subscribing. Changes during the
    // handshake are picked up only after the host grants a session.
    endpoint_ = makeEndpoint_();
    if (!endpoint_) return clipboardFailure();
    endpoint_->wake = [this] { pump_.start(0); };
    client_.subscribeClipboard([this,generation](QJsonObject result, QString error) {
        if (generation != clipboardGeneration_ || !client_.isReady()) return;
        if (!error.isEmpty()) return clipboardFailure();
        session_ = result.value("session").toString();
        pump_.start(0);
    });
}

void CompanionSession::clipboardFailure()
{
    enableRichClipboard(false);
    if (client_.isReady() && clipboardEnabled_ && videoReady_) retry_.start(1200);
    clipboardStatus_ = tr("无法同步剪贴板");
    clipboardStatusTimer_.start();
    emit stateChanged();
}

void CompanionSession::sendClipboard(QJsonObject message)
{
    if (session_.isEmpty() || message.isEmpty()) return;
    const auto generation = clipboardGeneration_;
    client_.syncClipboard(message, [this,generation](QJsonObject result, QString error) {
        if (generation != clipboardGeneration_ || !client_.isReady()) return;
        if (!error.isEmpty()) return clipboardFailure();
        receiveClipboard(result);
    });
}

void CompanionSession::receiveClipboard(QJsonObject incoming)
{
    if (session_.isEmpty()) return;
    if (!incoming.take("ok").toBool()) return clipboardFailure();
    for (auto it = incoming.constBegin(); it != incoming.constEnd(); ++it) {
        if (it.key() == "offer") continue;
        if (it.key() == "cancel" && it.value().isBool()) continue;
        if (it.key() != "pull" && it.key() != "applied" && it.key() != "reject" && it.key() != "offered")
            return clipboardFailure();
        const auto id = it.value().toString();
        if (id.size() != 36 || QUuid(id).isNull()) return clipboardFailure();
    }
    if (incoming.value("cancel").toBool() || incoming.contains("offer")) resetItem();
    if (incoming.contains("offer")) {
        auto offer = incoming.value("offer").toObject();
        const auto id = offer.value("id").toString();
        if (id.size() != 36 || QUuid(id).isNull() || offer.contains("inline")) return clipboardFailure();
        const auto size = offer.value("size").toDouble(-1);
        if (size < 0 || size > (16LL << 30) || qint64(size) != size) return clipboardFailure();
        incoming_ = id;
        itemSize_ = qint64(size);
        const auto kind = offer.value("kind").toString();
        if (kind == "text") {
            if (offer.size() != 4 || !offer.value("text").isString()) return clipboardFailure();
            const auto text = offer.take("text").toString().toUtf8();
            if (text.size() != itemSize_ || text.size() > ACB_MAX_BYTES)
                return clipboardFailure();
            offer.insert("inline", QString::fromLatin1(text.toBase64()));
            incoming.insert("offer",offer);
        } else if (kind == "png") {
            if (offer.size() != 3 || !acb_valid_offer(ACB_PNG, itemSize_, -1)) return clipboardFailure();
            png_ = true;
        } else if (kind != "files" || offer.size() != 4 || !offer.value("entries").isArray()) {
            return clipboardFailure();
        }
    }
    if (incoming.contains("reject")) {
        const auto id = incoming.value("reject").toString();
        if (!id.isEmpty() && (id == outgoing_ || id == incoming_)) resetItem();
        clipboardStatus_ = tr("剪贴板内容未能同步");
        clipboardStatusTimer_.start();
        QPointer<CompanionSession> guard(this);
        emit stateChanged();
        if (!guard) return;
    }
    incoming.remove("offered");
    if (!incoming.isEmpty()) pumpClipboard(incoming);
}

void CompanionSession::pumpClipboard(const QJsonObject &incoming, QByteArray body)
{
    if (!endpoint_ || session_.isEmpty() || !client_.isReady()) return;
    const auto generation = clipboardGeneration_;
    auto endpoint = endpoint_;
    QPointer<CompanionSession> guard(this);
    auto message = endpoint->exchange(incoming, &body);
    if (!guard || generation != clipboardGeneration_) return;
    if (!message.take("ok").toBool()) return clipboardFailure();

    // The endpoint's blocks are a local adapter only. Neither inline data nor
    // chunk messages are ever sent over the control connection.
    if (message.contains("offer") || message.value("cancel").toBool()) resetItem();
    if (message.contains("offer")) {
        auto offer = message.value("offer").toObject();
        outgoing_ = offer.value("id").toString();
        itemSize_ = qint64(offer.value("size").toDouble());
        png_ = offer.value("kind") == "png";
        const auto encoded = offer.take("inline");
        if (offer.value("kind") == "text")
            offer.insert("text",QString::fromUtf8(QByteArray::fromBase64(encoded.toString().toLatin1())));
        message.insert("offer",offer);
    }
    const auto pull = message.take("pull").toString();
    if (!pull.isEmpty() && pull == incoming_) client_.transferClipboard(session_, pull, itemSize_);

    if (message.contains("chunk")) {
        const auto chunk = message.take("chunk").toObject();
        const auto id = chunk.value("id").toString();
        if (id != outgoing_ || !uploadBlock_.isEmpty() || body.isEmpty() ||
            chunk.value("offset").toDouble(-1) != double(uploadOffset_) ||
            (png_ && body.size() != itemSize_)) return clipboardFailure();
        uploadBlock_ = std::move(body);
        if (!uploadOffset_) {
            client_.transferClipboard(session_, id, itemSize_, [this,guard,generation,id](qint64 offset) -> QByteArray {
                if (!guard || generation != clipboardGeneration_ || id != outgoing_) return {};
                if (offset != uploadOffset_) return {};
                if (uploadBlock_.isEmpty()) pumpClipboard();
                if (!guard || generation != clipboardGeneration_ || id != outgoing_) return {};
                // Keep TLS backpressure and cancellation even for a whole PNG.
                auto bytes = png_ ? uploadBlock_.mid(int(offset), ACB_BLOCK_BYTES)
                                  : std::exchange(uploadBlock_, QByteArray{});
                uploadOffset_ += bytes.size();
                if (uploadOffset_ == itemSize_) uploadBlock_.clear();
                return bytes;
            });
        }
    }
    const auto rejected = message.value("reject").toString();
    if (!rejected.isEmpty() && (rejected == incoming_ || rejected == outgoing_)) resetItem();
    sendClipboard(message);
}

void CompanionSession::applyPreferences()
{
    const bool clipboard = clipboardEnabled_ && clipboardSupported_;
    enableRichClipboard(clipboard && videoReady_);
    unlock_.playbackReady(key_, unlockEnabled_, videoReady_ && lockSupported_);
    emit stateChanged();
}

QString CompanionSession::clipboardMessage() const
{
    if (!clipboardEnabled_) return {};
    if (!connectionMessage_.isEmpty()) return connectionMessage_;
    return capabilitiesKnown_ && !clipboardSupported_ ? tr("被控端不支持剪贴板同步") : clipboardStatus_;
}

QString CompanionSession::unlockMessage() const
{
    if (!unlockEnabled_) return {};
    if (!unlockStatus_.isEmpty()) return unlockStatus_;
    if (!connectionMessage_.isEmpty()) return connectionMessage_;
    return capabilitiesKnown_ && !lockSupported_ ? tr("被控端不支持锁屏状态查询") : QString{};
}
} // namespace Aurora::Session
