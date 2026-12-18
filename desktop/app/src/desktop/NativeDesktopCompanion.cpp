// SPDX-License-Identifier: GPL-3.0-only
#include "NativeDesktop.h"
#include "adaptors/stream/StreamIdentity.h"
#include "ui/StreamSessionWindow.h"

#include <QApplication>
#include <QClipboard>
#include <QDebug>
#include <utility>

using Aurora::DeviceSecretKey;
using Aurora::Preferences::StreamPreferences;
using Aurora::Session::SessionSupervisor;

void NativeDesktop::initializeCompanion()
{
    connect(sessionSupervisor.get(), &SessionSupervisor::phaseChanged, this, &NativeDesktop::attachCompanion);
    connect(&sessionWindow, &StreamSessionWindow::clipboardSyncRequested, this, &NativeDesktop::changeClipboardSync);
    connect(&sessionWindow, &StreamSessionWindow::manageUnlockPasswordRequested, this, [this](bool enableAfterSave) {
        if (ownsConnection() && connection->launched && sessionSupervisor->phase() == SessionSupervisor::Phase::Streaming)
            sessionWindow.openUnlockDialog(connection->attempt, connection->name, enableAfterSave);
    });
    connect(sessionSupervisor.get(), &SessionSupervisor::manageUnlockPasswordRequested,
            &sessionWindow, &StreamSessionWindow::manageUnlockPasswordRequested);
    connect(&sessionWindow, &StreamSessionWindow::unlockDialogClosed, this, [this] {
        ++unlockDialogRevision_;
        publishCompanionState();
    });
    connect(sessionSupervisor.get(), &SessionSupervisor::companionUiReady, this, &NativeDesktop::publishCompanionState);
    connect(sessionSupervisor.get(), &SessionSupervisor::playbackActivated, &sessionWindow, &StreamSessionWindow::activated);
    connect(&sessionWindow, &StreamSessionWindow::autoUnlockRequested, this, [this](bool enabled) {
        if (!ownsConnection()) return;
        if (enabled && !hasUnlockPassword_)
            emit sessionWindow.manageUnlockPasswordRequested(true);
        else
            updateUnlockPassword(connection->peerId, enabled, {}, false);
    });
    connect(&sessionWindow, &StreamSessionWindow::saveUnlockPasswordRequested, this,
            [this](bool enabled, const QString &password) {
        if (ownsConnection()) updateUnlockPassword(connection->peerId, enabled, password, false);
    });
    connect(&sessionWindow, &StreamSessionWindow::clearUnlockPasswordRequested, this, [this] {
        if (ownsConnection()) updateUnlockPassword(connection->peerId, false, {}, true);
    });
}

void NativeDesktop::attachCompanion()
{
    if (!ownsConnection() || !connection->launched || sessionSupervisor->phase() != SessionSupervisor::Phase::Streaming) {
        sessionWindow.closeUnlockDialog();
        companion_.reset();
        return;
    }
    if (companion_) return;
    const auto port = sessionSupervisor->companionPort();
    const auto &route = sessionSupervisor->activeRoute();
    const auto identity = Aurora::Stream::readControllerIdentity(connection->prepared->executable);
    companionUnavailable_.clear();
    clipboardSaveError_.clear();
    if (!port || route.address.isNull() || !identity || !secretStore_) {
        companionUnavailable_ = tr("辅助服务不可用：缺少已验证的连接地址或控制端凭据");
        publishCompanionState();
        return;
    }
    const DeviceSecretKey key{connection->account.tailnetId, connection->account.ownerId, connection->peerId};
    const auto attempt = connection->attempt;
    companion_ = std::make_unique<Aurora::Session::CompanionSession>(route.address.toString(), port,
        route.certificateSha256, *identity, Aurora::Session::nativeLocalClipboardAdapter(), *secretStore_, key,
        [this, attempt](const QByteArray &secret, Aurora::UnlockInputMode mode) {
            if (!ownsConnection() || connection->attempt != attempt || connection->unlockHandedOff || !autoUnlockEnabled_)
                return false;
            // This latch survives worker restarts, route recovery and companion reconnects.
            if (!sessionSupervisor->sendUnlockInput(secret, mode)) return false;
            connection->unlockHandedOff = true;
            return true;
        }, [this, attempt] {
            return ownsConnection() && connection->attempt == attempt && !connection->unlockHandedOff &&
                autoUnlockEnabled_ && sessionSupervisor->sendUnlockWake();
        });
    connect(sessionSupervisor.get(), &SessionSupervisor::videoReadyChanged, companion_.get(), [this] {
        companion_->setVideoReady(sessionSupervisor->videoReady());
    });
    connect(sessionSupervisor.get(), &SessionSupervisor::unlockInputAcknowledged,
            companion_.get(), &Aurora::Session::CompanionSession::acknowledgeUnlockInput);
    connect(sessionSupervisor.get(), &SessionSupervisor::unlockWakeAcknowledged,
            companion_.get(), &Aurora::Session::CompanionSession::acknowledgeUnlockWake);
    companion_->setVideoReady(sessionSupervisor->videoReady());
    auto &clipboard = companion_->clipboard();
    connect(QApplication::clipboard(), &QClipboard::dataChanged, &clipboard,
            &Aurora::Session::ClipboardSyncEngine::notifyLocalClipboardChanged);
    connect(&sessionWindow, &StreamSessionWindow::activated, &clipboard, &Aurora::Session::ClipboardSyncEngine::syncNow);
    connect(companion_.get(), &Aurora::Session::CompanionSession::stateChanged, this, &NativeDesktop::publishCompanionState);
    companion_->start(clipboardEnabled_, autoUnlockEnabled_ && !connection->unlockHandedOff);
}

void NativeDesktop::refreshCompanionPreferences()
{
    if (!ownsConnection()) return;
    const DeviceSecretKey key{connection->account.tailnetId, connection->account.ownerId, connection->peerId};
    const auto settings = StreamPreferences::forDevice(directory, key.tailnetId, key.ownerId, key.hostId).read();
    clipboardEnabled_ = settings.value("clipboard-sync") == "on";
    autoUnlockEnabled_ = settings.value("auto-unlock") == "on";
    unlockReadError_.clear();
    hasUnlockPassword_ = secretStore_ && secretStore_->hasPassword(key, &unlockReadError_);
    if (!unlockReadError_.isEmpty())
        qWarning().noquote() << unlockReadError_;
    for (const auto *option : {"clipboard-sync", "auto-unlock"})
        connection->playbackPreferences.overrides.insert(option, settings.value(option));
    if (companion_) companion_->setPreferences(clipboardEnabled_, autoUnlockEnabled_);
    publishCompanionState();
}

void NativeDesktop::publishCompanionState()
{
    auto clipboard = companion_ ? companion_->clipboardMessage() : companionUnavailable_;
    auto unlock = companion_ ? companion_->unlockMessage() : companionUnavailable_;
    if (autoUnlockEnabled_ && !hasUnlockPassword_)
        unlock = tr("请先保存此设备的解锁密码");
    const auto passwordError = unlockSaveError_.isEmpty() ? unlockReadError_ : unlockSaveError_;
    if (!passwordError.isEmpty()) unlock = passwordError;
    if (!clipboardSaveError_.isEmpty()) clipboard = clipboardSaveError_;
    const auto general = snapshot.value(QStringLiteral("generalSettings")).toMap();
    const QVariantMap state{{"clipboardEnabled", clipboardEnabled_}, {"autoUnlockEnabled", autoUnlockEnabled_},
        {"networkPath", streamPathLabel()},
        {"hasUnlockPassword", hasUnlockPassword_}, {"clipboardSyncMessage", clipboard}, {"autoUnlockMessage", unlock},
        {"fullScreenFloatingBall", general.value("fullScreenFloatingBall", true)},
        {"fullScreenTopBarReveal", general.value("fullScreenTopBarReveal", true)},
        {"adaptiveBitrateEnabled", general.value("adaptiveBitrateEnabled", true)},
        {"topBarRevealFeedback", general.value("fullScreenTopBarRevealFeedback").toString()},
        {"floatingBallFeedback", general.value("floatingBallFeedback").toString()},
        {"unlockPasswordError", passwordError}, {"unlockDialogRevision", unlockDialogRevision_}};
    sessionWindow.setCompanionState(state);
    sessionSupervisor->publishCompanionState(state);
}

void NativeDesktop::changeClipboardSync(bool enabled)
{
    if (!ownsConnection() || !connection->launched) return;
    const auto &account = connection->account;
    clipboardSaveError_.clear();
    if (!StreamPreferences::forDevice(directory, account.tailnetId, account.ownerId, connection->peerId)
            .set("clipboard-sync", enabled ? "on" : "off")) {
        clipboardSaveError_ = tr("无法保存剪贴板设置");
        publishCompanionState();
        reportConnection(clipboardSaveError_, true);
        return;
    }
    refreshCompanionPreferences();
}

bool NativeDesktop::catalogContains(const QString &deviceId, int epoch) const
{
    if (epoch != deviceEpoch || !catalogAccount || !(catalogAccount == tailnetStatus.account) ||
        tailnetSwitch || tailnetVerification || tailnetConfirmation)
        return false;
    for (const auto &entry : snapshot.value("devices").toList())
        if (entry.toMap().value("deviceId").toString() == deviceId) return true;
    return false;
}

void NativeDesktop::saveAutoUnlock(const QString &deviceId, int epoch, bool enabled, const QString &password)
{
    if (catalogContains(deviceId, epoch)) updateUnlockPassword(deviceId, enabled, password, false);
}

void NativeDesktop::clearUnlockPassword(const QString &deviceId, int epoch)
{
    if (catalogContains(deviceId, epoch)) updateUnlockPassword(deviceId, false, {}, true);
}

void NativeDesktop::updateUnlockPassword(const QString &deviceId, bool enabled, const QString &password, bool clear)
{
    if (!tailnetStatus.account) return;
    const auto &account = *tailnetStatus.account;
    const DeviceSecretKey key{account.tailnetId, account.ownerId, deviceId};
    QString secretError;
    bool ok = bool(secretStore_);
    if (ok && clear) ok = secretStore_->clearPassword(key, &secretError);
    if (ok && !password.isEmpty()) {
        auto bytes = password.toUtf8();
        ok = secretStore_->savePassword(key, bytes, &secretError);
        Aurora::wipeBytes(bytes);
    }
    const auto settings = StreamPreferences::forDevice(directory, key.tailnetId, key.ownerId, key.hostId);
    if (ok || clear) {
        const bool saved = settings.set("auto-unlock", enabled ? "on" : "off");
        ok = saved && ok;
    }
    const auto feedback = ok ? QString{} : secretError.isEmpty() ? tr("无法保存此设备的解锁设置") :
        tr("保存失败：%1").arg(secretError);
    if (!secretError.isEmpty())
        qWarning().noquote() << feedback;
    if (connection && connection->peerId == deviceId) {
        unlockSaveError_ = feedback;
        refreshCompanionPreferences();
    }
    updateDeviceCatalog(tailnetStatus);
    reportConnection(feedback, !ok);
}

void NativeDesktop::finishLogoutSecrets(bool success)
{
    const auto account = std::exchange(signingOutAccount_, std::nullopt);
    QString error;
    if (success && account && secretStore_ && !secretStore_->clearAllForAccount(account->tailnetId, account->ownerId, &error)) {
        tailnetFeedback = tr("已退出登录，但未能清除本机保存的解锁密码");
        if (!error.isEmpty()) tailnetFeedback += tr("：%1").arg(error);
    }
}
