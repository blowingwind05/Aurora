// SPDX-License-Identifier: GPL-3.0-only
#include "BitrateSessionController.h"
#include "SessionControlText.h"

#include <QDebug>

#include <utility>

namespace Aurora::SessionControl {
namespace Control = Stream::Control;

BitrateSessionController::BitrateSessionController(SessionControlTransport &transport) : transport_(transport)
{
    poll_.setSingleShot(true);
    connect(&poll_, &QTimer::timeout, this, &BitrateSessionController::refresh);
    errorTimer_.setSingleShot(true);
    errorTimer_.setTimerType(Qt::PreciseTimer);
    errorTimer_.setInterval(4500);
    connect(&errorTimer_, &QTimer::timeout, this, [this] {
        emit errorDismissed(std::exchange(error_, {}));
        emit changed({});
    });
}

void BitrateSessionController::addSettings(QVariantMap &settings) const
{
    settings.insert(QStringLiteral("bitratePending"), updating_.has_value());
    settings.insert(QStringLiteral("pendingKbps"), updating_.value_or(0));
    settings.insert(QStringLiteral("bitrateError"), error_);
    settings.insert(QStringLiteral("bitrateMaximum"), 150000);
    settings.insert(QStringLiteral("liveVideoBitrateLimit"),
                    capabilityReported_ && liveBitrate_ ? liveBitrate_->maxRequestedKbps : 0);
    settings.remove(QStringLiteral("liveBitrateMaximum"));
    if (liveBitrate_) {
        settings.insert(QStringLiteral("bitrate"), QString::number(liveBitrate_->requestedKbps));
        if (capabilityReported_)
            settings.insert(QStringLiteral("liveBitrateMaximum"), liveBitrate_->maxRequestedKbps);
    }
}

void BitrateSessionController::refresh()
{
    const auto context = transport_.context();
    if (updating_) {
        if (!busy() && !poll_.isActive() && !start(Control::Operation::BitrateStatus))
            complete({Control::Status::StartFailed});
        return;
    }
    if (context.liveBitrateSupported && context.displayAvailable && !capabilityReported_ && !poll_.isActive())
        start(Control::Operation::BitrateStatus);
}

BitrateSessionController::Change BitrateSessionController::requestChange(int requestedKbps, int savedKbps)
{
    if (requestedKbps == (liveBitrate_ ? liveBitrate_->requestedKbps : savedKbps))
        return Change::Unchanged;
    if (requestedKbps < 500 || requestedKbps > 150000 || !transport_.context().liveBitrateSupported)
        return Change::Unavailable;
    if (busy() || updating_)
        return Change::Busy;
    if (transport_.context().controlsAvailable && !capabilityReported_) {
        refresh();
        return Change::Unconfirmed;
    }
    if (!liveBitrate_ || requestedKbps > liveBitrate_->maxRequestedKbps)
        return Change::Unavailable;
    if (start(Control::Operation::BitrateSet,
              Stream::BitrateChange{liveBitrate_->session, requestedKbps, liveBitrate_->revision}))
        return Change::Started;
    qWarning() << "Session bitrate control: could not start bitrate change";
    return Change::Failed;
}

bool BitrateSessionController::start(Control::Operation operation, std::optional<Stream::BitrateChange> change)
{
    const auto context = transport_.context();
    if (!context.controlsAvailable || !context.activePlayback || busy())
        return false;

    const auto token = QUuid::createUuid();
    Request request{token, operation};
    const auto requestedKbps = change ? std::optional<int>(change->kbps) : std::nullopt;
    request.bitrate = std::move(change);
    if (!transport_.startRequest(Channel::Bitrate, request))
        return false;
    request_ = token;
    if (requestedKbps) {
        updating_ = requestedKbps;
        errorTimer_.stop();
        error_.clear();
        backoff_.reset();
    }
    return true;
}

void BitrateSessionController::complete(const Control::Result &result)
{
    request_ = {};
    const auto updating = updating_;
    const auto context = transport_.context();
    if (context.finishing || !context.activePlayback) {
        updating_.reset();
        return;
    }
    statusChecked_ = true;

    const bool confirmed = result.bitrate && (!liveBitrate_ ||
        (result.bitrate->session == liveBitrate_->session && result.bitrate->revision >= liveBitrate_->revision));
    const bool readback = result.status == Control::Status::BitrateReported;
    const bool applied = updating && (readback || result.status == Control::Status::BitrateApplied) &&
        confirmed && result.bitrate->requestedKbps == *updating;
    if (updating && !applied && (result.status == Control::Status::BitratePending ||
        (readback && confirmed && result.bitrate->revision == liveBitrate_->revision))) {
        if (const auto delay = backoff_.nextRetryMs()) {
            poll_.start(*delay);
            return;
        }
    }
    updating_.reset();
    if (confirmed && (!updating || applied))
        liveBitrate_ = result.bitrate;
    const bool missingStatus = !updating && result.status == Control::Status::CapabilityUnavailable;
    const bool unsupported = missingStatus && unsupportedStatusSeen_;
    unsupportedStatusSeen_ = missingStatus;
    if (unsupported)
        liveBitrate_.reset();
    const bool rejected = updating && (result.status == Control::Status::BitrateExpired ||
        result.status == Control::Status::BitrateRejected || result.status == Control::Status::BitrateFailed);
    capabilityReported_ = confirmed || unsupported || (rejected && capabilityReported_);
    if (capabilityReported_)
        backoff_.reset();
    if (!updating) {
        if (!capabilityReported_) {
            qWarning() << "Session bitrate status unconfirmed, result:" << static_cast<int>(result.status);
            if (const auto delay = backoff_.nextRetryMs())
                poll_.start(*delay);
        }
        emit changed({});
        return;
    }

    QString message;
    if (result.status == Control::Status::BitratePending || result.status == Control::Status::BitrateBusy) {
        message = SessionControlText::tr("编码器仍在处理码率变更，请稍后重新检查。");
    } else if (result.status == Control::Status::BitrateExpired) {
        message = SessionControlText::tr("码率请求在编码器执行前已到期。");
    } else if (result.status == Control::Status::BitrateRejected) {
        message = SessionControlText::tr("请求的码率超出本次串流的协商范围。");
    } else if (result.status == Control::Status::BitrateFailed) {
        message = SessionControlText::tr("编码器未能应用请求的码率。");
    } else if (!applied) {
        message = SessionControlText::tr("未收到编码器确认，请重新检查当前码率。");
    }
    error_ = message;
    if (!message.isEmpty()) {
        qWarning() << "Session bitrate control:" << message;
        errorTimer_.start();
    }
    if (updating && result.status == Control::Status::CapabilityUnavailable)
        emit liveChangeUnsupported(*updating);
    if (!applied && !rejected)
        start(Control::Operation::BitrateStatus);
    emit changeFinished(applied, message);
}

void BitrateSessionController::reset()
{
    poll_.stop();
    errorTimer_.stop();
    backoff_.reset();
    const auto cancelled = std::exchange(request_, QUuid{});
    if (!cancelled.isNull())
        transport_.cancelRequest(Channel::Bitrate, cancelled);
    error_.clear();
    liveBitrate_.reset();
    statusChecked_ = false;
    capabilityReported_ = false;
    unsupportedStatusSeen_ = false;
    updating_.reset();
}

} // namespace Aurora::SessionControl
