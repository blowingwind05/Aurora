// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "SessionControlTransport.h"

#include <QTimer>
#include <QVariantMap>

namespace Aurora::SessionControl {

class BitrateSessionController final : public QObject
{
    Q_OBJECT

public:
    enum class Change { Unchanged, Busy, Unconfirmed, Unavailable, Failed, Started };

    explicit BitrateSessionController(SessionControlTransport &transport);
    void addSettings(QVariantMap &settings) const;
    void refresh();
    Change requestChange(int requestedKbps, int savedKbps);
    int liveLimitKbps() const { return capabilityReported_ && liveBitrate_ ? liveBitrate_->maxRequestedKbps : 0; }
    bool statusChecked() const { return statusChecked_; }
    bool needsService() const { return busy() || poll_.isActive() || errorTimer_.isActive(); }
    const std::optional<Stream::Control::VideoBitrate> &liveBitrate() const { return liveBitrate_; }
    bool busy() const { return !request_.isNull(); }
    bool matches(const QUuid &token) const { return busy() && request_ == token; }
    void complete(const Stream::Control::Result &result);
    void reset();

signals:
    void changed(const QString &message);
    void changeFinished(bool applied, const QString &message);
    void errorDismissed(const QString &message);
    void liveChangeUnsupported(int requestedKbps);

private:
    bool start(Stream::Control::Operation operation, std::optional<Stream::BitrateChange> change = {});

    SessionControlTransport &transport_;
    std::optional<Stream::Control::VideoBitrate> liveBitrate_;
    bool statusChecked_ = false;
    bool capabilityReported_ = false;
    bool unsupportedStatusSeen_ = false;
    QTimer poll_{this};
    QTimer errorTimer_{this};
    StreamSession::SafetyReadBackoff backoff_;
    QString error_;
    QUuid request_;
    std::optional<int> updating_;
};

} // namespace Aurora::SessionControl
