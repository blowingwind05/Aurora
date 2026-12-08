// SPDX-License-Identifier: GPL-3.0-only
#include "CompanionSession.h"
#include <QCryptographicHash>
#include <QDebug>
#include <QJsonArray>

namespace Aurora::Session {
namespace {
const char *safeConnectionError(const QString &error)
{
    // TLS backends can include arbitrary text. Only emit known, fixed diagnostics.
    for (const char *reason : {"TLS handshake timed out", "Host certificate pin mismatch",
             "Missing companion endpoint, certificate pin or client identity", "Companion disconnected",
             "Companion request timed out", "Companion write failed", "Invalid companion response",
             "Oversized companion response", "Connection refused", "Host not found",
             "The remote host closed the connection", "Network operation timed out"}) {
        if (error == QLatin1String(reason))
            return reason;
    }
    return "Socket or TLS error";
}
}

CompanionSession::CompanionSession(QString address, quint16 port, QByteArray pin, QSslConfiguration identity,
                                   LocalClipboardAdapter local, LocalSecretStore &store, DeviceSecretKey key,
                                   AutoUnlockController::SendUnlockSecret send)
    : client_(std::move(address), port, std::move(pin), std::move(identity)),
      clipboard_(std::move(local), {
          [this](RemoteClipboardTransport::ReadDone done) {
              client_.readClipboard([done](QString text, QString error) { done(error, text); });
          },
          [this](const QString &text, RemoteClipboardTransport::WriteDone done) {
              client_.writeClipboard(text, [done](bool, QString error) { done(error); });
          }}),
      unlock_(store, [this](AutoUnlockController::LockReply reply) {
          client_.lockState([reply](CompanionClient::LockState state, QString error) {
              reply(state.locked, state.supported, error);
          });
      }, std::move(send)), key_(std::move(key))
{
    connect(&client_, &CompanionClient::connected, this, [this] {
        loggedConnectionErrors_.clear();
        client_.capabilities([this](QJsonObject caps, QString error) {
            if (!client_.isReady()) return; // A disconnect already set the connection message.
            const auto features = caps.value("features").toArray();
            clipboardSupported_ = error.isEmpty() && features.contains("clipboard");
            lockSupported_ = error.isEmpty() && features.contains("lockState");
            connectionMessage_ = error.isEmpty() ? QString{} : tr("无法读取被控端辅助功能");
            applyPreferences();
        });
    });
    connect(&client_, &CompanionClient::connectionError, this, [this](const QString &error) {
        const auto digest = QCryptographicHash::hash(error.toUtf8(), QCryptographicHash::Sha256);
        if (!loggedConnectionErrors_.contains(digest)) {
            loggedConnectionErrors_.insert(digest);
            qWarning() << "Companion connection failed:" << safeConnectionError(error);
        }
        clipboardSupported_ = lockSupported_ = false;
        connectionMessage_ = tr("无法连接到被控端辅助服务");
        applyPreferences();
    });
    connect(&clipboard_, &ClipboardSyncEngine::statusMessageChanged, this, &CompanionSession::stateChanged);
    connect(&unlock_, &AutoUnlockController::status, this, [this](const QString &message) {
        unlockStatus_ = message;
        emit stateChanged();
    });
}

CompanionSession::~CompanionSession()
{
    // Teardown must not publish UI changes into a retiring desktop connection.
    blockSignals(true);
    unlock_.resetSession();
    clipboardEnabled_ = unlockEnabled_ = false;
    clipboard_.setEnabled(false);
    client_.stop(); // Drain callbacks while their receivers still exist.
}

void CompanionSession::start(bool clipboardEnabled, bool unlockEnabled)
{
    loggedConnectionErrors_.clear();
    connectionMessage_ = tr("正在连接被控端辅助服务…");
    setPreferences(clipboardEnabled, unlockEnabled);
    client_.start();
}

void CompanionSession::setVideoReady(bool ready)
{
    if (videoReady_ == ready) return;
    videoReady_ = ready;
    applyPreferences();
}

void CompanionSession::setPreferences(bool clipboardEnabled, bool unlockEnabled)
{
    clipboardEnabled_ = clipboardEnabled;
    unlockEnabled_ = unlockEnabled;
    if (!unlockEnabled_)
        unlockStatus_.clear();
    applyPreferences();
}

void CompanionSession::applyPreferences()
{
    clipboard_.setEnabled(clipboardEnabled_ && clipboardSupported_);
    unlock_.playbackReady(key_, unlockEnabled_, videoReady_ && lockSupported_);
    emit stateChanged();
}

QString CompanionSession::clipboardMessage() const
{
    if (!clipboardEnabled_) return {};
    if (!connectionMessage_.isEmpty()) return connectionMessage_;
    return clipboardSupported_ ? clipboard_.statusMessage() : tr("被控端不支持剪贴板同步");
}

QString CompanionSession::unlockMessage() const
{
    if (!unlockEnabled_) return {};
    if (!unlockStatus_.isEmpty()) return unlockStatus_;
    if (!connectionMessage_.isEmpty()) return connectionMessage_;
    return lockSupported_ ? QString{} : tr("被控端不支持锁屏状态查询");
}
} // namespace Aurora::Session
