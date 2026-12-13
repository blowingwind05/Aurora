// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "AutoUnlockController.h"
#include "ClipboardSyncEngine.h"
#include "CompanionClient.h"
#include <QSet>
#include <QTimer>

namespace Aurora::Session {

// Owns the authenticated transports for one active playback route.
class CompanionSession final : public QObject {
    Q_OBJECT
public:
    CompanionSession(QString address, quint16 port, QByteArray pin, QSslConfiguration identity,
                     LocalClipboardAdapter local, LocalSecretStore &store, DeviceSecretKey key,
                     AutoUnlockController::SendUnlockSecret send, AutoUnlockController::SendUnlockWake wake = {});
    ~CompanionSession() override;
    void start(bool clipboardEnabled, bool unlockEnabled);
    void setVideoReady(bool ready);
    void acknowledgeUnlockInput(bool delivered) { unlock_.acknowledgeInput(delivered); }
    void acknowledgeUnlockWake(bool delivered) { unlock_.acknowledgeWake(delivered); }
    void setPreferences(bool clipboardEnabled, bool unlockEnabled);
    ClipboardSyncEngine &clipboard() { return clipboard_; }
    QString clipboardMessage() const;
    QString unlockMessage() const;

signals:
    void stateChanged();

private:
    void applyPreferences();
    void reportConnectionFailure(const QString &message);
    CompanionClient client_;
    ClipboardSyncEngine clipboard_;
    AutoUnlockController unlock_;
    const DeviceSecretKey key_;
    QString connectionMessage_, clipboardStatus_, unlockStatus_;
    QTimer connectionMessageTimer_{this};
    QTimer clipboardStatusTimer_{this};
    QTimer unlockStatusTimer_{this};
    QSet<QByteArray> loggedConnectionErrors_;
    bool clipboardEnabled_ = false, unlockEnabled_ = false;
    bool videoReady_ = false;
    bool capabilitiesKnown_ = false;
    bool clipboardSupported_ = false, lockSupported_ = false;
};

} // namespace Aurora::Session
