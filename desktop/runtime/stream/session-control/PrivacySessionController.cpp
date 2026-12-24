// SPDX-License-Identifier: GPL-3.0-only
#include "PrivacySessionController.h"
#include "DisplaySessionController.h"
#include "SessionControlText.h"

#include <QDebug>
#include <QRegularExpression>
#include <utility>
#include <chrono>

namespace Aurora::SessionControl {
namespace Control = Stream::Control;
using Control::Operation;
using Control::PrivacyState;

static int64_t nowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

static int privacyAction(Operation operation)
{
    switch (operation) {
    case Operation::PrivacyOn: return AURORA_PRIVACY_ON;
    case Operation::PrivacyOff: return AURORA_PRIVACY_OFF;
    case Operation::PrivacyDisplayOff: return AURORA_PRIVACY_DISPLAY_OFF;
    case Operation::PrivacyStatus: return AURORA_PRIVACY_STATUS;
    case Operation::AppearanceRead: return AURORA_PRIVACY_READ_IMAGE;
    case Operation::AppearanceReset:
    case Operation::AppearanceSave: return AURORA_PRIVACY_WRITE_IMAGE;
    default: return AURORA_PRIVACY_INVALID;
    }
}

static int appearanceReply(Control::Status status)
{
    using Control::Status;
    switch (status) {
    case Status::AppearanceReported: return AURORA_PRIVACY_IMAGE_READY;
    case Status::Accepted: return AURORA_PRIVACY_SAVED;
    case Status::AppearanceRefreshQueued: return AURORA_PRIVACY_SAVED_LIVE;
    case Status::CapabilityUnavailable: return AURORA_PRIVACY_IMAGE_UNSUPPORTED;
    case Status::TimedOut:
    case Status::RouteChanged:
    case Status::Cancelled: return AURORA_PRIVACY_UNCONFIRMED;
    default: return AURORA_PRIVACY_IMAGE_FAILED;
    }
}

static constexpr PrivacyState reportedModes[] = {
    PrivacyState::Off, PrivacyState::On, PrivacyState::DisplayOff
};

PrivacySessionController::PrivacySessionController(SessionControlTransport &transport, DisplaySessionController &display)
    : transport_(transport), display_(display)
{
    for (auto *timer : {&privacyFeedbackTimer_, &appearanceFeedbackTimer_}) {
        timer->setSingleShot(true);
        timer->setTimerType(Qt::PreciseTimer);
        timer->setInterval(4500);
    }
    connect(&privacyFeedbackTimer_, &QTimer::timeout, this, [this] {
        privacyFeedback_.clear();
        emit changed();
    });
    connect(&appearanceFeedbackTimer_, &QTimer::timeout, this, [this] {
        privacyAppearance_.remove(QStringLiteral("message"));
        emit appearanceChanged();
    });
    privacyStatusPoll_.setSingleShot(true);
    connect(&privacyStatusPoll_, &QTimer::timeout, this, &PrivacySessionController::refresh);
}

void PrivacySessionController::initializePreferences(const QJsonObject &preferences)
{
    privacyPreferencePending_ = preferences.contains(QStringLiteral("privacy-mode"));
}

bool PrivacySessionController::privacyModeConfirmed() const
{
    return aurora_privacy_confirmed(session_.mode);
}

bool PrivacySessionController::allowsDisplayChanges() const
{
    return privacyState_ != PrivacyState::DisplayOff && privacyTarget_ != PrivacyState::DisplayOff && queuedMode_ != QLatin1String("display-off");
}

QVariant PrivacySessionController::state() const
{
    const auto context = transport_.context();
    if (!context.streaming || !context.privacyAvailable || privacyState_ == PrivacyState::Unsupported) {
        return {};
    }
    const bool confirmed = privacyModeConfirmed();
    QVariantMap state{{QStringLiteral("displayOffSupported"), context.privacyDisplayOffAvailable},
                      {QStringLiteral("writable"), !appearanceRequest_ && !context.videoSettingsPending && !display_.blocksPlaybackReplacement()}};
    if (!queuedMode_.isEmpty())
        state.insert(QStringLiteral("requestedMode"), queuedMode_);
    else if (privacyTarget_ || session_.restore_until_ms)
        state.insert(QStringLiteral("requestedMode"), privacyTarget_ == PrivacyState::DisplayOff ? QStringLiteral("display-off")
            : privacyTarget_ == PrivacyState::Off ? QStringLiteral("off") : QStringLiteral("screensaver"));
    if (!confirmed) {
        // A visual rollback must never count as an authenticated report for control decisions.
        if (!lastReportedMode_.isEmpty()) state.insert(QStringLiteral("fallbackMode"), lastReportedMode_);
        return state;
    }

    const auto mode = privacyState_ == PrivacyState::DisplayOff ? QStringLiteral("display-off")
        : privacyState_ == PrivacyState::On ? QStringLiteral("screensaver") : QStringLiteral("off");
    state.insert(QStringLiteral("value"), *privacyState_ != PrivacyState::Off);
    state.insert(QStringLiteral("mode"), mode);
    return state;
}

QString PrivacySessionController::message() const
{
    const auto context = transport_.context();
    if (!context.streaming)
        return {};
    if (!context.controlsAvailable)
        return SessionControlText::tr("当前连接不支持隐私保护。");
    if (!context.privacyAvailable)
        return SessionControlText::tr("被控端未提供隐私保护。");
    if (!privacyFeedback_.isEmpty())
        return privacyFeedback_;
    if (privacyState_ == PrivacyState::Unsupported)
        return SessionControlText::tr("当前会话不支持隐私保护。");
    if (privacyState_ == PrivacyState::Unavailable)
        return SessionControlText::tr("被控端当前无法控制隐私保护。");
    return {};
}

void PrivacySessionController::refresh()
{
    if (privacyModeConfirmed() || privacyState_ == PrivacyState::Unsupported || privacyStatusPoll_.isActive())
        return;
    if (!startPrivacy(Operation::PrivacyStatus))
        schedulePrivacyStatusRead();
}

void PrivacySessionController::schedulePrivacyStatusRead()
{
    const auto context = transport_.context();
    if (context.streaming && context.privacyAvailable &&
        privacyRequest_.isNull() && !privacyStatusPoll_.isActive() &&
        !privacyModeConfirmed() && privacyState_ != PrivacyState::Unsupported) {
        if (const int delay = aurora_privacy_next_read(&session_, nowMs()))
            privacyStatusPoll_.start(delay);
    }
}

void PrivacySessionController::setMode(const QString &mode)
{
    const bool alreadyApplied = (mode == QLatin1String("off") && privacyState_ == PrivacyState::Off) ||
        (mode == QLatin1String("screensaver") && privacyState_ == PrivacyState::On) ||
        (mode == QLatin1String("display-off") && privacyState_ == PrivacyState::DisplayOff);
    const auto context = transport_.context();
    if (busy()) {
        if (!context.activePlayback || context.finishing || !context.privacyAvailable || appearanceRequest_) return;
        if (mode != "off" && mode != "screensaver" && !(mode == "display-off" && context.privacyDisplayOffAvailable)) return;
        queuedMode_ = mode;
        privacyPreferencePending_ = false;
        emit changed();
        return;
    }
    if (alreadyApplied && context.streaming && privacyRequest_.isNull() && context.privacyAvailable) {
        privacyPreferencePending_ = false;
        emit preferenceChangeRequested(QStringLiteral("privacy-mode"), mode);
        return;
    }
    if (applyPrivacyMode(mode))
        privacyPreferencePending_ = false;
}

bool PrivacySessionController::applyPrivacyMode(const QString &mode)
{
    if (privacyState_ == PrivacyState::Unsupported)
        return false;
    if (mode == QLatin1String("screensaver") && privacyState_ != PrivacyState::On)
        return startPrivacy(Operation::PrivacyOn);
    if (mode == QLatin1String("display-off") && privacyState_ != PrivacyState::DisplayOff)
        return startPrivacy(Operation::PrivacyDisplayOff);
    if (mode == QLatin1String("off") && privacyState_ != PrivacyState::Off)
        return startPrivacy(Operation::PrivacyOff);
    return false;
}

bool PrivacySessionController::requestAppearance(const QString &action, const QUrl &image)
{
    if (!canEditAppearance())
        return false;
    if (action == QLatin1String("read"))
        return startPrivacy(Operation::AppearanceRead);
    if (action == QLatin1String("reset"))
        return startPrivacy(Operation::AppearanceReset);
    if (action == QLatin1String("save") && image.isValid()) {
        if (image.isLocalFile() && !image.toLocalFile().startsWith(QLatin1String("aurora-preset:")))
            return startPrivacy(Operation::AppearanceSave, image.toLocalFile());
        static const QRegularExpression preset(QStringLiteral(R"(\Aaurora-preset:[1-8]\z)"));
        const auto token = image.toString(QUrl::FullyEncoded);
        if (preset.match(token).hasMatch())
            return startPrivacy(Operation::AppearanceSave, token);
    }
    return false;
}

bool PrivacySessionController::canEditAppearance() const
{
    const auto context = transport_.context();
    return context.activePlayback && context.privacyAvailable && !context.videoSettingsPending &&
        privacyModeConfirmed() && !busy() && !display_.blocksPlaybackReplacement();
}

void PrivacySessionController::cancelAppearance()
{
    if (appearanceRequest_ && busy())
        transport_.cancelRequest(Channel::Privacy, privacyRequest_);
}

bool PrivacySessionController::startPrivacy(Operation operation, const QString &appearanceFile)
{
    const auto context = transport_.context();
    auto next = session_;
    const bool writable = context.activePlayback && !context.videoSettingsPending && context.privacyAvailable &&
        !busy() && !display_.blocksPlaybackReplacement();
    if (!aurora_privacy_begin(&next, privacyAction(operation), writable, context.privacyDisplayOffAvailable))
        return false;

    const auto token = QUuid::createUuid();
    Request request{token, operation};
    request.appearanceFile = appearanceFile;
    if (transport_.startRequest(Channel::Privacy, request)) {
        session_ = next;
        privacyStatusPoll_.stop();
        privacyRequest_ = token;
        const bool appearance = operation == Operation::AppearanceRead || operation == Operation::AppearanceSave ||
                                operation == Operation::AppearanceReset;
        if (appearance) {
            appearanceRequest_ = operation;
            appearanceFeedbackTimer_.stop();
            privacyAppearance_.insert(QStringLiteral("state"), operation == Operation::AppearanceRead
                ? QStringLiteral("loading") : QStringLiteral("saving"));
            privacyAppearance_.remove(QStringLiteral("message"));
            emit appearanceChanged();
            emit changed();
            return true;
        }
        if (operation != Operation::PrivacyStatus) {
            privacyFeedbackTimer_.stop();
            privacyFeedback_.clear();
        }
        switch (operation) {
        case Operation::PrivacyOn: privacyTarget_ = PrivacyState::On; break;
        case Operation::PrivacyOff: privacyTarget_ = PrivacyState::Off; break;
        case Operation::PrivacyDisplayOff: privacyTarget_ = PrivacyState::DisplayOff; break;
        default: privacyTarget_.reset(); break;
        }
        emit changed();
        return true;
    }
    return false;
}

void PrivacySessionController::complete(const Control::Result &result)
{
    privacyRequest_ = {};
    const auto requestedMode = std::exchange(privacyTarget_, std::nullopt);
    const auto appearance = std::exchange(appearanceRequest_, std::nullopt);
    const auto context = transport_.context();
    if (context.finishing || !context.activePlayback || !context.privacyAvailable) {
        aurora_privacy_revoke(&session_);
        queuedMode_.clear();
        privacyState_.reset();
        return;
    }
    if (appearance) {
        QString state;
        QString message;
        const auto decision = aurora_privacy_finish(&session_, session_.sequence, appearanceReply(result.status), nowMs());
        if (!decision.accepted) return;
        const auto receipt = decision.receipt;
        if (receipt == AURORA_PRIVACY_IMAGE_READY) {
            state = QStringLiteral("ready");
            privacyAppearance_.insert(QStringLiteral("image"), result.appearanceImage.isEmpty() ? QString() :
                QStringLiteral("data:image/png;base64,") + QString::fromLatin1(result.appearanceImage));
        } else if (receipt == AURORA_PRIVACY_SAVED || receipt == AURORA_PRIVACY_SAVED_LIVE) {
            state = QStringLiteral("saved");
            message = receipt == AURORA_PRIVACY_SAVED_LIVE
                ? SessionControlText::tr("样式已保存，正在更新当前屏保。")
                : SessionControlText::tr("样式已保存，下次开启隐私屏保时生效。");
        } else if (receipt == AURORA_PRIVACY_IMAGE_UNSUPPORTED) {
            state = QStringLiteral("unsupported");
            message = SessionControlText::tr("被控端暂不支持自定义屏保。");
        } else if (receipt == AURORA_PRIVACY_UNCONFIRMED) {
            state = QStringLiteral("unconfirmed");
            message = SessionControlText::tr("保存结果待确认，重新连接这台设备后可核对。");
        } else {
            state = QStringLiteral("failed");
            message = result.status == Control::Status::InvalidImage ? SessionControlText::tr("无法读取这张图片。")
                : SessionControlText::tr("未收到被控端确认，请重试。");
        }
        if (state == QLatin1String("saved"))
            qInfo() << "Session privacy appearance:" << message;
        else if (!message.isEmpty())
            qWarning() << "Session privacy appearance:" << message;
        privacyAppearance_.insert(QStringLiteral("state"), state);
        privacyAppearance_.insert(QStringLiteral("message"), message);
        if (state == QLatin1String("saved") || state == QLatin1String("failed"))
            appearanceFeedbackTimer_.start();
        emit appearanceChanged();
        schedulePrivacyStatusRead();
        emit changed();
        return;
    }
    if (context.activePlayback && context.privacyAvailable) {
        int reply = AURORA_PRIVACY_INVALID;
        if (result.status == Control::Status::CapabilityUnavailable)
            reply = AURORA_PRIVACY_UNSUPPORTED;
        else if (result.status == Control::Status::PrivacyReported && result.privacy) {
            switch (*result.privacy) {
            case PrivacyState::Off: reply = AURORA_PRIVACY_OFF; break;
            case PrivacyState::On: reply = AURORA_PRIVACY_ON; break;
            case PrivacyState::DisplayOff: reply = AURORA_PRIVACY_DISPLAY_OFF; break;
            case PrivacyState::Unavailable: reply = AURORA_PRIVACY_UNAVAILABLE; break;
            case PrivacyState::Unsupported: reply = AURORA_PRIVACY_UNSUPPORTED; break;
            }
        }
        const auto decision = aurora_privacy_finish(&session_, session_.sequence, reply, nowMs());
        if (!decision.accepted) return;
        const bool unsupported = reply == AURORA_PRIVACY_UNSUPPORTED;
        const bool validMode = privacyModeConfirmed();
        privacyState_.reset();
        if (validMode) privacyState_ = reportedModes[session_.mode];
        else if (session_.mode == AURORA_PRIVACY_UNAVAILABLE) privacyState_ = PrivacyState::Unavailable;
        else if (session_.mode == AURORA_PRIVACY_UNSUPPORTED) privacyState_ = PrivacyState::Unsupported;
        if (validMode) lastReportedMode_ = privacyState_ == PrivacyState::DisplayOff ? QStringLiteral("display-off")
            : privacyState_ == PrivacyState::On ? QStringLiteral("screensaver") : QStringLiteral("off");
        if (decision.mismatch && queuedMode_.isEmpty()) {
            if (privacyState_ == PrivacyState::Unavailable || unsupported)
                privacyFeedback_ = SessionControlText::tr("被控端当前无法控制隐私保护。");
            else if (!privacyState_)
                privacyFeedback_ = SessionControlText::tr("隐私模式切换失败，请重试。");
            else if ((requestedMode == PrivacyState::On || decision.restore_finished) && privacyState_ == PrivacyState::Off)
                privacyFeedback_ = SessionControlText::tr("被控端当前无法开启隐私屏保，已保持关闭。");
            else if (requestedMode == PrivacyState::DisplayOff)
                privacyFeedback_ = SessionControlText::tr("被控端未能准备好用于关屏的虚拟显示器。");
            else
                privacyFeedback_ = SessionControlText::tr("被控端未切换到请求的隐私保护模式。");
            qWarning() << "Session privacy control:" << privacyFeedback_;
            privacyFeedbackTimer_.start();
        } else if (!session_.restore_until_ms && !requestedMode && !validMode) {
            qWarning() << "Session privacy status unavailable, result:" << static_cast<int>(result.status);
        }
        const bool appliedMode = decision.applied;
        if (appliedMode && queuedMode_.isEmpty()) {
            const auto mode = privacyState_ == PrivacyState::DisplayOff ? QStringLiteral("display-off")
                : privacyState_ == PrivacyState::On ? QStringLiteral("screensaver") : QStringLiteral("off");
            emit preferenceChangeRequested(QStringLiteral("privacy-mode"), mode);
        }
        const bool isDisplayOff = privacyState_ == PrivacyState::DisplayOff;
        const bool displayOffChanged = validMode && std::exchange(privacyDisplayOffConfirmed_, isDisplayOff) != isDisplayOff;
        if (appliedMode || displayOffChanged)
            display_.refreshAfterPrivacyChange(isDisplayOff);
        if (!queuedMode_.isEmpty()) {
            const auto latest = std::exchange(queuedMode_, QString{});
            if (!unsupported) setMode(latest);
        }
        schedulePrivacyStatusRead();
        emit changed();
        if (validMode && std::exchange(privacyPreferencePending_, false))
            applyPrivacyMode(transport_.preferences().value(QStringLiteral("privacy-mode")).toString());
    }
}

void PrivacySessionController::revoke()
{
    privacyStatusPoll_.stop();
    const auto pending = privacyRequest_;
    clearRequest();
    privacyDisplayOffConfirmed_ = false;
    privacyFeedbackTimer_.stop();
    appearanceFeedbackTimer_.stop();
    privacyFeedback_.clear();
    privacyState_.reset();
    privacyAppearance_.clear();
    emit appearanceChanged();
    if (!pending.isNull())
        transport_.cancelRequest(Channel::Privacy, pending);
    emit changed();
}

} // namespace Aurora::SessionControl
