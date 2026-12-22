// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "SessionControlTransport.h"
#include "../qt-session/AuroraDisplayControls.h"

#include <QSize>
#include <QTimer>

#include <functional>

namespace Aurora::SessionControl {

class DisplaySessionController final : public QObject
{
    Q_OBJECT

public:
    struct VideoFormatChange
    {
        QString displayId;
        AuroraDisplayControls::VideoFormat format;
        bool alreadyCurrent;
    };

    DisplaySessionController(SessionControlTransport &transport, std::function<bool()> privacyAllowsChanges,
                             std::function<bool()> restoreVideoFormat);
    QVariantMap state() const;
    std::optional<VideoFormatChange> planVideoFormat(QVariantMap current, QVariantMap requested,
                                                   const QSize &reportedVideoSize, const QString &option = {}) const;
    void setVideoFormats(quint32 formats, quint32 hardware = 0);
    void setPresentedVideoFormat(quint32 format) { presentedFormat_ = format; }
    quint32 availableVideoFormats() const;
    bool switchActive() const { return displaySwitch_.active(); }
    bool busy() const { return !displayRequest_.isNull() || switchActive(); }
    bool needsService() const;
    bool blocksPlaybackReplacement() const;
    bool matches(const QUuid &token) const { return !displayRequest_.isNull() && displayRequest_ == token; }
    bool requestDisplay(const QString &operation, const QString &id = {});
    void discover();
    void refresh();
    bool beginDisplaySwitch(const QString &id, AuroraDisplayControls::VideoFormat format = {});
    void beginPausedDisplaySwitch(bool paused);
    void beginPreparedVideoFormat(bool prepared);
    void confirmDisplayRelease(bool released);
    void complete(const Stream::Control::Result &result);
    void reset();
    void clearRequest();
    void refreshAfterPrivacyChange(bool displayOff);

signals:
    void changed();
    void formatChangeFinished(bool applied, bool fallback, const QString &message);
    void releaseUnconfirmed();
    void stopRequested();

private:
    bool startDisplayOperation(const QString &operation, const QString &id = {}, bool silentList = false);
    void finishDisplaySwitch(const QString &message, bool uncertain = false, bool applied = false, bool fallback = false);
    void settleDisplaySwitch(const QString &message, bool uncertain, bool applied, bool fallback);
    void armSwitchTimeout();
    std::optional<AuroraDisplayControls::VideoFormat> nextCandidate() const;
    void refreshPrivacyDisplay();
    void setDisplayMessage(const QString &message, bool inProgress = false);

    SessionControlTransport &transport_;
    std::function<bool()> privacyAllowsChanges_;
    QUuid displayRequest_;
    bool displayPausePending_ = false;
    bool cadenceOnly_ = false;
    int fpsAfterSelection_ = 0;
    QString queuedSelection_;
    bool waitingForInventory_ = false;
    quint32 presentedFormat_ = 0;
    quint32 localVideoFormats_ = 0;
    quint32 hardwareVideoFormats_ = 0;
    AuroraDisplayControls::VideoFormat previousFormat_;
    std::optional<AuroraDisplayControls::VideoFormat> nextCandidate_;
    bool retryAfterRelease_ = false;
    bool releaseRetried_ = false;
    bool releaseBlocked_ = false;
    bool restoringFormat_ = false;
    bool submittedFormat_ = false;
    quint32 supersededGeneration_ = 0;
    bool formatPreparationPending_ = false;
    struct ReleaseOutcome
    {
        QString message;
        bool applied;
        bool fallback;
    };
    std::optional<ReleaseOutcome> releasePending_;
    quint64 displaySwitchSequence_ = 0;
    bool refreshAfterRejection_ = false;
    bool recheckingDisplays_ = false;
    bool silentList_ = false;
    bool discardPrivacyInventory_ = false;
    AuroraDisplayControls::DisplaySwitch displaySwitch_;
    aurora_display_flow_t inventoryChange_{};
    AuroraDisplayControls::PrivacyDisplayRefresh privacyDisplayRefresh_;
    QTimer privacyDisplayPoll_{this};
    QTimer discoveryPoll_{this};
    QTimer topologyPoll_{this};
    int discoveryAttempts_ = 0;
    bool unsupportedInventorySeen_ = false;
    QVariantMap displaySnapshot_;
    QString displayOperation_;
    QTimer displayMessageTimer_{this};
    QString displayMessage_;
};

} // namespace Aurora::SessionControl
