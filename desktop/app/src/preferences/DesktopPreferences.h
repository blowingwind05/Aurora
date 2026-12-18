// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>

#include <optional>

namespace Aurora::Preferences {

// Absolute path to the Aurora directory shared with the installed desktop app.
QString defaultDirectory();

enum class SleepMode { System, OnAc, Always };
enum class StartupClaim { Claimed, AlreadyInitialized, Failed };

class GeneralPreferences
{
public:
    explicit GeneralPreferences(const QString &directory = defaultDirectory());

    bool closeToTray() const;
    bool setCloseToTray(bool enabled) const;

    bool fullScreenTopBarReveal() const;
    bool setFullScreenTopBarReveal(bool enabled) const;
    bool adaptiveBitrateEnabled() const;
    bool setAdaptiveBitrateEnabled(bool enabled) const;
    bool fullScreenFloatingBall() const;
    bool setFullScreenFloatingBall(bool enabled) const;

    SleepMode sleepMode() const;
    bool setSleepMode(SleepMode mode) const;

    bool managedHostAllowed() const;
    bool setManagedHostAllowed(bool allowed) const;

    bool startupInitialized() const;
    StartupClaim claimStartupInitialization() const;
    StartupClaim claimPortableHostProvisioning() const;
    bool portableHostProvisioningFailed() const;
    bool setPortableHostProvisioningFailed(bool failed) const;

private:
    QString directory_;
};

struct StreamPreferenceSnapshot
{
    QMap<QString, QString> overrides;

    // Returns the effective value, or an empty string for an unknown option.
    QString value(const QString &option) const;
    // Overlay validated host values on this snapshot without changing the store.
    StreamPreferenceSnapshot withHostOverrides(const QMap<QString, QString> &hostOverrides) const;
    QStringList arguments(bool useViewerDefault = false, bool useBundledDefaults = false) const;
    QJsonObject sessionControlSnapshot() const;
};

struct SessionControlChange
{
    QString option;
    QString value;

    // Parse a complete worker line without its line terminator.
    static std::optional<SessionControlChange> fromLine(const QString &line);
    bool isValid() const;
    bool isVideoSetting() const;
    static std::optional<SessionControlChange> fromReconfigureLine(const QString &line);
    bool isPlaybackSetting() const;
};

enum class SessionControlSaveResult { Ignored, Saved, SaveFailed };

class StreamPreferences
{
public:
    explicit StreamPreferences(const QString &directory = defaultDirectory());
    static StreamPreferences forDevice(const QString &directory, const QString &tailnetId, qint64 ownerId,
                                       const QString &hostId);

    StreamPreferenceSnapshot read() const;
    bool set(const QString &option, const QString &value) const;
    bool reset() const;
    SessionControlSaveResult applySessionControlChange(const SessionControlChange &change) const;

private:
    QString path_;
};

} // namespace Aurora::Preferences
