// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "LocalSecretStore.h"
#include <QObject>
#include <functional>

namespace Aurora {
class AutoUnlockController final : public QObject {
    Q_OBJECT
public:
    // Complete on the controller's thread. An empty error means the host replied.
    using LockReply = std::function<void(bool locked, bool supported, QString error)>;
    using QueryLockState = std::function<void(LockReply)>;
    // Synchronous handoff to the active playback process. Do not retain the buffer.
    using SendUnlockSecret = std::function<bool(const QByteArray &)>;
    AutoUnlockController(LocalSecretStore &store, QueryLockState queryLockState, SendUnlockSecret sendUnlockSecret,
                         int verificationDelayMs = 1600, QObject *parent = nullptr);
    void playbackReady(const DeviceSecretKey &key, bool enabled, bool ready = true);
    void acknowledgeInput(bool delivered);
    // Call on stream teardown, before changing the active host/account.
    void resetSession();

signals:
    void status(const QString &message);

private:
    enum class Delivery { None, Pending, Delivered, Rejected };
    enum class Stage { Idle, Checking, Waiting, Verifying, Done };
    void scheduleVerification(const DeviceSecretKey &key);
    void query(const DeviceSecretKey &key, bool verify);
    void checked(const DeviceSecretKey &key, bool verify, bool locked, bool supported, const QString &error);
    LocalSecretStore &store_;
    QueryLockState query_;
    SendUnlockSecret send_;
    int delayMs_;
    int verificationReads_ = 0;
    quint64 generation_ = 0;
    Stage stage_ = Stage::Idle;
    Delivery delivery_ = Delivery::None;
};
}
