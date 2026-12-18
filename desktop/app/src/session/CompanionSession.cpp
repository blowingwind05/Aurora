// SPDX-License-Identifier: GPL-3.0-only
#include "CompanionSession.h"
#include "aurora_session.h"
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
              reply(state.locked, state.supported, state.focusSupported, state.passwordFocused,
                    std::move(error), state.sessionStateKnown);
          });
      }, std::move(send), std::move(wake)), key_(std::move(key))
{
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
            clipboardSupported_ = features.clipboard;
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
            reportConnectionFailure(tr("无法连接到被控端辅助服务"));
        }
    });
    connect(&clipboard_, &ClipboardSyncEngine::statusMessageChanged, this, [this] {
        const auto message = clipboard_.statusMessage();
        if (message == QStringLiteral("剪贴板文本超过 256 KB，已跳过同步"))
            qWarning() << "Companion clipboard sync: clipboard text exceeds size limit";
        else if (!message.isEmpty())
            qWarning() << "Companion clipboard sync failed:" << safeConnectionError(message);
        clipboardStatusTimer_.stop();
        clipboardStatus_ = message.isEmpty() || message == QStringLiteral("剪贴板文本超过 256 KB，已跳过同步")
            ? message : tr("无法同步剪贴板");
        if (!message.isEmpty())
            clipboardStatusTimer_.start();
        emit stateChanged();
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
