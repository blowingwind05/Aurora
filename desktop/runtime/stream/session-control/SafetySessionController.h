// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "SessionControlTransport.h"

#include <QTimer>
#include <QVariantMap>

namespace Aurora::SessionControl {

class SafetySessionController final : public QObject
{
    Q_OBJECT

public:
    explicit SafetySessionController(SessionControlTransport &transport);
    QVariantMap state() const;
    QVariantMap audioGain() const;
    bool canUseActiveSafetyControls() const;
    bool hasPendingAudioGainWrite() const { return writingAudioGain_ || queuedAudioGain_ || verifyingAudioGain_; }
    bool busy() const { return !safetyRequest_.isNull() || !audioGainRequest_.isNull(); }
    bool needsService() const { return busy() || safetyRefresh_.isActive() || audioGainRefresh_.isActive() ||
        sasMessageTimer_.isActive() || safetyMessageTimer_.isActive() || audioGainMessageTimer_.isActive(); }
    bool matches(Channel channel, const QUuid &token) const;
    void initializePreferences(const QJsonObject &preferences);
    void refresh();
    void requestSafety(const QString &option, bool enabled);
    void requestAudioGain(int gain);
    bool finishSession();
    void completeSafety(const Stream::Control::Result &result);
    void completeAudioGain(const Stream::Control::Result &result);
    void revoke();

signals:
    void changed();
    void audioGainChanged();
    void preferenceChangeRequested(const QString &option, const QString &value);

private:
    bool startSessionSafety(Stream::SessionSafetyAction action);
    void requestSas();
    void setSasMessage(const QString &message);
    void retryUnconfirmedSessionSafety();
    bool sendPendingSafetyChange();
    bool startSafetyCommand(Channel channel, QUuid &request, Stream::SessionSafetyAction action,
                            std::optional<int> gain = {});
    aurora_safety_view_t gainView(int target = -1) const;
    void refreshAudioGain();
    void restoreAudioGain();
    bool startAudioGain(std::optional<int> gain = {});
    void sendQueuedAudioGain();
    void revokeSessionSafety();
    void revokeAudioGain();
    void reportSafetyFailure(bool userInitiated);
    void reportAudioGainFailure(const QString &message);

    SessionControlTransport &transport_;
    QUuid safetyRequest_;
    Stream::SessionSafetyAction safetyAction_ = Stream::SessionSafetyAction::Status;
    std::optional<Stream::Control::SessionSafetyState> safetyState_;
    bool safetyUnsupported_ = false;
    bool unsupportedStatusSeen_ = false;
    QTimer safetyRefresh_{this};
    StreamSession::SafetyReadBackoff safetyReadBackoff_;
    QTimer audioGainRefresh_{this};
    StreamSession::SafetyReadBackoff audioGainReadBackoff_;
    bool safetyConfirmed_ = false;
    QMap<QString, StreamSession::SafetyChange> safetyChanges_;
    QString sasMessage_;
    QTimer sasMessageTimer_{this};
    QString safetyMessage_;
    QTimer safetyMessageTimer_{this};
    QUuid audioGainRequest_;
    bool audioGainProbed_ = false;
    bool unsupportedGainStatusSeen_ = false;
    bool audioGainPreferencePending_ = false;
    std::optional<int> confirmedAudioGain_;
    std::optional<int> writingAudioGain_;
    std::optional<int> queuedAudioGain_;
    std::optional<int> verifyingAudioGain_;
    QString audioGainMessage_;
    QTimer audioGainMessageTimer_{this};
};

} // namespace Aurora::SessionControl
