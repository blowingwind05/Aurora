// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "SessionControlTransport.h"

#include "aurora_session.h"
#include <QTimer>
#include <QUrl>
#include <QVariantMap>

namespace Aurora::SessionControl {

class DisplaySessionController;

class PrivacySessionController final : public QObject
{
    Q_OBJECT

public:
    PrivacySessionController(SessionControlTransport &transport, DisplaySessionController &display);
    QVariant state() const;
    QString message() const;
    QVariantMap appearance() const { return privacyAppearance_; }
    std::optional<Stream::Control::PrivacyState> reportedState() const { return privacyState_; }
    bool busy() const { return !privacyRequest_.isNull(); }
    bool needsService() const { return busy() || privacyStatusPoll_.isActive() ||
        privacyFeedbackTimer_.isActive() || appearanceFeedbackTimer_.isActive(); }
    bool canEditAppearance() const;
    bool allowsDisplayChanges() const;
    bool matches(const QUuid &token) const { return !privacyRequest_.isNull() && privacyRequest_ == token; }
    void initializePreferences(const QJsonObject &preferences);
    void refresh();
    void setMode(const QString &mode);
    bool requestAppearance(const QString &action, const QUrl &image);
    void cancelAppearance();
    void complete(const Stream::Control::Result &result);
    void revoke();
    void clearRequest() { privacyRequest_ = {}; queuedMode_.clear(); lastReportedMode_.clear(); privacyTarget_.reset(); appearanceRequest_.reset(); aurora_privacy_revoke(&session_); }

signals:
    void changed();
    void appearanceChanged();
    void preferenceChangeRequested(const QString &option, const QString &value);

private:
    bool privacyModeConfirmed() const;
    bool startPrivacy(Stream::Control::Operation operation, const QString &appearanceFile = {});
    bool applyPrivacyMode(const QString &mode);
    void schedulePrivacyStatusRead();

    SessionControlTransport &transport_;
    DisplaySessionController &display_;
    std::optional<Stream::Control::PrivacyState> privacyState_;
    QTimer privacyStatusPoll_{this};
    aurora_privacy_session_t session_ = aurora_privacy_initial();
    QUuid privacyRequest_;
    std::optional<Stream::Control::PrivacyState> privacyTarget_;
    QString queuedMode_, lastReportedMode_;
    bool privacyPreferencePending_ = false;
    bool privacyDisplayOffConfirmed_ = false;
    QTimer privacyFeedbackTimer_{this};
    QString privacyFeedback_;
    QTimer appearanceFeedbackTimer_{this};
    QVariantMap privacyAppearance_;
    std::optional<Stream::Control::Operation> appearanceRequest_;
};

} // namespace Aurora::SessionControl
