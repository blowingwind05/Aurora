// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "HostAdminClient.h"
#include "InstalledHostService.h"
#include "BundledHost.h"
#include "PortPreflight.h"
#include "SunshineSettings.h"

#include <QObject>

#include <atomic>
#include <functional>
#include <memory>

namespace Aurora::Host {

class LifecycleWorker;
class WindowsClipboardPipeClient;

class ReadinessAdmin
{
public:
    virtual ~ReadinessAdmin() = default;
    virtual AdminIdentity identity() const { return {}; }
    // Completions belong to the worker thread. Destruction cancels pending work.
    virtual bool readConfig(HostAdminClient::Completion completion) = 0;
    virtual bool publishWallpaper(const QByteArray &, HostAdminClient::ApprovalStillCurrent, std::function<void()>) { return false; }
    virtual bool saveConfig(HostAdminClient::PreparePayload, HostAdminClient::VerifyReadback, HostAdminClient::Completion)
    {
        return false;
    }
    virtual bool readPendingPairings(HostAdminClient::PendingCompletion) { return false; }
    virtual bool approvePairing(SupervisorPairingApproval, HostAdminClient::ApprovalCompletion,
                                HostAdminClient::ApprovalStillCurrent) { return false; }
};

struct LifecycleDependencies
{
    std::function<std::unique_ptr<HostProcess>()> makeProcess;
    std::function<PortCheck(HostPlatform, const PortFamily &)> checkPortOwnership;
    std::function<std::unique_ptr<ReadinessAdmin>(const QString &, const QByteArray &, QString &)> openAdmin;
    std::function<std::unique_ptr<InstalledHostService>()> makeService;
    std::function<std::unique_ptr<WindowsClipboardPipeClient>()> makeClipboardClient;
};

struct LifecycleTiming
{
    int startupTimeoutMs = 60000;
    int pollMs = 200;
    int automaticRestartCooldownMs = 30000;
};

class LifecycleController final : public QObject
{
    Q_OBJECT

public:
    enum class Phase { Stopped, Starting, Ready, Restarting, Stopping, Failed };
    Q_ENUM(Phase)
    enum class Backend { Detecting, Portable, WindowsService };

    struct State
    {
        quint64 request = 0;
        Phase phase = Phase::Stopped;
        QString error;
        bool cleanupPending = false;
        QString settingsSession;
        AdminIdentity adminIdentity;
        Backend backend = Backend::Portable;
        bool serviceActive = false;
        bool serviceStatusKnown = false;
        bool serviceInstalled = false;
        InstalledHostService::Companion serviceCompanion = InstalledHostService::Companion::Unknown;
        InstalledHostService::Payload servicePayload = InstalledHostService::Payload::Unknown;
        qint64 portableProcessId = 0;
        bool serviceUpgradeNeeded() const
        {
            return serviceCompanion == InstalledHostService::Companion::Missing ||
                servicePayload == InstalledHostService::Payload::Different;
        }
    };

    LifecycleController(std::optional<HostLayout> layout, bool restoreHosting, QObject *parent = nullptr);
    LifecycleController(std::optional<HostLayout> layout, LifecycleDependencies dependencies, LifecycleTiming timing,
                        QObject *parent = nullptr, bool restoreHosting = false);
    ~LifecycleController() override;

    // All calls belong to the controller's Qt event-loop thread.
    State state() const { return state_; }
    bool start();
    bool restart();
    bool stop();
    bool shutdown();
    bool refreshService();
    void publishWallpaper(const QByteArray &jpeg);

    // Accepts one settings operation at a time while Ready. An accepted operation
    // completes asynchronously on this thread while the controller lives.
    bool adminBusy() const { return bool(pendingAdmin_); }
    bool settingsBusy() const { return adminBusy(); }
    bool readSettings(SettingsReadCompletion completion);
    bool saveSettings(SettingsEdit edit, SettingsSaveCompletion completion);

    // Pass the authenticated session captured by the coordinator for this request.
    bool readPendingPairings(const QString &session, HostAdminClient::PendingCompletion completion);
    // The optional guard must safely read the caller's authorization on the worker thread.
    bool approvePairing(const QString &session, SupervisorPairingApproval approval,
                        HostAdminClient::ApprovalCompletion completion, HostAdminClient::ApprovalStillCurrent stillCurrent = {});

signals:
    void stateChanged();
    void wallpaperPublished(const QByteArray &jpeg);
    void shutdownFinished();
    void serviceRefreshed();

private:
    struct PendingAdmin;
    friend class LifecycleWorker;
    enum class Action { Start, Restart, Stop, Shutdown };

    bool acceptsRequests() const;
    void submit(Action action, Phase phase);
    void enqueue(Action action, quint64 request);
    void setState(State state);

    std::shared_ptr<std::atomic<quint64>> latest_;
    LifecycleWorker *worker_ = nullptr;
    State state_;
    std::unique_ptr<PendingAdmin> pendingAdmin_;
    quint64 nextAdminOperation_ = 0;
    bool closing_ = false;
};

} // namespace Aurora::Host

Q_DECLARE_METATYPE(Aurora::Host::LifecycleController::State)
Q_DECLARE_METATYPE(Aurora::Host::HostAdminClient::PendingResult)
Q_DECLARE_METATYPE(Aurora::Host::HostAdminClient::ApprovalResult)
