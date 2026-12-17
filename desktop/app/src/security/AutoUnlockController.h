// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "LocalSecretStore.h"
#include "../../../runtime/stream/AuroraStreamSessionProtocol.h"
#include <QObject>
#include <functional>
#include <type_traits>
#include <utility>

namespace Aurora {
class AutoUnlockController final : public QObject {
    Q_OBJECT
public:
    // Complete on the controller's thread. An empty error means the host replied.
    struct LockReply {
        std::function<void(bool locked, bool supported, bool focusSupported, bool passwordFocused,
                           QString error, bool sessionStateKnown)> fn;
        LockReply() = default;
        template<typename Fn, typename = std::enable_if_t<!std::is_same_v<std::decay_t<Fn>, LockReply>>>
        LockReply(Fn &&callback) : fn(std::forward<Fn>(callback)) {}
        explicit operator bool() const { return bool(fn); }
        void operator()(bool locked, bool supported, bool focusSupported, bool passwordFocused,
                        QString error, bool sessionStateKnown = false) const {
            if (fn) fn(locked, supported, focusSupported, passwordFocused, std::move(error), sessionStateKnown);
        }
    };
    using QueryLockState = std::function<void(LockReply)>;
    // Synchronous handoff to the active playback process. Do not retain the buffer.
    using SendUnlockSecret = std::function<bool(const QByteArray &, UnlockInputMode)>;
    using SendUnlockWake = std::function<bool()>;
    AutoUnlockController(LocalSecretStore &store, QueryLockState queryLockState, SendUnlockSecret sendUnlockSecret,
                         SendUnlockWake sendUnlockWake = {}, int verificationDelayMs = 1600,
                         int focusPollMs = 120, int maxFocusPolls = 20, QObject *parent = nullptr);
    void setRemoteIsWindows(bool windows) { remoteIsWindows_ = windows; }
    void playbackReady(const DeviceSecretKey &key, bool enabled, bool ready = true);
    void acknowledgeInput(bool delivered);
    void acknowledgeWake(bool delivered);
    // Call on stream teardown, before changing the active host/account.
    void resetSession();

signals:
    void status(const QString &message);

private:
    enum class Delivery { None, Pending, Delivered, Rejected };
    enum class Stage { Idle, Checking, Waking, FocusWaiting, Focusing, Waiting, Verifying, Done };
    void wake(const DeviceSecretKey &key);
    void scheduleFocusPoll(const DeviceSecretKey &key);
    void sendSecret(const DeviceSecretKey &key, UnlockInputMode mode);
    void scheduleVerification(const DeviceSecretKey &key);
    void query(const DeviceSecretKey &key);
    void checked(const DeviceSecretKey &key, Stage stage, bool locked, bool supported, bool focusSupported,
                 bool passwordFocused, const QString &error, bool sessionStateKnown);
    void finish(const QString &message);
    LocalSecretStore &store_;
    QueryLockState query_;
    SendUnlockSecret send_;
    SendUnlockWake wake_;
    DeviceSecretKey wakeKey_;
    int delayMs_;
    int focusPollMs_;
    int maxFocusPolls_;
    int verificationReads_ = 0;
    int focusPolls_ = 0;
    quint64 generation_ = 0;
    quint64 requestId_ = 0;
    Stage stage_ = Stage::Idle;
    Delivery delivery_ = Delivery::None;
    bool remoteIsWindows_ = false;
};
}
