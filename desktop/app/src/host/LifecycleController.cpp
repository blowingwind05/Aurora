// SPDX-License-Identifier: GPL-3.0-only
#include "LifecycleController.h"
#include "HostCompanionServer.h"
#include "WindowsClipboardPipeClient.h"
#include <QCryptographicHash>
#include <QDebug>
#include "SettingsSession.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace Aurora::Host {
namespace {

using Phase = LifecycleController::Phase;
using Backend = LifecycleController::Backend;
using ServicePhase = InstalledHostService::Phase;
using ServiceStatus = InstalledHostService::Status;

LifecycleDependencies productionDependencies()
{
    LifecycleDependencies dependencies;
#ifdef Q_OS_WIN
    dependencies.makeService = makeWindowsHostService;
#endif
    return dependencies;
}

class BundledReadinessAdmin final : public ReadinessAdmin
{
public:
    explicit BundledReadinessAdmin(std::unique_ptr<HostAdminClient> admin) : admin_(std::move(admin)) {}

    AdminIdentity identity() const override { return admin_->identity(); }

    bool readConfig(HostAdminClient::Completion completion) override
    {
        return admin_->readConfig(std::move(completion));
    }

    bool saveConfig(HostAdminClient::PreparePayload prepare, HostAdminClient::VerifyReadback verify,
                    HostAdminClient::Completion completion) override
    {
        return admin_->saveConfig(std::move(prepare), std::move(verify), std::move(completion));
    }

    bool publishWallpaper(const QByteArray &jpeg, HostAdminClient::ApprovalStillCurrent current,
                          std::function<void()> published) override
    {
        return admin_->publishWallpaper(jpeg, std::move(current), std::move(published));
    }

    bool readPendingPairings(HostAdminClient::PendingCompletion completion) override
    {
        return admin_->readPendingPairings(std::move(completion));
    }

    bool approvePairing(SupervisorPairingApproval approval, HostAdminClient::ApprovalCompletion completion,
                        HostAdminClient::ApprovalStillCurrent stillCurrent) override
    {
        return admin_->approvePairing(std::move(approval), std::move(completion), std::move(stillCurrent));
    }

private:
    std::unique_ptr<HostAdminClient> admin_;
};

std::unique_ptr<ReadinessAdmin> openPinnedAdmin(const QString &profile, const QByteArray &password, QString &error)
{
    auto admin = HostAdminClient::open(profile, password, error);
    if (!admin)
        return {};
    return std::make_unique<BundledReadinessAdmin>(std::move(admin));
}

bool canRetry(HostAdminClient::Error error)
{
    using Error = HostAdminClient::Error;
    return error == Error::Network || error == Error::Tls || error == Error::Timeout;
}

QString stalePairingSession()
{
    return QStringLiteral("Sunshine 管理会话已变化，请重新确认配对请求。");
}

QString unavailablePairingOperation()
{
    return QStringLiteral("当前 Sunshine 管理会话无法处理配对请求。");
}

bool lostAuthentication(HostAdminClient::Error error)
{
    return error == HostAdminClient::Error::Unauthorized || error == HostAdminClient::Error::Tls;
}

} // namespace

struct LifecycleController::PendingAdmin
{
    quint64 operation = 0;
    QString session;
    std::optional<SettingsEdit> edit;
    SettingsReadCompletion read;
    SettingsSaveCompletion save;
    HostAdminClient::PendingCompletion pending;
    HostAdminClient::ApprovalCompletion approve;

    void cancel()
    {
        if (edit)
            save(rejectedSettingsEdit(*edit, SettingsStatus::Cancelled, cancelledSettingsMessage()));
        else if (read)
            read({session, SettingsStatus::Cancelled, cancelledSettingsMessage(), std::nullopt});
        else if (pending)
            pending({HostAdminClient::Error::Cancelled, 0, stalePairingSession(), {}});
        else
            approve({HostAdminClient::Error::Cancelled, 0, stalePairingSession()});
    }
};

class LifecycleWorker final : public QObject
{
    Q_OBJECT

public:
    LifecycleWorker(std::optional<HostLayout> layout, LifecycleDependencies dependencies, LifecycleTiming timing,
                    std::shared_ptr<std::atomic<quint64>> latest)
        : layout_(std::move(layout)), dependencies_(std::move(dependencies)), timing_(timing), latest_(std::move(latest))
    {
        timing_.pollMs = std::max(1, timing_.pollMs);
        timing_.startupTimeoutMs = std::max(1, timing_.startupTimeoutMs);
        timing_.automaticRestartCooldownMs = std::max(0, timing_.automaticRestartCooldownMs);
        if (!dependencies_.checkPortOwnership)
            dependencies_.checkPortOwnership = checkPorts;
        if (!dependencies_.openAdmin)
            dependencies_.openAdmin = openPinnedAdmin;
        if (dependencies_.makeService)
            service_ = dependencies_.makeService();
        timer_.setInterval(timing_.pollMs);
        timer_.setTimerType(Qt::PreciseTimer);
        connect(&timer_, &QTimer::timeout, this, [this] { poll(); });
    }

    void initialize(bool restoreHosting)
    {
        if (service_) {
            serviceClock_.start();
            timer_.start();
            if (current()) {
                const auto observed = service_->status();
                if (restoreHosting && observed.phase == ServicePhase::Stopped)
                    beginServiceOperation(ServiceOperation::Start);
                observeService(observed);
            }
            return;
        }
        if (current() && restoreHosting && layout_)
            beginStart(Phase::Starting);
        else if (dependencies_.makeService)
            publish(Phase::Stopped);
    }

    void handle(LifecycleController::Action action, quint64 request)
    {
        using Action = LifecycleController::Action;
        if (latest_->load() != request)
            return;
        request_ = request;
        lastAutomaticRestart_.invalidate();
        if (action == Action::Shutdown) {
            timer_.stop();
            QString error;
            cleanUp(error);
            host_.reset();
            QThread::currentThread()->quit();
            return;
        }

        if (service_) {
            const auto observed = service_->status();
            if (!current())
                return;
            // A new controller request invalidates even a readiness read still in flight.
            cancelRead();
            if (observed.phase != ServicePhase::Absent) {
                serviceError_.clear();
                const auto operation = action == Action::Start ? ServiceOperation::Start
                    : action == Action::Restart ? ServiceOperation::RestartStop : ServiceOperation::Stop;
                beginServiceOperation(operation);
            }
            observeService(observed);
            return;
        }

        if (action == Action::Start || action == Action::Restart) {
            beginStart(action == Action::Start ? Phase::Starting : Phase::Restarting);
            return;
        }

        QString error;
        const bool stopped = cleanUp(error);
        publish(stopped ? Phase::Stopped : Phase::Failed, error, !stopped);
    }

    void refreshService()
    {
        if (serviceOperation_ == ServiceOperation::None)
            serviceError_.clear();
        poll();
        emit serviceRefreshed();
    }

    void readSettings(quint64 request, quint64 operation, const QString &session)
    {
        if (!settingsCurrent(request, session)) {
            emit settingsReadFinished(operation, {session, SettingsStatus::Stale, staleSettingsMessage(), std::nullopt});
            return;
        }
        settings_->read([this, request, operation, session](SettingsReadResult result, HostAdminClient::Error error) {
            QMetaObject::invokeMethod(this, [this, request, operation, session, result = std::move(result), error] {
                if (!settingsCurrent(request, session))
                    return;
                emit settingsReadFinished(operation, result);
                if (lostAuthentication(error)) {
                    if (backend_ == Backend::Portable)
                        publish(Phase::Stopping);
                    fail(result.error);
                }
            }, Qt::QueuedConnection);
        });
    }

    void saveSettings(quint64 request, quint64 operation, const SettingsEdit &edit)
    {
        const auto session = edit.version.session;
        if (!settingsCurrent(request, session)) {
            emit settingsSaveFinished(operation, rejectedSettingsEdit(edit, SettingsStatus::Stale, staleSettingsMessage()));
            return;
        }
        settings_->save(edit, [this, request, operation, session](SettingsSaveResult result, HostAdminClient::Error error) {
            QMetaObject::invokeMethod(this, [this, request, operation, session, result = std::move(result), error] {
                if (!settingsCurrent(request, session))
                    return;
                emit settingsSaveFinished(operation, result);
                if (lostAuthentication(error)) {
                    if (backend_ == Backend::Portable)
                        publish(Phase::Stopping);
                    fail(result.error);
                }
            }, Qt::QueuedConnection);
        });
    }

private:
    template <typename Result>
    auto pairingCompletion(quint64 request, quint64 operation, const QString &session,
                           void (LifecycleWorker::*signal)(quint64, const Result &))
    {
        return [this, request, operation, session, signal](Result result) {
            QMetaObject::invokeMethod(this, [this, request, operation, session, signal, result = std::move(result)] {
                if (!settingsCurrent(request, session))
                    return;
                (this->*signal)(operation, result);
                if (lostAuthentication(result.error)) {
                    if (backend_ == Backend::Portable)
                        publish(Phase::Stopping);
                    fail(result.message);
                }
            }, Qt::QueuedConnection);
        };
    }

public:
    void publishWallpaper(quint64 request, const QString &session, const QByteArray &jpeg)
    {
        if (admin_ && backend_ == Backend::WindowsService)
            admin_->publishWallpaper(jpeg, [this, request, session] {
                return backend_ == Backend::WindowsService && settingsCurrent(request, session);
            }, [this, request, session, jpeg] { emit wallpaperPublished(request, session, jpeg); });
    }

    void readPendingPairings(quint64 request, quint64 operation, const QString &session)
    {
        if (!settingsCurrent(request, session)) {
            emit pendingPairingsFinished(operation, {HostAdminClient::Error::StaleSession, 0, stalePairingSession(), {}});
            return;
        }
        if (backend_ == Backend::WindowsService) {
            // This service contract provides the certificate grant flow without legacy PIN requests.
            emit pendingPairingsFinished(operation, {HostAdminClient::Error::None, 0, {}, {}, true});
            return;
        }
        if (!admin_->readPendingPairings(pairingCompletion(request, operation, session, &LifecycleWorker::pendingPairingsFinished)))
            emit pendingPairingsFinished(operation, {HostAdminClient::Error::Unavailable, 0, unavailablePairingOperation(), {}});
    }

    void approvePairing(quint64 request, quint64 operation, const QString &session, SupervisorPairingApproval approval,
                        HostAdminClient::ApprovalStillCurrent stillCurrent)
    {
        if (!settingsCurrent(request, session)) {
            emit pairingApprovalFinished(operation, {HostAdminClient::Error::StaleSession, 0, stalePairingSession()});
            return;
        }
        if (backend_ == Backend::WindowsService && !approval.isClientGrantOperation()) {
            emit pairingApprovalFinished(operation, {HostAdminClient::Error::Unavailable, 0, unavailablePairingOperation()});
            return;
        }
        if (companion_ && approval.expiresClientGrants())
            companion_->clearGrants();
        const auto certificate = approval.grantCertificate();
        const auto scope = approval.grantScope();
        const QDeadlineTimer expiry(5 * 60 * 1000);
        auto finish = pairingCompletion(request, operation, session, &LifecycleWorker::pairingApprovalFinished);
        if (!admin_->approvePairing(std::move(approval),
                [this, request, session, certificate, scope, expiry, finish](HostAdminClient::ApprovalResult result) {
                    if (result && companion_ && !certificate.isEmpty() && settingsCurrent(request, session)) {
                        // Moonlight proofs carry DER; normalize PEM from other callers to the same leaf digest.
                        const auto pem = QSslCertificate::fromData(certificate, QSsl::Pem);
                        const auto cert = pem.isEmpty() ? QSslCertificate(certificate, QSsl::Der) : pem.first();
                        if (!cert.isNull())
                            companion_->acceptGrant(cert.digest(QCryptographicHash::Sha256), scope, expiry);
                    }
                    finish(std::move(result));
                },
                [this, request, session, stillCurrent = std::move(stillCurrent)] {
                    return settingsCurrent(request, session) && (!stillCurrent || stillCurrent());
                }))
            emit pairingApprovalFinished(operation, {HostAdminClient::Error::Unavailable, 0, unavailablePairingOperation()});
    }

signals:
    void wallpaperPublished(quint64 request, const QString &session, const QByteArray &jpeg);
    void progressed(const Aurora::Host::LifecycleController::State &state);
    void serviceRefreshed();
    void settingsReadFinished(quint64 operation, const Aurora::Host::SettingsReadResult &result);
    void settingsSaveFinished(quint64 operation, const Aurora::Host::SettingsSaveResult &result);
    void pendingPairingsFinished(quint64 operation, const Aurora::Host::HostAdminClient::PendingResult &result);
    void pairingApprovalFinished(quint64 operation, const Aurora::Host::HostAdminClient::ApprovalResult &result);

private:
    bool current() const { return latest_->load() == request_; }

    bool settingsCurrent(quint64 request, const QString &session)
    {
        return current() && request == request_ && phase_ == Phase::Ready && settings_ &&
            settings_->id() == session && backendReady();
    }

    bool backendReady()
    {
        if (backend_ == Backend::Portable)
            return host_ && host_->running();
        const auto observed = service_->status();
        return observed.phase == ServicePhase::Running && observed.ready && observed.processId == serviceProcessId_;
    }

    void publish(Phase phase, const QString &error = {}, bool cleanupPending = false)
    {
        phase_ = phase;
        if (current()) {
            const bool ready = phase == Phase::Ready && settings_ && admin_;
            const auto identity = ready ? admin_->identity() : AdminIdentity{};
            emit progressed({request_, phase, error, cleanupPending, ready ? settings_->id() : QString{}, identity,
                             backend_, serviceActive_, serviceStatusKnown_, serviceInstalled_, serviceCompanion_, servicePayload_,
                             host_ ? host_->processId() : 0});
        }
    }

    void cancelRead()
    {
        ++readId_;
        clipboardClient_.reset();
        companion_.reset();
        settings_.reset();
        admin_.reset();
    }

    bool cleanUp(QString &error)
    {
        if (!service_)
            timer_.stop();
        cancelRead();
        if (host_ && !host_->stop(error)) {
            if (error.isEmpty())
                error = QStringLiteral("内置 Sunshine 进程仍在退出。");
            return false;
        }
        host_.reset();
        return true;
    }

    void fail(QString error)
    {
        if (backend_ == Backend::WindowsService) {
            cancelRead();
            nextServiceAdminAttempt_ = serviceClock_.elapsed() + 1000;
            serviceAdminError_ = QStringLiteral("当前无法验证锁屏服务的本机授权接口。");
            observeService(service_->status());
            return;
        }
        QString cleanupError;
        const bool stopped = cleanUp(cleanupError);
        if (!cleanupError.isEmpty())
            error += QLatin1Char(' ') + cleanupError;
        publish(Phase::Failed, error, !stopped);
    }

    void beginStart(Phase phase)
    {
        QString error;
        if (!cleanUp(error)) {
            publish(Phase::Failed, error, true);
            return;
        }
        if (!current())
            return;

        if (!layout_) {
            publish(Phase::Failed, QStringLiteral("当前 Aurora 包中没有可用的被控组件。"));
            return;
        }
        publish(phase);
        const auto ports = dependencies_.checkPortOwnership(layout_->platform(), bundledPorts());
        if (!current())
            return;
        if (ports.status != PortCheck::Status::Available) {
            publish(Phase::Failed, ports.errorMessage());
            return;
        }

        if (dependencies_.makeProcess)
            host_ = std::make_unique<BundledHost>(*layout_, dependencies_.makeProcess());
        else
            host_ = std::make_unique<BundledHost>(*layout_);
        if (!current())
            return;

        const bool started = host_->start(error);
        if (!current())
            return;
        if (!started) {
            fail(error.isEmpty() ? QStringLiteral("无法启动内置 Sunshine。") : error);
            return;
        }

        lastReadError_.clear();
        nextReadMs_ = 0;
        startup_.start();
        timer_.start();
        poll();
    }

    void handleExit()
    {
        const auto code = host_->exitCode();
        if (phase_ == Phase::Ready && code == BundledHost::restartRequestedExitCode) {
            if (lastAutomaticRestart_.isValid() && lastAutomaticRestart_.elapsed() < timing_.automaticRestartCooldownMs) {
                fail(QStringLiteral("内置 Sunshine 连续请求重启，请重新启用。"));
                return;
            }
            lastAutomaticRestart_.start();
            beginStart(Phase::Restarting);
            return;
        }
        fail(QStringLiteral("内置 Sunshine 已退出。日志位于 %1").arg(layout_->logFile()));
    }

    void readinessTimedOut()
    {
        auto error = QStringLiteral("内置 Sunshine 未能在启动期限内通过管理接口验证。");
        if (!lastReadError_.isEmpty())
            error += QLatin1Char(' ') + lastReadError_;
        fail(error);
    }

    void poll()
    {
        if (!current())
            return;
        if (service_) {
            observeService(service_->status());
            return;
        }
        if (!host_)
            return;
        if (!host_->running()) {
            handleExit();
            return;
        }
        if (phase_ == Phase::Ready)
            return;

        const auto elapsed = startup_.elapsed();
        if (elapsed >= timing_.startupTimeoutMs) {
            readinessTimedOut();
            return;
        }
        if (!admin_ && elapsed >= nextReadMs_)
            beginRead();
    }

    void beginRead()
    {
        auto password = host_->launchPassword();
        if (password.isEmpty()) {
            handleExit();
            return;
        }
        admin_ = dependencies_.openAdmin(layout_->profileDirectory(), password, lastReadError_);
        password.fill('\0');
        if (!current())
            return;
        if (!admin_) {
            nextReadMs_ = startup_.elapsed() + timing_.pollMs;
            return;
        }
        if (startup_.elapsed() >= timing_.startupTimeoutMs) {
            readinessTimedOut();
            return;
        }

        if (!requestAdminRead())
            fail(QStringLiteral("无法开始验证内置 Sunshine 的管理接口。"));
    }

    bool requestAdminRead()
    {
        const auto id = ++readId_;
        const auto request = request_;
        const QPointer<LifecycleWorker> worker(this);
        return admin_->readConfig([worker, request, id](HostAdminClient::Result result) {
            if (worker) {
                QMetaObject::invokeMethod(worker.data(), [worker, request, id, result = std::move(result)] {
                    if (worker)
                        worker->readFinished(request, id, result);
                }, Qt::QueuedConnection);
            }
        });
    }

    void createSettingsSession()
    {
        settings_ = std::make_unique<SettingsSession>(QUuid::createUuid().toString(QUuid::WithoutBraces),
            *admin_, [this] { return current() && phase_ == Phase::Ready && backendReady(); });
    }

    void startCompanion(std::unique_ptr<HostCompanionServer> server)
    {
        const auto pin = admin_->identity().certificateSha256;
        QString error;
        if (pin.size() == 32 && server->start(error, QHostAddress::Any, 43827, pin))
            companion_ = std::move(server);
        else
            qWarning() << "Host companion unavailable:" << (error.isEmpty() ? QStringLiteral("missing host pin") : error);
    }

    void readFinished(quint64 request, quint64 id, const HostAdminClient::Result &result)
    {
        if (!current() || request != request_ || id != readId_)
            return;
        ++readId_;
        if (backend_ == Backend::WindowsService) {
            if (!backendReady()) {
                cancelRead();
                observeService(service_->status());
                return;
            }
            if (!result) {
                fail(QStringLiteral("当前无法验证锁屏服务的本机授权接口。"));
                return;
            }
            serviceAdminError_.clear();
            clipboardClient_ = dependencies_.makeClipboardClient ? dependencies_.makeClipboardClient()
                                                                : std::make_unique<WindowsClipboardPipeClient>();
            if (clipboardClient_)
                clipboardClient_->start();
            createSettingsSession();
            publish(Phase::Ready, serviceError_);
            return;
        }
        if (!host_->running()) {
            handleExit();
            return;
        }
        if (startup_.elapsed() >= timing_.startupTimeoutMs) {
            readinessTimedOut();
            return;
        }
        if (result) {
            createSettingsSession();
            startCompanion(std::make_unique<HostCompanionServer>(*layout_));
            publish(Phase::Ready);
            return;
        }

        cancelRead();
        if (!canRetry(result.error)) {
            fail(result.message.isEmpty() ? QStringLiteral("内置 Sunshine 未通过管理接口验证。") : result.message);
            return;
        }

        lastReadError_ = result.message;
        nextReadMs_ = startup_.elapsed() + timing_.pollMs;
    }

    enum class ServiceOperation { None, Start, Stop, RestartStop, RestartStart };

    void beginServiceOperation(ServiceOperation operation)
    {
        serviceOperation_ = operation;
        serviceCommandSent_ = false;
        serviceDeadline_.start();
    }

    void finishServiceOperation(QString error = {})
    {
        serviceOperation_ = ServiceOperation::None;
        serviceError_ = std::move(error);
    }

    void advanceService(const ServiceStatus &observed, bool ready)
    {
        if (serviceOperation_ == ServiceOperation::None)
            return;
        if (observed.phase == ServicePhase::Unavailable) {
            finishServiceOperation(observed.error);
            return;
        }

        const bool starting = serviceOperation_ == ServiceOperation::Start ||
            serviceOperation_ == ServiceOperation::RestartStart;
        if (starting && ready) {
            finishServiceOperation();
            return;
        }
        if (!starting && observed.phase == ServicePhase::Stopped) {
            if (serviceOperation_ == ServiceOperation::RestartStop)
                beginServiceOperation(ServiceOperation::RestartStart);
            else
                finishServiceOperation();
            return;
        }
        if (serviceDeadline_.hasExpired(timing_.startupTimeoutMs)) {
            finishServiceOperation(starting ? QStringLiteral("Aurora 锁屏服务未能在启动期限内就绪。")
                                           : QStringLiteral("等待 Aurora 锁屏服务停止超时。"));
            return;
        }
        if (starting && serviceCommandSent_ && observed.phase == ServicePhase::Stopped) {
            finishServiceOperation(observed.error.isEmpty() ? QStringLiteral("Aurora 锁屏服务启动后已停止。")
                                                            : observed.error);
            return;
        }
        if (serviceCommandSent_ || !current())
            return;

        const bool canStart = starting && observed.phase == ServicePhase::Stopped;
        const bool canStop = !starting && (observed.phase == ServicePhase::Running || observed.phase == ServicePhase::Paused);
        if (canStart || canStop) {
            QString error;
            serviceCommandSent_ = canStart ? service_->start(error) : service_->stop(error);
            if (!serviceCommandSent_)
                finishServiceOperation(error);
        }
    }

    void observeService(const ServiceStatus &observed)
    {
        if (!current())
            return;
        backend_ = Backend::WindowsService;
        serviceInstalled_ = observed.phase != ServicePhase::Absent;
        serviceStatusKnown_ = observed.phase != ServicePhase::Unavailable;
        serviceActive_ = serviceInstalled_ && serviceStatusKnown_ && observed.phase != ServicePhase::Stopped;
        using Companion = InstalledHostService::Companion;
        serviceCompanion_ = observed.phase == ServicePhase::Running ? observed.companion : Companion::Unknown;
        servicePayload_ = observed.payload;
        // The current worker signals the companion before publishing host readiness.
        if (observed.ready && serviceCompanion_ == Companion::Starting)
            serviceCompanion_ = Companion::Missing;
        if (!serviceInstalled_) {
            finishServiceOperation();
            cancelRead();
            serviceProcessId_ = 0;
            serviceAdminError_.clear();
            nextServiceAdminAttempt_ = 0;
            publish(Phase::Stopped);
            return;
        }
        const bool ready = observed.phase == ServicePhase::Running && observed.ready && observed.processId;
        if (!ready || serviceProcessId_ != observed.processId) {
            cancelRead();
            serviceProcessId_ = ready ? observed.processId : 0;
            serviceAdminError_.clear();
            nextServiceAdminAttempt_ = 0;
        }

        advanceService(observed, ready);
        switch (serviceOperation_) {
        case ServiceOperation::Start: publish(Phase::Starting); return;
        case ServiceOperation::Stop: publish(Phase::Stopping); return;
        case ServiceOperation::RestartStop:
        case ServiceOperation::RestartStart: publish(Phase::Restarting); return;
        case ServiceOperation::None: break;
        }

        if (ready) {
            if (!admin_ && serviceClock_.elapsed() >= nextServiceAdminAttempt_)
                beginServiceAdminRead();
            publish(Phase::Ready, serviceError_.isEmpty() ? serviceAdminError_ : serviceError_);
        } else if (observed.phase == ServicePhase::Starting && serviceError_.isEmpty()) {
            publish(Phase::Starting, observed.error);
        } else if (observed.phase == ServicePhase::Stopping && serviceError_.isEmpty()) {
            publish(Phase::Stopping, observed.error);
        } else {
            auto error = serviceError_.isEmpty() ? observed.error : serviceError_;
            if (error.isEmpty() && serviceActive_)
                error = QStringLiteral("Aurora 锁屏服务已启动，远控宿主尚未就绪。");
            publish(observed.phase == ServicePhase::Stopped && error.isEmpty() ? Phase::Stopped : Phase::Failed, error);
        }
    }

    void beginServiceAdminRead()
    {
        const auto directory = service_->controlDirectory();
        QString error;
        if (!directory.isEmpty()) {
            const QFileInfo token(QDir(directory).filePath(QStringLiteral("admin-token")));
            QFile file(token.filePath());
            if (token.isFile() && !token.isSymLink() && file.open(QIODevice::ReadOnly)) {
                auto password = file.read(65);
                if (password.size() == 64 && file.error() == QFileDevice::NoError)
                    admin_ = dependencies_.openAdmin(directory, password, error);
                password.fill('\0');
            }
        }
        if (admin_ && requestAdminRead())
            return;
        cancelRead();
        nextServiceAdminAttempt_ = serviceClock_.elapsed() + 1000;
        serviceAdminError_ = QStringLiteral("当前无法验证锁屏服务的本机授权接口。");
    }

    std::optional<HostLayout> layout_;
    LifecycleDependencies dependencies_;
    LifecycleTiming timing_;
    std::shared_ptr<std::atomic<quint64>> latest_;
    quint64 request_ = 0;
    quint64 readId_ = 0;
    Phase phase_ = Phase::Stopped;
    QTimer timer_{this};
    QElapsedTimer startup_;
    QElapsedTimer lastAutomaticRestart_;
    qint64 nextReadMs_ = 0;
    QString lastReadError_;
    std::unique_ptr<BundledHost> host_;
    std::unique_ptr<HostCompanionServer> companion_;
    std::unique_ptr<WindowsClipboardPipeClient> clipboardClient_;
    std::unique_ptr<ReadinessAdmin> admin_;
    std::unique_ptr<SettingsSession> settings_;
    std::unique_ptr<InstalledHostService> service_;
    Backend backend_ = Backend::Portable;
    bool serviceInstalled_ = false;
    InstalledHostService::Companion serviceCompanion_ = InstalledHostService::Companion::Unknown;
    InstalledHostService::Payload servicePayload_ = InstalledHostService::Payload::Unknown;
    bool serviceActive_ = false;
    bool serviceStatusKnown_ = false;
    quint32 serviceProcessId_ = 0;
    ServiceOperation serviceOperation_ = ServiceOperation::None;
    bool serviceCommandSent_ = false;
    QString serviceError_;
    QString serviceAdminError_;
    QElapsedTimer serviceDeadline_;
    QElapsedTimer serviceClock_;
    qint64 nextServiceAdminAttempt_ = 0;
};

LifecycleController::LifecycleController(std::optional<HostLayout> layout, bool restoreHosting, QObject *parent)
    : LifecycleController(std::move(layout), productionDependencies(), {}, parent, restoreHosting)
{
}

LifecycleController::LifecycleController(std::optional<HostLayout> layout, LifecycleDependencies dependencies,
                                         LifecycleTiming timing, QObject *parent, bool restoreHosting)
    : QObject(parent), latest_(std::make_shared<std::atomic<quint64>>(0))
{
    if (dependencies.makeService)
        state_.backend = Backend::Detecting;
    worker_ = new LifecycleWorker(std::move(layout), std::move(dependencies), timing, latest_);
    auto *workerThread = new QThread;
    workerThread->setObjectName(QStringLiteral("Aurora host lifecycle"));
    worker_->moveToThread(workerThread);
    qRegisterMetaType<SettingsReadResult>();
    qRegisterMetaType<SettingsSaveResult>();
    qRegisterMetaType<HostAdminClient::PendingResult>();
    qRegisterMetaType<HostAdminClient::ApprovalResult>();
    qRegisterMetaType<State>();
    connect(worker_, &LifecycleWorker::wallpaperPublished, this,
        [this](quint64 request, const QString &session, const QByteArray &jpeg) {
            if (request == state_.request && session == state_.settingsSession && state_.phase == Phase::Ready)
                emit wallpaperPublished(jpeg);
        }, Qt::QueuedConnection);
    connect(worker_, &LifecycleWorker::progressed, this, [this](const State &state) {
        if (state.request == state_.request)
            setState(state);
    }, Qt::QueuedConnection);
    connect(worker_, &LifecycleWorker::settingsReadFinished, this,
        [this](quint64 operation, const SettingsReadResult &result) {
            if (pendingAdmin_ && pendingAdmin_->operation == operation) {
                auto pending = std::move(pendingAdmin_);
                pending->read(result);
            }
        }, Qt::QueuedConnection);
    connect(worker_, &LifecycleWorker::settingsSaveFinished, this,
        [this](quint64 operation, const SettingsSaveResult &result) {
            if (pendingAdmin_ && pendingAdmin_->operation == operation) {
                auto pending = std::move(pendingAdmin_);
                pending->save(result);
            }
        }, Qt::QueuedConnection);
    connect(worker_, &LifecycleWorker::pendingPairingsFinished, this,
        [this](quint64 operation, const HostAdminClient::PendingResult &result) {
            if (pendingAdmin_ && pendingAdmin_->operation == operation) {
                auto pending = std::move(pendingAdmin_);
                pending->pending(result);
            }
        }, Qt::QueuedConnection);
    connect(worker_, &LifecycleWorker::pairingApprovalFinished, this,
        [this](quint64 operation, const HostAdminClient::ApprovalResult &result) {
            if (pendingAdmin_ && pendingAdmin_->operation == operation) {
                auto pending = std::move(pendingAdmin_);
                pending->approve(result);
            }
        }, Qt::QueuedConnection);
    connect(worker_, &LifecycleWorker::serviceRefreshed, this, &LifecycleController::serviceRefreshed,
            Qt::QueuedConnection);
    connect(workerThread, &QThread::finished, worker_, &QObject::deleteLater);
    connect(workerThread, &QThread::finished, workerThread, &QObject::deleteLater);
    connect(workerThread, &QThread::finished, this, &LifecycleController::shutdownFinished, Qt::QueuedConnection);
    connect(workerThread, &QThread::started, worker_, [thisWorker = worker_, restoreHosting] {
        thisWorker->initialize(restoreHosting);
    });
    workerThread->start();
}

LifecycleController::~LifecycleController()
{
    // The independent worker owns cleanup and will quit even after the controller goes away.
    if (!closing_)
        enqueue(Action::Shutdown, state_.request + 1);
}

bool LifecycleController::acceptsRequests() const
{
    return QThread::currentThread() == thread() && !closing_;
}

bool LifecycleController::start()
{
    if (!acceptsRequests() || state_.backend == Backend::Detecting ||
        (state_.backend == Backend::WindowsService && (!state_.serviceInstalled || !state_.serviceStatusKnown || state_.serviceActive)) ||
        (state_.phase != Phase::Stopped && state_.phase != Phase::Failed && state_.phase != Phase::Stopping))
        return false;
    submit(Action::Start, Phase::Starting);
    return true;
}

bool LifecycleController::restart()
{
    const bool recoverService = state_.backend == Backend::WindowsService && state_.serviceActive &&
        state_.phase == Phase::Failed;
    if (!acceptsRequests() || (state_.phase != Phase::Ready && !recoverService))
        return false;
    submit(Action::Restart, Phase::Restarting);
    return true;
}

bool LifecycleController::stop()
{
    if (!acceptsRequests() || state_.backend == Backend::Detecting ||
        (state_.backend == Backend::WindowsService && !state_.serviceActive) ||
        state_.phase == Phase::Stopped || state_.phase == Phase::Stopping)
        return false;
    submit(Action::Stop, Phase::Stopping);
    return true;
}

bool LifecycleController::shutdown()
{
    if (!acceptsRequests())
        return false;
    closing_ = true;
    submit(Action::Shutdown, Phase::Stopping);
    return true;
}

bool LifecycleController::refreshService()
{
    if (!acceptsRequests() || state_.backend != Backend::WindowsService)
        return false;
    auto *worker = worker_;
    return QMetaObject::invokeMethod(worker, [worker] { worker->refreshService(); }, Qt::QueuedConnection);
}

bool LifecycleController::readSettings(SettingsReadCompletion completion)
{
    if (!acceptsRequests() || state_.settingsSession.isEmpty() || state_.phase != Phase::Ready ||
        pendingAdmin_ || !completion)
        return false;

    const auto operation = ++nextAdminOperation_;
    const auto session = state_.settingsSession;
    pendingAdmin_ = std::make_unique<PendingAdmin>(
        PendingAdmin{operation, session, std::nullopt, std::move(completion), {}, {}, {}});
    auto *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, request = state_.request, operation, session] {
        worker->readSettings(request, operation, session);
    }, Qt::QueuedConnection);
    return true;
}

bool LifecycleController::saveSettings(SettingsEdit edit, SettingsSaveCompletion completion)
{
    if (!acceptsRequests() || state_.settingsSession.isEmpty() || state_.phase != Phase::Ready ||
        pendingAdmin_ || !completion)
        return false;

    const auto operation = ++nextAdminOperation_;
    pendingAdmin_ = std::make_unique<PendingAdmin>(
        PendingAdmin{operation, edit.version.session, edit, {}, std::move(completion), {}, {}});
    auto *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, request = state_.request, operation, edit = std::move(edit)] {
        worker->saveSettings(request, operation, edit);
    }, Qt::QueuedConnection);
    return true;
}

void LifecycleController::publishWallpaper(const QByteArray &jpeg)
{
    if (!acceptsRequests() || state_.backend != Backend::WindowsService ||
        state_.phase != Phase::Ready || state_.settingsSession.isEmpty())
        return;

    auto *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, request = state_.request, session = state_.settingsSession, jpeg] {
        worker->publishWallpaper(request, session, jpeg);
    }, Qt::QueuedConnection);
}

bool LifecycleController::readPendingPairings(const QString &session, HostAdminClient::PendingCompletion completion)
{
    if (!acceptsRequests() || state_.phase != Phase::Ready || pendingAdmin_ || !completion)
        return false;

    const auto operation = ++nextAdminOperation_;
    pendingAdmin_ = std::make_unique<PendingAdmin>();
    pendingAdmin_->operation = operation;
    pendingAdmin_->pending = std::move(completion);
    auto *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, request = state_.request, operation, session] {
        worker->readPendingPairings(request, operation, session);
    }, Qt::QueuedConnection);
    return true;
}

bool LifecycleController::approvePairing(const QString &session, SupervisorPairingApproval approval,
                                         HostAdminClient::ApprovalCompletion completion,
                                         HostAdminClient::ApprovalStillCurrent stillCurrent)
{
    if (!acceptsRequests() || state_.phase != Phase::Ready || pendingAdmin_ || !completion ||
        (state_.backend == Backend::WindowsService && !approval.isClientGrantOperation()))
        return false;

    if (state_.backend == Backend::WindowsService && state_.settingsSession.isEmpty())
        return false;

    const auto operation = ++nextAdminOperation_;
    pendingAdmin_ = std::make_unique<PendingAdmin>();
    pendingAdmin_->operation = operation;
    pendingAdmin_->approve = std::move(completion);
    auto *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, request = state_.request, operation, session,
                                      approval = std::move(approval), stillCurrent = std::move(stillCurrent)]() mutable {
        worker->approvePairing(request, operation, session, std::move(approval), std::move(stillCurrent));
    }, Qt::QueuedConnection);
    return true;
}

void LifecycleController::submit(Action action, Phase phase)
{
    const auto request = state_.request + 1;
    enqueue(action, request);
    auto pending = state_;
    pending.request = request;
    pending.phase = phase;
    pending.error.clear();
    pending.settingsSession.clear();
    pending.adminIdentity = {};
    setState(std::move(pending));
}

void LifecycleController::enqueue(Action action, quint64 request)
{
    latest_->store(request);
    auto *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, action, request] {
        worker->handle(action, request);
    }, Qt::QueuedConnection);
}

void LifecycleController::setState(State state)
{
    if (state_.request == state.request && state_.phase == state.phase &&
        state_.error == state.error && state_.cleanupPending == state.cleanupPending &&
        state_.settingsSession == state.settingsSession && state_.adminIdentity.port == state.adminIdentity.port &&
        state_.adminIdentity.certificateSha256 == state.adminIdentity.certificateSha256 &&
        state_.backend == state.backend && state_.serviceActive == state.serviceActive &&
        state_.serviceStatusKnown == state.serviceStatusKnown && state_.serviceInstalled == state.serviceInstalled &&
        state_.serviceCompanion == state.serviceCompanion && state_.servicePayload == state.servicePayload &&
        state_.portableProcessId == state.portableProcessId)
        return;

    if (pendingAdmin_ && state.settingsSession != state_.settingsSession) {
        auto cancelled = std::shared_ptr<PendingAdmin>(std::move(pendingAdmin_));
        QMetaObject::invokeMethod(this, [cancelled] { cancelled->cancel(); }, Qt::QueuedConnection);
    }
    state_ = std::move(state);
    emit stateChanged();
}

} // namespace Aurora::Host

#include "LifecycleController.moc"
