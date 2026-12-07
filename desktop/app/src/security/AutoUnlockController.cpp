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
    stage_ = Stage::Idle;
}

void AutoUnlockController::playbackReady(const DeviceSecretKey &key, bool enabled)
{
    if (!enabled) {
        if (stage_ != Stage::Idle) stage_ = Stage::Done;
        return;
    }
    if (stage_ != Stage::Idle || !key.isValid() || !store_.hasPassword(key)) return;
    stage_ = Stage::Checking;
    query(key, false);
}

void AutoUnlockController::query(const DeviceSecretKey &key, bool verify)
{
    if (!query_) {
        checked(key, verify, false, false, QStringLiteral("unavailable"));
        return;
    }
    const auto queryHost = query_;
    queryHost([self = QPointer<AutoUnlockController>(this), gen = generation_, key, verify]
           (bool locked, bool supported, QString error) {
        if (self && self->generation_ == gen && self->stage_ == (verify ? Stage::Verifying : Stage::Checking))
            self->checked(key, verify, locked, supported, error);
    });
}

void AutoUnlockController::checked(const DeviceSecretKey &key, bool verify, bool locked, bool supported, const QString &error)
{
    stage_ = Stage::Done;
    if (!error.isEmpty() || !supported) {
        emit status(QStringLiteral("无法确认远端锁屏状态，请手动解锁"));
        return;
    }
    if (verify) {
        emit status(locked ? QStringLiteral("自动解锁未成功，请手动输入密码") : QStringLiteral("已自动解锁远端桌面"));
        return;
    }
    if (!locked) return;
    QPointer<AutoUnlockController> self(this);
    const auto gen = generation_;
    bool sent = false;
    {
        auto secret = store_.loadPassword(key);
        if (!secret) {
            emit status(QStringLiteral("无法读取已保存的密码，请手动解锁"));
            return;
        }
        auto wipe = qScopeGuard([&]{ wipeBytes(*secret); });
        stage_ = Stage::Waiting;
        const auto send = send_;
        sent = !secret->isEmpty() && secret->size() <= 512 && send && send(*secret);
    }
    if (!self || gen != generation_ || stage_ != Stage::Waiting) return;
    if (!sent) {
        stage_ = Stage::Done;
        emit status(QStringLiteral("自动解锁未成功，请手动输入密码"));
        return;
    }
    QTimer::singleShot(delayMs_, this, [this, gen, key] {
        if (gen != generation_ || stage_ != Stage::Waiting) return;
        stage_ = Stage::Verifying;
        query(key, true);
    });
}
}
