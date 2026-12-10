// SPDX-License-Identifier: GPL-3.0-only
#include "AutoUnlockController.h"
#include <QPointer>
#include <QScopeGuard>
#include <QTimer>

namespace Aurora {
AutoUnlockController::AutoUnlockController(LocalSecretStore &store, QueryLockState queryLockState,
                                           SendUnlockSecret sendUnlockSecret, int delayMs, QObject *parent)
    : QObject(parent), store_(store), query_(std::move(queryLockState)), send_(std::move(sendUnlockSecret)),
      delayMs_(qMax(0, delayMs))
{}

void AutoUnlockController::resetSession()
{
    ++generation_;
    verificationReads_ = 0;
    delivery_ = Delivery::None;
    stage_ = Stage::Idle;
}

void AutoUnlockController::playbackReady(const DeviceSecretKey &key, bool enabled, bool ready)
{
    if (!enabled || !ready) {
        if (stage_ == Stage::Checking)
            resetSession(); // A fresh lock query is required when playback becomes ready again.
        else if (!enabled && stage_ != Stage::Idle)
            stage_ = Stage::Done;
        return;
    }
    if (stage_ != Stage::Idle || !key.isValid()) return;
    QString error;
    if (!store_.hasPassword(key, &error)) {
        if (!error.isEmpty()) emit status(error);
        return;
    }
    stage_ = Stage::Checking;
    query(key, false);
}

void AutoUnlockController::acknowledgeInput(bool delivered)
{
    if (delivery_ != Delivery::Pending) return;
    delivery_ = delivered ? Delivery::Delivered : Delivery::Rejected;
    if (delivered) return;
    stage_ = Stage::Done;
    emit status(QStringLiteral("播放进程拒绝了自动解锁请求，密码未发送"));
}

void AutoUnlockController::scheduleVerification(const DeviceSecretKey &key)
{
    stage_ = Stage::Waiting;
    QTimer::singleShot(delayMs_, this, [this, gen = generation_, key] {
        if (gen != generation_ || stage_ != Stage::Waiting) return;
        ++verificationReads_;
        stage_ = Stage::Verifying;
        query(key, true);
    });
}

void AutoUnlockController::query(const DeviceSecretKey &key, bool verify)
{
    if (!query_) {
        checked(key, verify, false, false, QStringLiteral("unavailable"));
        return;
    }
    const auto queryHost = query_;
    queryHost([self = QPointer<AutoUnlockController>(this), gen = generation_, read = verificationReads_, key, verify]
           (bool locked, bool supported, QString error) {
        if (self && self->generation_ == gen && self->verificationReads_ == read &&
            self->stage_ == (verify ? Stage::Verifying : Stage::Checking))
            self->checked(key, verify, locked, supported, error);
    });
}

void AutoUnlockController::checked(const DeviceSecretKey &key, bool verify, bool locked, bool supported, const QString &error)
{
    // A failed status read has not sent any input. Retry the read with the
    // same session guard before deciding whether an unlock can be attempted.
    if (!verify && query_ && !error.isEmpty() && verificationReads_ < 2) {
        ++verificationReads_;
        QTimer::singleShot(delayMs_, this, [this, gen = generation_, key] {
            if (gen == generation_ && stage_ == Stage::Checking) query(key, false);
        });
        return;
    }
    if (verify && (locked || !supported || !error.isEmpty()) && verificationReads_ < 3) {
        scheduleVerification(key);
        return;
    }
    if (!verify) verificationReads_ = 0;
    stage_ = Stage::Done;
    if (!error.isEmpty() || !supported) {
        emit status(QStringLiteral("无法确认远端锁屏状态，请手动解锁"));
        return;
    }
    if (verify) {
        if (locked)
            emit status(QStringLiteral("自动解锁未成功，请手动输入密码"));
        else
            emit status(delivery_ == Delivery::Delivered ? QStringLiteral("已自动解锁远端桌面") : QStringLiteral("远端桌面已解锁"));
        return;
    }
    if (!locked) return;
    QPointer<AutoUnlockController> self(this);
    const auto gen = generation_;
    bool sent = false;
    {
        QString readError;
        auto secret = store_.loadPassword(key, &readError);
        if (!secret) {
            emit status(readError.isEmpty() ? QStringLiteral("无法读取已保存的密码，请手动解锁") : readError);
            return;
        }
        auto wipe = qScopeGuard([&]{ wipeBytes(*secret); });
        stage_ = Stage::Waiting;
        delivery_ = Delivery::Pending;
        const auto send = send_;
        sent = !secret->isEmpty() && secret->size() <= 512 && send && send(*secret);
    }
    if (!self || gen != generation_ || stage_ != Stage::Waiting) return;
    if (!sent) {
        delivery_ = Delivery::None;
        stage_ = Stage::Done;
        emit status(QStringLiteral("自动解锁未成功，请手动输入密码"));
        return;
    }
    // Bound the wall-clock wait even if a read never calls back.
    QTimer::singleShot(3 * delayMs_ + 1600, this, [this, gen] {
        if (gen == generation_ && (stage_ == Stage::Waiting || stage_ == Stage::Verifying)) {
            stage_ = Stage::Done;
            emit status(QStringLiteral("无法确认远端锁屏状态，请手动解锁"));
        }
    });
    scheduleVerification(key);
}
}
