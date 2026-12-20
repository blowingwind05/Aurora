// SPDX-License-Identifier: GPL-3.0-only
#include "AutoUnlockController.h"
#include <QLoggingCategory>
#include <QPointer>
#include <QScopeGuard>
#include <QTimer>
#include <utility>

namespace Aurora {
namespace {
Q_LOGGING_CATEGORY(unlockDiagnostics, "aurora.session.unlock", QtWarningMsg)

UnlockInputMode inputMode(aurora_unlock_mode_t mode)
{
    switch (mode) {
    case AU_MODE_DIRECT: return UnlockInputMode::Direct;
    case AU_MODE_WINDOWS_FALLBACK: return UnlockInputMode::WindowsFallback;
    case AU_MODE_GENERIC: return UnlockInputMode::Generic;
    }
    return UnlockInputMode::Generic;
}

QString statusMessage(aurora_unlock_status_t status)
{
    switch (status) {
    case AU_STATUS_UNLOCKED: return QStringLiteral("远端桌面已解锁");
    case AU_STATUS_NO_FOCUS: return QStringLiteral("未检测到锁屏密码框聚焦，请手动解锁");
    case AU_STATUS_UNSUPPORTED: return QStringLiteral("无法确认远端锁屏状态，请手动解锁");
    case AU_STATUS_REJECTED: return QStringLiteral("播放进程拒绝了自动解锁请求，密码未发送");
    case AU_STATUS_FAILED: return QStringLiteral("自动解锁未成功，请手动输入密码");
    case AU_STATUS_NONE: return {};
    }
    return {};
}

aurora_unlock_sample_t receipt(bool delivered)
{
    aurora_unlock_sample_t sample{};
    sample.delivered = delivered;
    return sample;
}
}

AutoUnlockController::AutoUnlockController(LocalSecretStore &store, QueryLockState queryLockState,
                                           SendUnlockSecret sendUnlockSecret, SendUnlockWake sendUnlockWake,
                                           int delayMs, int focusPollMs, int maxFocusPolls, QObject *parent)
    : QObject(parent), store_(store), query_(std::move(queryLockState)), send_(std::move(sendUnlockSecret)),
      wake_(std::move(sendUnlockWake)), state_(aurora_unlock_create({delayMs, focusPollMs, maxFocusPolls, false}),
                                            aurora_unlock_destroy)
{}

void AutoUnlockController::resetSession()
{
    ++generation_;
    key_ = {};
    verifying_ = false;
    wakeReceiptPending_ = false;
    inputReceiptPending_ = false;
    advance(AU_EVT_RESET);
}

void AutoUnlockController::playbackReady(const DeviceSecretKey &key, bool enabled, bool ready)
{
    if (!enabled || !ready) {
        // Preserve the fresh-query behavior if readiness or enablement changes before input.
        advance(AU_EVT_PLAYBACK_LOST);
        if (aurora_unlock_is_idle(state_.get())) resetSession();
        else if (!enabled) advance(AU_EVT_DISABLED);
        return;
    }
    if (!aurora_unlock_is_idle(state_.get()) || !key.isValid()) return;
    QString error;
    if (!store_.hasPassword(key, &error)) {
        qCInfo(unlockDiagnostics) << (error.isEmpty() ? "credential-missing" : "credential-lookup-failed");
        if (!error.isEmpty()) emit status(error);
        return;
    }
    key_ = key;
    advance(AU_EVT_START_AUTO);
}

void AutoUnlockController::advance(aurora_unlock_event_t event, aurora_unlock_sample_t sample)
{
    dispatch(aurora_unlock_step(state_.get(), event, sample));
}

void AutoUnlockController::dispatch(aurora_unlock_result_t result, const QString &message)
{
    if (result.finished) {
        ++requestId_;
        ++deadlineId_;
        key_ = {};
        wakeReceiptPending_ = false;
        const auto text = message.isEmpty() ? statusMessage(result.status) : message;
        if (!text.isEmpty()) emit status(text);
        return;
    }
    switch (result.action) {
    case AU_ACT_QUERY_LOCK:
        query();
        break;
    case AU_ACT_SEND_WAKE:
        wake(result.deadline_ms);
        break;
    case AU_ACT_SEND_SECRET:
        sendSecret(result.mode);
        break;
    case AU_ACT_WAIT_TIMER:
        if (result.deadline_ms > 0) scheduleDeadline(result.deadline_ms);
        QTimer::singleShot(result.delay_ms, this, [this, gen = generation_, id = ++requestId_] {
            if (gen == generation_ && id == requestId_) advance(AU_EVT_TIMER);
        });
        break;
    case AU_ACT_NONE:
        break;
    }
}

void AutoUnlockController::scheduleDeadline(int milliseconds)
{
    QTimer::singleShot(milliseconds, this, [this, gen = generation_, id = ++deadlineId_] {
        if (gen != generation_ || id != deadlineId_) return;
        aurora_unlock_sample_t sample{};
        sample.query_failed = true;
        advance(AU_EVT_TIMER, sample);
    });
}

void AutoUnlockController::acknowledgeInput(bool delivered)
{
    if (!inputReceiptPending_) return;
    inputReceiptPending_ = false;
    qCInfo(unlockDiagnostics) << "playback-receipt" << delivered;
    advance(AU_EVT_INPUT_ACK, receipt(delivered));
}

void AutoUnlockController::wake(int deadlineMs)
{
    wakeReceiptPending_ = true;
    const auto sendWake = wake_;
    QPointer<AutoUnlockController> self(this);
    const auto gen = generation_;
    const bool sent = sendWake && sendWake();
    if (!self || gen != generation_ || !wakeReceiptPending_) return;
    if (!sent) {
        wakeReceiptPending_ = false;
        qCInfo(unlockDiagnostics) << "wake-receipt" << false;
        advance(AU_EVT_WAKE_SENT, receipt(false));
        return;
    }
    advance(AU_EVT_WAKE_SENT, receipt(true));
    scheduleDeadline(deadlineMs);
}

void AutoUnlockController::acknowledgeWake(bool delivered)
{
    if (!wakeReceiptPending_) return;
    wakeReceiptPending_ = false;
    ++deadlineId_;
    qCInfo(unlockDiagnostics) << "wake-receipt" << delivered;
    advance(AU_EVT_WAKE_ACK, receipt(delivered));
}

void AutoUnlockController::query()
{
    if (!query_) {
        checked(false, false, false, false, QStringLiteral("unavailable"), false);
        return;
    }
    const auto queryHost = query_;
    queryHost([self = QPointer<AutoUnlockController>(this), gen = generation_, requestId = ++requestId_]
           (bool locked, bool supported, bool focusSupported, bool passwordFocused, QString error, bool sessionStateKnown) {
        if (!self || self->generation_ != gen || self->requestId_ != requestId) return;
        ++self->requestId_;
        self->checked(locked, supported, focusSupported, passwordFocused, error, sessionStateKnown);
    });
}

void AutoUnlockController::checked(bool locked, bool supported, bool focusSupported,
                                   bool passwordFocused, const QString &error, bool sessionStateKnown)
{
    // Only record fixed states. Never log host identifiers, secret data or backend error text.
    qCInfo(unlockDiagnostics) << "lock-state" << "verify" << verifying_ << "queryFailed" << !error.isEmpty()
                              << "supported" << supported << "sessionStateKnown" << sessionStateKnown
                              << "locked" << locked << "focusSupported" << focusSupported
                              << "focused" << passwordFocused;
    // An absent query backend is permanently unsupported; retry only actual failed queries.
    advance(AU_EVT_LOCK_REPLY, {locked, supported, focusSupported, passwordFocused,
                              sessionStateKnown, bool(query_) && !error.isEmpty(), false});
}

void AutoUnlockController::sendSecret(aurora_unlock_mode_t mode)
{
    ++deadlineId_; // The focus deadline no longer applies.
    verifying_ = true;
    QPointer<AutoUnlockController> self(this);
    const auto gen = generation_;
    bool sent = false;
    {
        QString readError;
        auto secret = store_.loadPassword(key_, &readError);
        if (!secret) {
            qCInfo(unlockDiagnostics) << "credential-read-failed";
            dispatch(aurora_unlock_step(state_.get(), AU_EVT_SECRET_SENT, receipt(false)),
                     readError.isEmpty() ? QStringLiteral("无法读取已保存的密码，请手动解锁") : readError);
            return;
        }
        auto wipe = qScopeGuard([&]{ wipeBytes(*secret); });
        inputReceiptPending_ = true;
        const auto send = send_;
        sent = aurora_unlock_valid_secret(secret->constData(), size_t(secret->size())) && send && send(*secret, inputMode(mode));
    }
    if (!self || gen != generation_ || !aurora_unlock_is_busy(state_.get())) return;
    if (!sent) inputReceiptPending_ = false;
    advance(AU_EVT_SECRET_SENT, receipt(sent));
}
}
