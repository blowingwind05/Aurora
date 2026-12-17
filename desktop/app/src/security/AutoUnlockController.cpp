// SPDX-License-Identifier: GPL-3.0-only
#include "AutoUnlockController.h"
#include <QLoggingCategory>
#include <QPointer>
#include <QScopeGuard>
#include <QTimer>
#include <chrono>
#include <utility>

namespace Aurora {
namespace {
Q_LOGGING_CATEGORY(unlockDiagnostics, "aurora.session.unlock", QtWarningMsg)
}

AutoUnlockController::AutoUnlockController(LocalSecretStore &store, QueryLockState queryLockState,
                                           SendUnlockSecret sendUnlockSecret, SendUnlockWake sendUnlockWake,
                                           int delayMs, int focusPollMs, int maxFocusPolls, QObject *parent)
    : QObject(parent), store_(store), query_(std::move(queryLockState)), send_(std::move(sendUnlockSecret)),
      wake_(std::move(sendUnlockWake)), delayMs_(qMax(0, delayMs)), focusPollMs_(qMax(0, focusPollMs)),
      maxFocusPolls_(qBound(1, maxFocusPolls, 25))
{}

void AutoUnlockController::resetSession()
{
    ++generation_;
    verificationReads_ = 0;
    focusPolls_ = 0;
    wakeKey_ = {};
    delivery_ = Delivery::None;
    stage_ = Stage::Idle;
}

void AutoUnlockController::playbackReady(const DeviceSecretKey &key, bool enabled, bool ready)
{
    if (!enabled || !ready) {
        if (stage_ == Stage::Checking) {
            resetSession(); // A fresh lock query is required when playback becomes ready again.
        } else if (stage_ == Stage::Waking || stage_ == Stage::FocusWaiting || stage_ == Stage::Focusing) {
            wakeKey_ = {};
            stage_ = Stage::Done;
        } else if (!enabled && stage_ != Stage::Idle) {
            stage_ = Stage::Done;
        }
        return;
    }
    if (stage_ != Stage::Idle || !key.isValid()) return;
    QString error;
    if (!store_.hasPassword(key, &error)) {
        qCInfo(unlockDiagnostics) << (error.isEmpty() ? "credential-missing" : "credential-lookup-failed");
        if (!error.isEmpty()) emit status(error);
        return;
    }
    stage_ = Stage::Checking;
    query(key);
}

void AutoUnlockController::acknowledgeInput(bool delivered)
{
    if (delivery_ != Delivery::Pending) return;
    qCInfo(unlockDiagnostics) << "playback-receipt" << delivered;
    delivery_ = delivered ? Delivery::Delivered : Delivery::Rejected;
    if (delivered || stage_ == Stage::Done) return;
    finish(QStringLiteral("播放进程拒绝了自动解锁请求，密码未发送"));
}

void AutoUnlockController::wake(const DeviceSecretKey &key)
{
    stage_ = Stage::Waking;
    wakeKey_ = key;
    const auto sendWake = wake_;
    QPointer<AutoUnlockController> self(this);
    const auto gen = generation_;
    const bool sent = sendWake && sendWake();
    if (!self || gen != generation_ || stage_ != Stage::Waking) return;
    if (!sent) {
        acknowledgeWake(false);
        return;
    }
    QTimer::singleShot(1600, this, [this, gen] {
        if (gen == generation_ && stage_ == Stage::Waking) {
            wakeKey_ = {};
            finish(QStringLiteral("自动解锁未成功，请手动输入密码"));
        }
    });
}

void AutoUnlockController::acknowledgeWake(bool delivered)
{
    if (stage_ != Stage::Waking) return;
    qCInfo(unlockDiagnostics) << "wake-receipt" << delivered;
    const auto key = std::exchange(wakeKey_, {});
    if (!delivered) {
        finish(QStringLiteral("播放进程拒绝了自动解锁请求，密码未发送"));
        return;
    }
    // Only check focus after playback confirms it sent the wake key.
    scheduleFocusPoll(key);
    // Bound the wait if a focus read never calls back.
    const auto timeout = std::chrono::milliseconds(focusPollMs_) * maxFocusPolls_ + std::chrono::milliseconds(1600);
    QTimer::singleShot(timeout, this, [this, gen = generation_] {
        if (gen == generation_ && (stage_ == Stage::FocusWaiting || stage_ == Stage::Focusing))
            finish(QStringLiteral("无法确认远端锁屏状态，请手动解锁"));
    });
}

void AutoUnlockController::scheduleFocusPoll(const DeviceSecretKey &key)
{
    stage_ = Stage::FocusWaiting;
    QTimer::singleShot(focusPollMs_, this, [this, gen = generation_, key] {
        if (gen != generation_ || stage_ != Stage::FocusWaiting) return;
        ++focusPolls_;
        stage_ = Stage::Focusing;
        query(key);
    });
}

void AutoUnlockController::scheduleVerification(const DeviceSecretKey &key)
{
    stage_ = Stage::Waiting;
    QTimer::singleShot(delayMs_, this, [this, gen = generation_, key] {
        if (gen != generation_ || stage_ != Stage::Waiting) return;
        ++verificationReads_;
        stage_ = Stage::Verifying;
        query(key);
    });
}

void AutoUnlockController::query(const DeviceSecretKey &key)
{
    if (!query_) {
        checked(key, stage_, false, false, false, false, QStringLiteral("unavailable"), false);
        return;
    }
    const auto queryHost = query_;
    queryHost([self = QPointer<AutoUnlockController>(this), gen = generation_, requestId = ++requestId_, key, stage = stage_]
           (bool locked, bool supported, bool focusSupported, bool passwordFocused, QString error, bool sessionStateKnown) {
        if (!self || self->generation_ != gen || self->requestId_ != requestId || self->stage_ != stage) return;
        ++self->requestId_;
        self->checked(key, stage, locked, supported, focusSupported, passwordFocused, error, sessionStateKnown);
    });
}

void AutoUnlockController::checked(const DeviceSecretKey &key, Stage stage, bool locked, bool supported,
                                   bool focusSupported, bool passwordFocused, const QString &error,
                                   bool sessionStateKnown)
{
    const bool verify = stage == Stage::Verifying;
    // Windows 11 Stage 1: WTS confirms the console session is locked while the
    // input desktop is still Default (lock-screen curtain) before switching to Winlogon.
    // Never send a password in this state; send a single Space wake and re-poll until
    // Winlogon + focused credential input appears.
    const bool lockedCurtain = !supported && sessionStateKnown && locked;
    // Only record fixed states. Never log host identifiers, secret data or backend error text.
    qCInfo(unlockDiagnostics) << "lock-state" << "verify" << verify << "queryFailed" << !error.isEmpty()
                              << "supported" << supported << "sessionStateKnown" << sessionStateKnown
                              << "locked" << locked << "focusSupported" << focusSupported
                              << "focused" << passwordFocused;
    // A failed status read has not sent any input. Retry the read with the
    // same session guard before deciding whether an unlock can be attempted.
    if (stage == Stage::Checking && query_ && !error.isEmpty() && verificationReads_ < 2) {
        ++verificationReads_;
        QTimer::singleShot(delayMs_, this, [this, gen = generation_, key] {
            if (gen == generation_ && stage_ == Stage::Checking) query(key);
        });
        return;
    }
    if (verify && (locked || !supported || !error.isEmpty()) && verificationReads_ < 3) {
        scheduleVerification(key);
        return;
    }
    if (stage == Stage::Checking) verificationReads_ = 0;
    if (!verify && error.isEmpty() && lockedCurtain) {
        if (stage == Stage::Checking) {
            wake(key);
        } else if (focusPolls_ < maxFocusPolls_) {
            scheduleFocusPoll(key);
        } else {
            finish(QStringLiteral("未检测到锁屏密码框聚焦，请手动解锁"));
        }
        return;
    }
    if (stage == Stage::Focusing && (!error.isEmpty() || !supported) && focusPolls_ < maxFocusPolls_) {
        scheduleFocusPoll(key);
        return;
    }
    if (!error.isEmpty() || !supported) {
        finish(QStringLiteral("无法确认远端锁屏状态，请手动解锁"));
        return;
    }
    if (verify) {
        if (locked)
            finish(QStringLiteral("自动解锁未成功，请手动输入密码"));
        else
            finish(QStringLiteral("远端桌面已解锁"));
        return;
    }
    if (!locked) {
        stage_ = Stage::Done;
        if (stage == Stage::Focusing) emit status(QStringLiteral("远端桌面已解锁"));
    } else if (!focusSupported && stage == Stage::Checking) {
        sendSecret(key, remoteIsWindows_ ? UnlockInputMode::WindowsFallback : UnlockInputMode::Generic);
    } else if (focusSupported && passwordFocused) {
        sendSecret(key, UnlockInputMode::Direct);
    } else if (stage == Stage::Checking) {
        wake(key);
    } else if (focusPolls_ < maxFocusPolls_) {
        scheduleFocusPoll(key);
    } else {
        finish(QStringLiteral("未检测到锁屏密码框聚焦，请手动解锁"));
    }
}

void AutoUnlockController::sendSecret(const DeviceSecretKey &key, UnlockInputMode mode)
{
    stage_ = Stage::Done;
    QPointer<AutoUnlockController> self(this);
    const auto gen = generation_;
    bool sent = false;
    {
        QString readError;
        auto secret = store_.loadPassword(key, &readError);
        if (!secret) {
            qCInfo(unlockDiagnostics) << "credential-read-failed";
            emit status(readError.isEmpty() ? QStringLiteral("无法读取已保存的密码，请手动解锁") : readError);
            return;
        }
        auto wipe = qScopeGuard([&]{ wipeBytes(*secret); });
        stage_ = Stage::Waiting;
        delivery_ = Delivery::Pending;
        const auto send = send_;
        sent = !secret->isEmpty() && secret->size() <= StreamSession::UnlockInputLimit && send && send(*secret, mode);
    }
    if (!self || gen != generation_ || stage_ != Stage::Waiting) return;
    if (!sent) {
        delivery_ = Delivery::None;
        finish(QStringLiteral("自动解锁未成功，请手动输入密码"));
        return;
    }
    // Bound the wall-clock wait even if a read never calls back.
    QTimer::singleShot(3 * delayMs_ + 1600, this, [this, gen] {
        if (gen == generation_ && (stage_ == Stage::Waiting || stage_ == Stage::Verifying))
            finish(QStringLiteral("无法确认远端锁屏状态，请手动解锁"));
    });
    scheduleVerification(key);
}

void AutoUnlockController::finish(const QString &message)
{
    stage_ = Stage::Done;
    emit status(message);
}
}
