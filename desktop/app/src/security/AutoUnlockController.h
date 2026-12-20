// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "LocalSecretStore.h"
#include "../../../runtime/stream/AuroraStreamSessionProtocol.h"
#include "aurora_unlock.h"
#include <QObject>
#include <functional>
#include <memory>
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
                         SendUnlockWake sendUnlockWake = {}, int verificationDelayMs = AU_DEFAULT_VERIFY_DELAY_MS,
                         int focusPollMs = AU_DEFAULT_FOCUS_POLL_MS, int maxFocusPolls = AU_DEFAULT_MAX_FOCUS_POLLS,
                         QObject *parent = nullptr);
    void setRemoteIsWindows(bool windows) { aurora_unlock_set_remote_windows(state_.get(), windows); }
    void playbackReady(const DeviceSecretKey &key, bool enabled, bool ready = true);
    void acknowledgeInput(bool delivered);
    void acknowledgeWake(bool delivered);
    // Call on stream teardown, before changing the active host/account.
    void resetSession();

signals:
    void status(const QString &message);

private:
    void advance(aurora_unlock_event_t event, aurora_unlock_sample_t sample = {});
    void dispatch(aurora_unlock_result_t result, const QString &message = {});
    void scheduleDeadline(int milliseconds);
    void wake(int deadlineMs);
    void sendSecret(aurora_unlock_mode_t mode);
    void query();
    void checked(bool locked, bool supported, bool focusSupported, bool passwordFocused,
                 const QString &error, bool sessionStateKnown);
    LocalSecretStore &store_;
    QueryLockState query_;
    SendUnlockSecret send_;
    SendUnlockWake wake_;
    std::unique_ptr<aurora_unlock_t, decltype(&aurora_unlock_destroy)> state_;
    DeviceSecretKey key_;
    quint64 generation_ = 0;
    quint64 requestId_ = 0;
    quint64 deadlineId_ = 0;
    bool verifying_ = false;
    bool wakeReceiptPending_ = false;
    bool inputReceiptPending_ = false;
};
}
