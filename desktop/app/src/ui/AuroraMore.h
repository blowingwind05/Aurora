// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QObject>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <functional>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;
class DesktopLog;

class AuroraMore final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString versionLabel READ versionLabel NOTIFY versionLabelChanged)
    Q_PROPERTY(QString feedbackAddress READ feedbackAddress CONSTANT)
    Q_PROPERTY(bool checking READ checking NOTIFY checkingChanged)
    Q_PROPERTY(bool updateAvailable READ updateAvailable NOTIFY updateChanged)
    Q_PROPERTY(QString updateVersion READ updateVersion NOTIFY updateChanged)
    Q_PROPERTY(QString updateNotes READ updateNotes NOTIFY updateChanged)
    Q_PROPERTY(int updateProgress READ updateProgress NOTIFY updateChanged)
    Q_PROPERTY(bool updateBusy READ updateBusy NOTIFY updateChanged)
    Q_PROPERTY(bool canInstallUpdate READ canInstallUpdate NOTIFY updateChanged)

public:
    using OpenUrl = bool (*)(const QUrl &);
    using NativeUpdateCheck = bool (*)();
    using SaveDialog = std::function<QString(const QString &)>;
    using Installer = std::function<bool(const QString &, const QByteArray &, const QByteArray &)>;
    AuroraMore(QNetworkAccessManager &network, OpenUrl openUrl);
    ~AuroraMore() override;
    void setNativeUpdateCheck(NativeUpdateCheck check, NativeUpdateCheck background = nullptr)
    { nativeUpdateCheck = check; nativeBackgroundCheck = background; }
    void setReminderContext(const QString &settingsFile, std::function<bool()> canPresent);
    void setLogExport(DesktopLog &log, SaveDialog chooseDestination);
    void setInstaller(Installer install) { installer = std::move(install); }
    void watchSessions(std::function<bool()> probe);
    void nativeUpdateAvailable(const QString &version, bool presented = false);
    void startChecks(const QByteArray &retryFullDigest = {}, int initialDelayMs = 12000);
    void setApplicationVersion(const QString &version);
    QString versionLabel() const;
    QString feedbackAddress() const;
    bool checking() const { return updateInProgress; }
    bool updateAvailable() const { return nativeAvailable || !latest.isEmpty(); }
    QString updateVersion() const { return latest; }
    QString updateNotes() const { return notes; }
    int updateProgress() const { return progress; }
    bool updateBusy() const { return busy; }
    bool canInstallUpdate() const { return installer && !full.digest.isEmpty(); }

    Q_INVOKABLE void request(const QString &action);

signals:
    void versionLabelChanged();
    void checkingChanged();
    void updateChanged();
    void showUpdateDetails();
    void notice(const QString &message);

private:
    struct Package {
        QString path;
        QByteArray digest;
        qint64 size = 0;
    };
    void checkUpdates(bool manual = true);
    struct Source {
        QNetworkReply *reply = nullptr;
        QTimer timer;
        QElapsedTimer elapsed;
        qint64 offset = 0;
        bool validated = false;
        int redirects = 0;
    };
    void startRequest(int source, const QUrl &url);
    void startSource(int source);
    bool followRedirect(int source);
    void sourceFailed(int source, const QString &message, const char *reason = "manifest");
    void logSource(int source, const char *event, const char *reason);
    bool validateDownload(int source);
    bool resetDownload();
    void replyFinished(int source);
    void stopSource(int source);
    void finish(const QString &message);
    void refreshBusy();
    void showDetails();
    void markPresented();
    void scheduleReminder();
    void tryReminder();
    void download(bool patch);
    bool consumeDownload(int source);
    void failedDownload(const QString &message);
    void handoff();
    void clearReply();

    QNetworkAccessManager &network;
    const OpenUrl openUrl;
    NativeUpdateCheck nativeUpdateCheck = nullptr;
    NativeUpdateCheck nativeBackgroundCheck = nullptr;
    QString reminderSettings;
    std::function<bool()> canPresent;
    bool reminderPending = false;
    DesktopLog *desktopLog = nullptr;
    SaveDialog saveDialog;
    Source sources[2]; // GitHub and CNB
    QElapsedTimer downloadClock;
    int winner = -1;
    bool retryOther = false;
    QTimer periodic, idle;
    QByteArray retryDigest;
    QString currentVersion, latest, notes;
    bool hasSnapshot = false;
    bool updateInProgress = false;
    bool interactive = false;
    bool nativeAvailable = false;
    bool busy = false;
    bool usePatch = false;
    bool releaseFromCnb = false;
    int progress = -1;
    Package full, patch;
    std::function<bool()> sessionProbe;
    Installer installer;
    std::unique_ptr<QTemporaryDir> staging;
    QFile file;
    QCryptographicHash hash{QCryptographicHash::Sha256};
};
