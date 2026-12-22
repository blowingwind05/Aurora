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
    settings.insert(QStringLiteral("liveVideoBitrateLimit"), liveLimitKbps());
    settings.remove(QStringLiteral("liveBitrateMaximum"));
    if (liveBitrate_) {
        settings.insert(QStringLiteral("bitrate"), QString::number(flow_.ceiling_kbps > 0 ? flow_.ceiling_kbps : liveBitrate_->requestedKbps));
        settings.insert(QStringLiteral("effectiveBitrateKbps"), liveBitrate_->requestedKbps);
        settings.insert(QStringLiteral("adaptiveBitrate"), flow_.ceiling_kbps > 0 && liveBitrate_->requestedKbps != flow_.ceiling_kbps);
        if (flow_.reported)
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
    if (context.liveBitrateSupported && context.displayAvailable && !flow_.reported && !poll_.isActive() &&
        start(Control::Operation::BitrateStatus))
        emit changed({});
}

void BitrateSessionController::setAdaptiveEnabled(bool enabled)
{
    if (adaptiveEnabled_ == enabled) return;
    adaptiveEnabled_ = enabled;
    adaptive_.reset();
    retryAfter_ = 0;
}

void BitrateSessionController::observeNetwork(qint64 now, NetworkSample sample)
{
    const auto context = transport_.context();
    if (now < lastSample_) return;
    lastSample_ = now;
    if (!context.activePlayback || !context.controlsAvailable || !context.liveBitrateSupported ||
        context.finishing || context.videoSettingsPending || busy() || updating_ || !liveLimitKbps() ||
        now < retryAfter_ || !flow_.ceiling_kbps) return;
    const auto &live = *liveBitrate_;
    const int ceiling = std::min(flow_.ceiling_kbps, live.maxRequestedKbps);
    const int target = adaptiveEnabled_
        ? adaptive_.suggest(now, sample, live.requestedKbps, live.encoderKbps, ceiling)
        : (live.requestedKbps != ceiling ? ceiling : 0);
    if (!target) return;
    adaptiveWrite_ = start(Control::Operation::BitrateSet,
        Stream::BitrateChange{live.session, target, live.revision});
    if (adaptiveWrite_) emit changed({});
    else retryAfter_ = now + 10000;
}

BitrateSessionController::Change BitrateSessionController::requestChange(int requestedKbps, int savedKbps)
{
    if (requestedKbps == (liveBitrate_ ? liveBitrate_->requestedKbps : savedKbps) && !temporaryRate())
        return Change::Unchanged;
    if (requestedKbps < 500 || requestedKbps > 150000 || !transport_.context().liveBitrateSupported)
        return Change::Unavailable;
    if (busy() || updating_)
        return Change::Busy;
    if (transport_.context().controlsAvailable && !flow_.reported) {
        refresh();
        return Change::Unconfirmed;
    }
    if (!liveBitrate_ || requestedKbps > liveBitrate_->maxRequestedKbps)
        return Change::Unavailable;
    if (start(Control::Operation::BitrateSet,
              Stream::BitrateChange{liveBitrate_->session, requestedKbps, liveBitrate_->revision})) {
        adaptive_.reset();
        retryAfter_ = lastSample_ + 5000;
        return Change::Started;
    }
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
        flow_.retries = 0;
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
        adaptiveWrite_ = false;
        return;
    }
    statusChecked_ = true;

    using Status = Control::Status;
    aurora_rate_reply_t reply{};
    switch (result.status) {
    case Status::BitrateReported: reply.status = AURORA_BITRATE_OK_STATUS; break;
    case Status::BitrateApplied: reply.status = AURORA_BITRATE_OK_APPLIED; break;
    case Status::BitratePending: reply.status = AURORA_BITRATE_PENDING; break;
    case Status::BitrateBusy: reply.status = AURORA_BITRATE_BUSY; break;
    case Status::TimedOut: reply.status = AURORA_BITRATE_UNAVAILABLE; break;
    case Status::CapabilityUnavailable: reply.status = AURORA_BITRATE_UNSUPPORTED; break;
    case Status::BitrateExpired: reply.status = AURORA_BITRATE_EXPIRED; break;
    case Status::BitrateRejected: reply.status = AURORA_BITRATE_REJECTED; break;
    case Status::BitrateFailed: reply.status = AURORA_BITRATE_FAILED; break;
    default: reply.status = AURORA_BITRATE_INVALID; break;
    }
    reply.target = updating.value_or(0);
    reply.automatic = adaptiveWrite_;
    reply.had_rate = liveBitrate_.has_value();
    if (liveBitrate_) reply.previous_revision = liveBitrate_->revision;
    if (result.bitrate) {
        reply.same_session = liveBitrate_ && liveBitrate_->session == result.bitrate->session;
        reply.revision = result.bitrate->revision;
        reply.actual = result.bitrate->requestedKbps;
    }
    const auto step = aurora_rate_advance(&flow_, reply);
    if (step.poll_ms) {
        poll_.start(step.poll_ms);
        if (updating) return;
    }
    updating_.reset();
    adaptiveWrite_ = false;
    if (step.accept) liveBitrate_ = result.bitrate;
    if (step.clear) liveBitrate_.reset();
    if (reply.automatic && !step.applied) {
        retryAfter_ = lastSample_ + 10000;
        adaptive_.reset();
    }
    if (reply.automatic || !updating) {
        if (step.refresh) start(Control::Operation::BitrateStatus);
        if (!updating && !flow_.reported)
            qWarning() << "Session bitrate status unconfirmed, result:" << static_cast<int>(result.status);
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
    } else if (!step.applied) {
        message = SessionControlText::tr("未收到编码器确认，请重新检查当前码率。");
    }
    error_ = message;
    if (!message.isEmpty()) {
        qWarning() << "Session bitrate control:" << message;
        errorTimer_.start();
    }
    if (updating && result.status == Control::Status::CapabilityUnavailable)
        emit liveChangeUnsupported(*updating);
    if (step.refresh)
        start(Control::Operation::BitrateStatus);
    emit changeFinished(step.applied, message);
}

void BitrateSessionController::reset()
{
    adaptive_.reset();
    flow_ = {};
    adaptiveWrite_ = false;
    retryAfter_ = lastSample_ = 0;
    poll_.stop();
    errorTimer_.stop();
    const auto cancelled = std::exchange(request_, QUuid{});
    if (!cancelled.isNull())
        transport_.cancelRequest(Channel::Bitrate, cancelled);
    error_.clear();
    liveBitrate_.reset();
    statusChecked_ = false;
    updating_.reset();
}

} // namespace Aurora::SessionControl
