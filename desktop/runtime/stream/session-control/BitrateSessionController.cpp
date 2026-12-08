// SPDX-License-Identifier: GPL-3.0-only
#include "BitrateSessionController.h"
#include "SessionControlText.h"

#include <utility>

namespace Aurora::SessionControl {
namespace Control = Stream::Control;

BitrateSessionController::BitrateSessionController(SessionControlTransport &transport) : transport_(transport)
{
    poll_.setSingleShot(true);
    connect(&poll_, &QTimer::timeout, this, &BitrateSessionController::refresh);
}

void BitrateSessionController::addSettings(QVariantMap &settings) const
{
    if (liveBitrate_) {
        settings.insert(QStringLiteral("bitrate"), QString::number(liveBitrate_->requestedKbps));
        if (capabilityReported_)
            settings.insert(QStringLiteral("liveBitrateMaximum"), liveBitrate_->maxRequestedKbps);
    }
}

void BitrateSessionController::refresh()
{
    const auto context = transport_.context();
    if (context.liveBitrateSupported && context.displayAvailable && !capabilityReported_ && !poll_.isActive())
        start(Control::Operation::BitrateStatus);
}

BitrateSessionController::Change BitrateSessionController::requestChange(int requestedKbps, int savedKbps)
{
    if (requestedKbps == (liveBitrate_ ? liveBitrate_->requestedKbps : savedKbps))
        return Change::Unchanged;
    if (requestedKbps < 500 || !transport_.context().liveBitrateSupported)
        return Change::Unavailable;
    if (busy())
        return Change::Busy;
    if (transport_.context().controlsAvailable && !capabilityReported_) {
        refresh();
        return Change::Unconfirmed;
    }
    if (!liveBitrate_ || requestedKbps > liveBitrate_->maxRequestedKbps)
        return Change::Unavailable;
    return start(Control::Operation::BitrateSet,
                 Stream::BitrateChange{liveBitrate_->session, requestedKbps, liveBitrate_->revision})
        ? Change::Started : Change::Failed;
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
    updating_ = requestedKbps;
    return true;
}

void BitrateSessionController::complete(const Control::Result &result)
{
    request_ = {};
    const auto updating = std::exchange(updating_, std::nullopt);
    const auto context = transport_.context();
    if (context.finishing || !context.activePlayback)
        return;
    statusChecked_ = true;

    const bool confirmed = result.bitrate && (!liveBitrate_ ||
        (result.bitrate->session == liveBitrate_->session && result.bitrate->revision >= liveBitrate_->revision));
    const bool recovering = !updating && liveBitrate_ && !capabilityReported_;
    if (confirmed)
        liveBitrate_ = result.bitrate;
    const bool unsupported = !updating && result.status == Control::Status::CapabilityUnavailable;
    if (unsupported)
        liveBitrate_.reset();
    capabilityReported_ = confirmed || unsupported;
    if (capabilityReported_)
        backoff_.reset();
    if (!updating) {
        if (!capabilityReported_) {
            if (const auto delay = backoff_.nextRetryMs())
                poll_.start(*delay);
        }
        emit changed(recovering && confirmed ? SessionControlText::tr("已重新确认当前码率。") : QString());
        return;
    }

    const bool applied = result.status == Control::Status::BitrateApplied && confirmed;
    QString message;
    if (applied) {
        message = SessionControlText::tr("编码器已确认新码率。");
    } else if (result.status == Control::Status::BitratePending || result.status == Control::Status::BitrateBusy) {
        message = SessionControlText::tr("编码器仍在处理码率变更，请稍后重新检查。");
    } else if (result.status == Control::Status::BitrateExpired) {
        message = SessionControlText::tr("码率请求在编码器执行前已到期。");
    } else if (result.status == Control::Status::BitrateRejected) {
        message = SessionControlText::tr("请求的码率超出本次串流的协商范围。");
    } else if (result.status == Control::Status::BitrateFailed) {
        message = SessionControlText::tr("编码器未能应用请求的码率。");
    } else {
        message = SessionControlText::tr("未收到编码器确认，请重新检查当前码率。");
    }
    if (updating && result.status == Control::Status::CapabilityUnavailable)
        emit liveChangeUnsupported(*updating);
    if (!applied)
        start(Control::Operation::BitrateStatus);
    emit changeFinished(applied, message);
}

void BitrateSessionController::reset()
{
    poll_.stop();
    backoff_.reset();
    if (busy())
        transport_.cancelRequest(Channel::Bitrate, request_);
    liveBitrate_.reset();
    statusChecked_ = false;
    capabilityReported_ = false;
    updating_.reset();
}

} // namespace Aurora::SessionControl
