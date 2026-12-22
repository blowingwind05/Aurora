// SPDX-License-Identifier: GPL-3.0-only
#include "LifecycleController.h"
#include "ClientProof.h"
#include "LoopbackFixture.h"
#ifdef Q_OS_WIN
#include "HostServiceProvisioner.h"
#include "WindowsClipboardPipeClient.h"
#include <QLocalServer>
#include <QLocalSocket>
#include <QUuid>
#endif

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkProxy>
#include <QSemaphore>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QUdpSocket>

#include <cstdlib>
#include <utility>
#include <vector>

namespace Aurora::Host {

struct HostAdminClientFixture
{
    static auto open(const QString &profile, const QByteArray &password, quint16 port, QString &error)
    {
        return HostAdminClient::openAtPort(profile, password, port, error);
    }
};

} // namespace Aurora::Host

namespace {

using namespace Aurora::Host;
using Phase = LifecycleController::Phase;
using Error = HostAdminClient::Error;
using PortStatus = PortCheck::Status;

void require(bool condition, const QString &message)
{
    if (!condition) {
        QTextStream(stderr) << message << '\n';
        std::exit(1);
    }
}

void spin(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

template <typename Predicate>
void await(Predicate condition, const QString &failure, int timeoutMs = 2000)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeoutMs)
        spin(3);
    require(condition(), failure);
}

void awaitPhase(const LifecycleController &controller, Phase phase)
{
    await([&] { return controller.state().phase == phase; },
        QStringLiteral("Expected lifecycle phase %1.").arg(int(phase)));
}

void shutdown(LifecycleController &controller)
{
    QObject guard;
    bool finished = false;
    QObject::connect(&controller, &LifecycleController::shutdownFinished, &guard, [&] { finished = true; });
    require(controller.shutdown(), QStringLiteral("Shutdown was not accepted."));
    require(!controller.start(), QStringLiteral("A closing controller accepted a start."));
    await([&] { return finished; }, QStringLiteral("The lifecycle worker did not shut down."));
}

HostLayout layoutFor(const QDir &fixture, const QString &name)
{
    const QDir test(fixture.filePath(name));
    const auto layout = HostLayout::forDirectories(HostPlatform::Windows, test.filePath(QStringLiteral("app")),
                                                   test.filePath(QStringLiteral("data")));
    require(layout.has_value(), QStringLiteral("Could not make fixture layout."));
    const QDir payload(layout->payloadDirectory());
    const QStringList paths{layout->executable(), payload.filePath(QStringLiteral("zlib1.dll")),
                            payload.filePath(QStringLiteral("assets/apps.json")),
                            payload.filePath(QStringLiteral("assets/box.png"))};
    for (const auto &path : paths) {
        require(QDir().mkpath(QFileInfo(path).absolutePath()), QStringLiteral("Could not create fixture directory."));
        QFile file(path);
        require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write("Offline fixture.\n") == 17,
                QStringLiteral("Could not seed fixture payload."));
    }
    return *layout;
}

struct Replay
{
    QThread *gui = QThread::currentThread();
    std::atomic<int> portChecks{0};
    std::atomic<int> launches{0};
    std::atomic<int> stops{0};
    std::atomic<int> destroyed{0};
    std::atomic<int> adminOpens{0};
    std::atomic<int> reads{0};
    std::atomic<int> repliesDelivered{0};
    std::atomic<int> adminDestroyed{0};
    std::atomic<int> exitLaunch{0};
    std::atomic<int> exitStatus{0};
    std::atomic<bool> portBusy{false};
    std::atomic<bool> blockStart{false};
    std::atomic<bool> blockStop{false};
    std::atomic<bool> refuseStop{false};
    std::atomic<bool> touchedGui{false};
    QSemaphore launchGate;
    QSemaphore stopGate;
    QMutex frameMutex;
    QByteArray frame;

    void onWorker()
    {
        if (QThread::currentThread() == gui)
            touchedGui = true;
    }
};

class FakeProcess final : public HostProcess
{
public:
    explicit FakeProcess(std::shared_ptr<Replay> replay) : replay_(std::move(replay)) { replay_->onWorker(); }
    ~FakeProcess() override
    {
        replay_->onWorker();
        ++replay_->destroyed;
    }

    bool start(const HostLaunch &, QString &) override
    {
        replay_->onWorker();
        launch_ = ++replay_->launches;
        alive_ = true;
        if (replay_->blockStart.exchange(false))
            require(replay_->launchGate.tryAcquire(1, 3000), QStringLiteral("Start gate timed out."));
        return true;
    }

    bool writePasswordFrame(const QByteArray &frame, QString &) override
    {
        replay_->onWorker();
        QMutexLocker locker(&replay_->frameMutex);
        replay_->frame = frame;
        return true;
    }

    void closeInput() override { replay_->onWorker(); }
    bool signalStopEvent() override
    {
        replay_->onWorker();
        ++replay_->stops;
        if (replay_->blockStop.exchange(false))
            require(replay_->stopGate.tryAcquire(1, 3000), QStringLiteral("Stop gate timed out."));
        return true;
    }

    bool running() override
    {
        replay_->onWorker();
        if (alive_ && replay_->exitLaunch == launch_) {
            alive_ = false;
            status_ = replay_->exitStatus.load();
        }
        return alive_;
    }

    void waitForExit(int) override
    {
        replay_->onWorker();
        if (!replay_->refuseStop)
            alive_ = false;
    }

    void forceStop() override { replay_->onWorker(); }
    std::optional<int> exitCode() const override { return status_; }

private:
    std::shared_ptr<Replay> replay_;
    std::optional<int> status_;
    int launch_ = 0;
    bool alive_ = false;
};

struct FakeReply
{
    int delayMs = 0;
    Error error = Error::None;
};

class FakeAdmin final : public ReadinessAdmin
{
public:
    FakeAdmin(std::shared_ptr<Replay> replay, FakeReply reply) : replay_(std::move(replay)), reply_(reply) {}
    ~FakeAdmin() override
    {
        replay_->onWorker();
        ++replay_->adminDestroyed;
    }

    bool readConfig(HostAdminClient::Completion completion) override
    {
        replay_->onWorker();
        ++replay_->reads;
        // The queued callback can outlive this fake. This exercises stale-result filtering.
        QTimer::singleShot(reply_.delayMs, [replay = replay_, completion = std::move(completion), reply = reply_]() mutable {
            ++replay->repliesDelivered;
            completion({reply.error, reply.error == Error::Unauthorized ? 401 : 0,
                        reply.error == Error::None ? QString{} : QStringLiteral("Fixture admin failure."), {}});
        });
        return true;
    }

private:
    std::shared_ptr<Replay> replay_;
    FakeReply reply_;
};

LifecycleDependencies fakeDependencies(const std::shared_ptr<Replay> &replay, std::vector<FakeReply> replies = {{}})
{
    return {
        [replay] { return std::make_unique<FakeProcess>(replay); },
        [replay](HostPlatform, const PortFamily &) {
            replay->onWorker();
            ++replay->portChecks;
            if (replay->portBusy)
                return PortCheck{PortStatus::Occupied, PortProtocol::Tcp, 48990};
            return PortCheck{};
        },
        [replay, replies = std::move(replies)](const QString &, const QByteArray &frame, QString &) {
            replay->onWorker();
            require(frame.size() == 64, QStringLiteral("Readiness did not receive the launch frame."));
            const auto index = size_t(replay->adminOpens++);
            return std::make_unique<FakeAdmin>(replay, replies.at(qMin(index, replies.size() - 1)));
        }
    };
}

void testPortOwnership()
{
    const auto ports = bundledPorts();
    require(ports.tcp == QList<quint16>{48984, 48989, 48990, 49010} &&
            ports.udp == QList<quint16>{48998, 48999, 49000, 49002},
            QStringLiteral("Legacy bundled port family differs."));

    QTcpServer tcp;
    tcp.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    QUdpSocket udp;
    udp.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    require(tcp.listen(QHostAddress::LocalHost, 0) &&
            udp.bind(QHostAddress(QHostAddress::LocalHost), 0, QUdpSocket::DontShareAddress),
            QStringLiteral("Cannot bind ephemeral loopback fixtures."));

#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    const auto pid = QCoreApplication::applicationPid();
    const auto mediaPort = udp.localPort();
    require(inspectStreamSockets(pid, {mediaPort}).status == PortStatus::Occupied,
            QStringLiteral("Live host UDP socket missed."));
#ifdef Q_OS_WIN
    require(inspectStreamSockets(0, {mediaPort}).status == PortStatus::Occupied &&
            inspectStreamSockets(pid + 1, {mediaPort}).status == PortStatus::Available,
            QStringLiteral("Service or portable socket ownership differs."));
#endif
#endif
    const auto checkOccupied = [&](HostPlatform platform) {
        const auto tcpResult = checkPorts(platform, {{tcp.serverPort()}, {}});
        const auto udpResult = checkPorts(platform, {{}, {udp.localPort()}});
        require(tcpResult.status == PortStatus::Occupied && tcpResult.protocol == PortProtocol::Tcp &&
                tcpResult.port == tcp.serverPort() && udpResult.status == PortStatus::Occupied &&
                udpResult.protocol == PortProtocol::Udp && udpResult.port == udp.localPort(),
                QStringLiteral("Port preflight missed an ephemeral listener on platform %1. TCP %2, UDP %3.")
                    .arg(int(platform)).arg(int(tcpResult.status)).arg(int(udpResult.status)));
    };
#if defined(Q_OS_WIN)
    checkOccupied(HostPlatform::Windows);
    QTcpSocket outbound;
    outbound.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    outbound.connectToHost(QHostAddress::LocalHost, tcp.serverPort());
    require(outbound.waitForConnected(1000), QStringLiteral("Cannot connect to ephemeral listener."));
    require(checkPorts(HostPlatform::Windows, {{outbound.localPort()}, {}}).status == PortStatus::Available,
            QStringLiteral("An outgoing TCP connection was classified as a listener."));
    QTcpServer tcp6;
    tcp6.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    if (tcp6.listen(QHostAddress::LocalHostIPv6, 0))
        require(checkPorts(HostPlatform::Windows, {{tcp6.serverPort()}, {}}).status == PortStatus::Occupied,
                QStringLiteral("IPv6 TCP listener was missed."));
    QUdpSocket udp6;
    udp6.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    if (udp6.bind(QHostAddress(QHostAddress::LocalHostIPv6), 0, QUdpSocket::DontShareAddress))
        require(inspectStreamSockets(0, {udp6.localPort()}).status == PortStatus::Occupied &&
                checkPorts(HostPlatform::Windows, {{}, {udp6.localPort()}}).status == PortStatus::Occupied,
                QStringLiteral("IPv6 UDP binding was missed."));
#else
    checkOccupied(HostPlatform::MacOS);
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    udp.close();
    require(inspectStreamSockets(pid, {mediaPort}).status == PortStatus::Available,
            QStringLiteral("Released media socket still blocks updates."));
#endif
}

void testRetryAndRestart(const QDir &fixtures)
{
    const auto replay = std::make_shared<Replay>();
    replay->portBusy = true;
    LifecycleController controller(layoutFor(fixtures, QStringLiteral("Retry and restart")),
        fakeDependencies(replay, {{0, Error::Network}, {0, Error::Unauthorized}, {0, Error::None}}),
        {800, 5, 30000});

    require(controller.start(), QStringLiteral("Port conflict start was not submitted."));
    awaitPhase(controller, Phase::Failed);
    require(replay->launches == 0 && replay->reads == 0 && controller.state().error.contains(QStringLiteral("48990")),
            QStringLiteral("Conflict must fail before launch."));

    replay->portBusy = false;
    require(controller.start(), QStringLiteral("Explicit retry was not accepted."));
    awaitPhase(controller, Phase::Failed);
    require(replay->reads == 2 && replay->stops == 1,
            QStringLiteral("Expected two admin reads and one stop, got %1 and %2 (%3).")
                .arg(replay->reads.load()).arg(replay->stops.load()).arg(controller.state().error));

    require(controller.start(), QStringLiteral("Retry after auth failure was not accepted."));
    awaitPhase(controller, Phase::Ready);
    require(!controller.start(), QStringLiteral("Start on a ready launch scheduled extra work."));
    require(controller.restart() && !controller.restart(), QStringLiteral("Explicit restart was not coalesced."));
    awaitPhase(controller, Phase::Ready);
    require(replay->launches == 3 && replay->stops == 2, QStringLiteral("Manual restart did not reap before relaunch."));

    const auto request = controller.state().request;
    replay->exitStatus = BundledHost::restartRequestedExitCode;
    replay->exitLaunch = 3;
    await([&] { return replay->launches == 4 && controller.state().phase == Phase::Ready; },
        QStringLiteral("A ready companion's restart request was not honored."));
    require(controller.state().request == request, QStringLiteral("Automatic restart lost the user request."));
    replay->exitLaunch = 4;
    awaitPhase(controller, Phase::Failed);
    require(replay->launches == 4, QStringLiteral("Repeated exit 42 triggered a restart loop."));

    shutdown(controller);
    require(!replay->touchedGui, QStringLiteral("A backend ran on the GUI thread."));
}

void testCancellation(const QDir &fixtures)
{
    const auto replay = std::make_shared<Replay>();
    LifecycleController controller(layoutFor(fixtures, QStringLiteral("Cancellation")),
        fakeDependencies(replay, {{180, Error::None}, {700, Error::None}}), {1600, 5, 30000});

    replay->blockStart = true;
    require(controller.start(), QStringLiteral("Blocking launch was not queued."));
    await([&] { return replay->launches == 1; }, QStringLiteral("The launch worker did not start."));
    // The GUI remains active while the launch backend is blocked.
    require(controller.stop(), QStringLiteral("Stop did not cancel the blocked startup."));
    replay->launchGate.release();
    awaitPhase(controller, Phase::Stopped);
    require(replay->reads == 0 && replay->stops == 1, QStringLiteral("Cancelled launch reached readiness or leaked a host."));

    require(controller.start(), QStringLiteral("Start after cancellation was refused."));
    await([&] { return replay->reads == 1; }, QStringLiteral("Old readiness read never started."));
    require(controller.stop(), QStringLiteral("Stop during readiness was not accepted."));
    awaitPhase(controller, Phase::Stopped);
    require(replay->adminDestroyed == 1, QStringLiteral("The in-flight admin client was retained."));
    require(controller.start(), QStringLiteral("Replacement start was not accepted."));
    await([&] { return replay->reads == 2; }, QStringLiteral("New readiness read never started."));
    await([&] { return replay->repliesDelivered == 1; }, QStringLiteral("The cancelled read did not replay."));
    spin(20);
    require(controller.state().phase == Phase::Starting, QStringLiteral("Old success revived a new request."));
    awaitPhase(controller, Phase::Ready);
    shutdown(controller);
    require(!replay->touchedGui, QStringLiteral("A blocked launch or cleanup ran on the GUI thread."));
}

void testReadinessDeadline(const QDir &fixtures)
{
    const auto replay = std::make_shared<Replay>();
    LifecycleController controller(layoutFor(fixtures, QStringLiteral("Readiness timeout")),
        fakeDependencies(replay, {{500, Error::None}}), {90, 5, 30000});
    require(controller.start(), QStringLiteral("Timeout fixture did not start."));
    awaitPhase(controller, Phase::Failed);
    require(replay->reads == 1 && replay->adminDestroyed == 1 && replay->stops == 1 && !controller.state().cleanupPending,
            QStringLiteral("Readiness deadline did not cancel the pending check and clean up."));
    shutdown(controller);
}

void testCleanupAndDestruction(const QDir &fixtures)
{
    const auto replay = std::make_shared<Replay>();
    auto controller = std::make_unique<LifecycleController>(layoutFor(fixtures, QStringLiteral("Cleanup")),
        fakeDependencies(replay), LifecycleTiming{800, 5, 30000});
    require(controller->start(), QStringLiteral("Start for cleanup fixture failed."));
    awaitPhase(*controller, Phase::Ready);
    replay->refuseStop = true;
    require(controller->stop(), QStringLiteral("Stop for cleanup fixture failed."));
    awaitPhase(*controller, Phase::Failed);
    require(controller->state().cleanupPending, QStringLiteral("An unreaped host was reported cleaned up."));
    require(controller->start(), QStringLiteral("Retry after stop failure was not queued."));
    awaitPhase(*controller, Phase::Failed);
    require(controller->state().cleanupPending && replay->launches == 1,
            QStringLiteral("A failed cleanup did not fence relaunch."));

    replay->refuseStop = false;
    require(controller->start(), QStringLiteral("Retry after recovery was not queued."));
    awaitPhase(*controller, Phase::Ready);
    require(replay->launches == 2 && !controller->state().cleanupPending,
            QStringLiteral("Recovered host did not come up safely."));

    replay->blockStop = true;
    const auto destroyed = replay->destroyed.load();
    const auto stops = replay->stops.load();
    QElapsedTimer timer;
    timer.start();
    controller.reset();
    require(timer.elapsed() < 500, QStringLiteral("Controller destruction waited on the GUI thread."));
    await([&] { return replay->stops > stops; }, QStringLiteral("Controller destruction did not request cleanup."));
    replay->stopGate.release();
    await([&] { return replay->destroyed > destroyed; }, QStringLiteral("Destroyed controller left a worker-owned process."));
}

class RealAdmin final : public ReadinessAdmin
{
public:
    explicit RealAdmin(std::unique_ptr<HostAdminClient> admin) : admin_(std::move(admin)) {}
    AdminIdentity identity() const override { return admin_->identity(); }
    bool readConfig(HostAdminClient::Completion done) override { return admin_->readConfig(std::move(done)); }
    bool saveConfig(HostAdminClient::PreparePayload prepare, HostAdminClient::VerifyReadback verify,
                    HostAdminClient::Completion done) override
    {
        return admin_->saveConfig(std::move(prepare), std::move(verify), std::move(done));
    }
    bool readPendingPairings(HostAdminClient::PendingCompletion done) override
    {
        return admin_->readPendingPairings(std::move(done));
    }
    bool approvePairing(SupervisorPairingApproval approval, HostAdminClient::ApprovalCompletion done,
                        HostAdminClient::ApprovalStillCurrent stillCurrent) override
    {
        return admin_->approvePairing(std::move(approval), std::move(done), std::move(stillCurrent));
    }
private:
    std::unique_ptr<HostAdminClient> admin_;
};

using ServicePhase = InstalledHostService::Phase;

struct ServiceReplay {
    std::atomic<ServicePhase> phase{ServicePhase::Stopped};
    std::atomic<quint32> pid{10};
    std::atomic<bool> signaled{false};
    std::atomic<InstalledHostService::Companion> companion{InstalledHostService::Companion::Ready};
    std::atomic<InstalledHostService::Payload> payload{InstalledHostService::Payload::Unknown};
    std::atomic<int> starts{0};
    std::atomic<int> stops{0};
    QString controlDirectory;
};

class FixtureService final : public InstalledHostService
{
public:
    explicit FixtureService(std::shared_ptr<ServiceReplay> replay) : replay_(std::move(replay)) {}

    Status status() override
    {
        const auto phase = replay_->phase.load();
        return {phase, replay_->pid.load(), replay_->signaled.load(),
                phase == Phase::Unavailable ? QStringLiteral("Fixture SCM access denied.") : QString{},
                replay_->companion.load(), replay_->payload.load()};
    }

    bool start(QString &) override
    {
        require(replay_->phase == Phase::Stopped, QStringLiteral("Service start overlapped a live service."));
        replay_->phase = Phase::Starting;
        ++replay_->starts;
        return true;
    }

    bool stop(QString &) override
    {
        require(replay_->phase == Phase::Running, QStringLiteral("Stop targeted a non-running service."));
        replay_->phase = Phase::Stopping;
        ++replay_->stops;
        return true;
    }

    QString controlDirectory() const override { return replay_->controlDirectory; }

private:
    std::shared_ptr<ServiceReplay> replay_;
};

SettingsReadResult readSettings(LifecycleController &controller);
SettingsSaveResult saveSettings(LifecycleController &controller, SettingsVersion version, int id, QJsonObject changes);

void testInstalledService(const QDir &fixtures, const QDir &identities)
{
    const auto cert = identities.filePath(QStringLiteral("pinned-cert.pem"));
    LoopbackFixture server(cert, identities.filePath(QStringLiteral("pinned-key.pem")));
    require(server.isListening(), QStringLiteral("Service admin fixture could not listen."));

    const auto service = std::make_shared<ServiceReplay>();
    const auto replay = std::make_shared<Replay>();
    service->controlDirectory = fixtures.filePath(QStringLiteral("service-control"));
    const QDir control(service->controlDirectory);
    require(QDir().mkpath(control.filePath(QStringLiteral("credentials"))) &&
            QFile::copy(cert, control.filePath(QStringLiteral("credentials/cacert.pem"))),
            QStringLiteral("Could not stage the service control certificate."));
    const auto tokenPath = control.filePath(QStringLiteral("admin-token"));
    const auto writeToken = [&tokenPath](const QByteArray &token) {
        QFile file(tokenPath);
        require(file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(token) == token.size(),
                QStringLiteral("Could not stage the synthetic admin token."));
    };
    const QByteArray firstToken(64, 'a'), nextToken(64, 'b');
    writeToken(firstToken);

    auto deps = fakeDependencies(replay);
    deps.makeService = [service] { return std::make_unique<FixtureService>(service); };
#ifdef Q_OS_WIN
    QLocalServer clipboardPipe;
    const auto pipeName = QStringLiteral("AuroraClipboardTest-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    require(clipboardPipe.listen(pipeName), QStringLiteral("Could not listen for the service clipboard client."));
    deps.makeClipboardClient = [pipeName] {
        return std::make_unique<WindowsClipboardPipeClient>(pipeName, CompanionPlatform{}, true);
    };
#endif
    deps.openAdmin = [replay, port = server.serverPort()](const QString &profile, const QByteArray &token,
                                                         QString &error) -> std::unique_ptr<ReadinessAdmin> {
        ++replay->adminOpens;
        auto admin = HostAdminClientFixture::open(profile, token, port, error);
        if (!admin)
            return {};
        return std::make_unique<RealAdmin>(std::move(admin));
    };
    LifecycleController controller(layoutFor(fixtures, QStringLiteral("Service preferred")), std::move(deps),
                                    {2000, 10, 30000}, nullptr, true);
    using Backend = LifecycleController::Backend;
    await([&] { return controller.state().backend == Backend::WindowsService; }, QStringLiteral("SCM service was not selected."));
    await([&] { return service->starts == 1; }, QStringLiteral("The saved host setting was not restored through SCM."));
    require(controller.state().phase == Phase::Starting && replay->portChecks == 0,
            QStringLiteral("Restoring hosting started the wrong backend."));

    service->signaled = true;
    spin(40);
    require(controller.state().phase == Phase::Starting && replay->adminOpens == 0,
            QStringLiteral("Ready event without running SCM admitted the host."));
    service->signaled = false;
    service->phase = ServicePhase::Running;
    spin(40);
    require(controller.state().phase == Phase::Starting && replay->adminOpens == 0,
            QStringLiteral("Running SCM without the Ready event admitted the host."));

    service->signaled = true;
    await([&] { return !controller.state().settingsSession.isEmpty(); },
          QStringLiteral("Ready service did not create a pinned admin session."));
#ifdef Q_OS_WIN
    await([&] { return clipboardPipe.hasPendingConnections(); }, QStringLiteral("Ready service did not connect clipboard."));
    std::unique_ptr<QLocalSocket> firstClipboard(clipboardPipe.nextPendingConnection());
#endif
    const auto session = controller.state().settingsSession;
    service->companion = InstalledHostService::Companion::Missing;
    await([&] { return controller.state().serviceUpgradeNeeded(); }, QStringLiteral("Legacy service did not offer an upgrade."));
    require(controller.state().settingsSession == session, QStringLiteral("Missing companion disrupted hosting."));
    service->companion = InstalledHostService::Companion::Unknown;
    await([&] { return controller.state().serviceCompanion == InstalledHostService::Companion::Unknown; },
          QStringLiteral("Unreadable companion state was treated as an outdated service."));
    service->companion = InstalledHostService::Companion::Ready;
    await([&] { return controller.state().serviceCompanion == InstalledHostService::Companion::Ready; },
          QStringLiteral("Companion readiness was not confirmed."));
    service->payload = InstalledHostService::Payload::Different;
    await([&] { return controller.state().serviceUpgradeNeeded(); },
          QStringLiteral("A stale host with a working companion did not offer an upgrade."));
    require(controller.state().settingsSession == session, QStringLiteral("An upgrade notice interrupted hosting."));
    service->payload = InstalledHostService::Payload::Current;
    await([&] { return !controller.state().serviceUpgradeNeeded(); },
          QStringLiteral("The upgrade notice stayed after the installed host matched the bundle."));
    require(controller.state().phase == Phase::Ready && controller.state().adminIdentity.port == server.serverPort() &&
            controller.state().adminIdentity.certificateSha256.size() == 32 &&
            server.authorization == "Basic " + (QByteArray("aurora-local:") + firstToken).toBase64(),
            QStringLiteral("Service used the wrong TLS identity or launch token."));

    std::optional<HostAdminClient::PendingResult> pending;
    require(controller.readPendingPairings(session, [&](auto result) { pending = std::move(result); }),
            QStringLiteral("Tailnet pairing preflight was not available."));
    await([&] { return pending.has_value(); }, QStringLiteral("Tailnet pairing preflight did not finish."));
    require(*pending && pending->supportsClientGrant && pending->pairings.isEmpty() &&
            !controller.approvePairing(session, SupervisorPairingApproval::authorized(
                QStringLiteral("id"), QStringLiteral("1234"), QStringLiteral("peer")), [](auto) {}),
            QStringLiteral("Service exposed a legacy PIN operation."));
    const auto approve = [&](SupervisorPairingApproval operation) {
        std::optional<HostAdminClient::ApprovalResult> result;
        require(controller.approvePairing(session, std::move(operation), [&](auto value) { result = std::move(value); }),
                QStringLiteral("Protected grant operation was not available."));
        await([&] { return result.has_value(); }, QStringLiteral("Protected grant operation did not finish."));
        require(bool(*result), QStringLiteral("Protected grant operation failed."));
    };
    approve(SupervisorPairingApproval::clientGrant(QStringLiteral("peer"),
        QByteArray(Aurora::ClientProof::ChallengeSize, 'c'), QByteArray("fixture-cert"), QByteArray("fixture-signature")));
    approve(SupervisorPairingApproval::expireClientGrants());
    require(server.requestLines == QList<QByteArray>{"GET /api/config HTTP/1.1", "POST /api/aurora/client-grant HTTP/1.1",
                "POST /api/aurora/client-grant/expire HTTP/1.1"},
            QStringLiteral("Service issued an unexpected management API request."));

    bool refreshed = false;
    QObject::connect(&controller, &LifecycleController::serviceRefreshed, &controller, [&] { refreshed = true; });
    require(controller.refreshService(), QStringLiteral("Service refresh did not queue."));
    await([&] { return refreshed; }, QStringLiteral("Service refresh did not finish."));
    require(controller.state().settingsSession == session && service->starts == 1 && server.receivedRequests == 3,
            QStringLiteral("Service refresh altered the active authorization or started a host."));

    const auto settings = readSettings(controller);
    require(settings.status == SettingsStatus::Complete && settings.snapshot &&
            settings.snapshot->version.session == session, QStringLiteral("Service settings read lost its session."));
    const auto key = QStringLiteral("sunshine_name");
    const auto name = QStringLiteral("Updated service host");
    const auto saved = saveSettings(controller, settings.snapshot->version, 7, {{key, name}});
    require(saved.status == SettingsStatus::Complete && saved.saved.contains(key) && saved.snapshot &&
            saved.snapshot->config.value(QStringLiteral("values")).toObject().value(key).toString() == name &&
            server.writes.size() == 1 && server.config.value(key).toString() == name &&
            server.authorization == "Basic " + (QByteArray("aurora-local:") + firstToken).toBase64(),
            QStringLiteral("Could not save and verify authenticated service settings."));

    ++service->pid;
    await([&] {
        return !controller.state().settingsSession.isEmpty() && controller.state().settingsSession != session;
    }, QStringLiteral("A live SCM PID replacement retained the previous admin session."));
#ifdef Q_OS_WIN
    await([&] { return firstClipboard->state() == QLocalSocket::UnconnectedState && clipboardPipe.hasPendingConnections(); },
          QStringLiteral("A live SCM PID replacement retained the previous clipboard client."));
    std::unique_ptr<QLocalSocket> secondClipboard(clipboardPipe.nextPendingConnection());
#endif

    require(controller.restart(), QStringLiteral("Service restart was not accepted."));
    await([&] { return service->stops == 1; }, QStringLiteral("Restart did not stop the service."));
#ifdef Q_OS_WIN
    await([&] { return secondClipboard->state() == QLocalSocket::UnconnectedState; },
          QStringLiteral("Restart did not stop the clipboard client."));
#endif
    spin(45);
    require(service->starts == 1 && controller.state().phase == Phase::Restarting,
            QStringLiteral("Restart did not wait for SCM to confirm stop."));
    service->phase = ServicePhase::Stopped;
    await([&] { return service->starts == 2; }, QStringLiteral("Restart did not start after a confirmed stop."));
    service->signaled = false;
    writeToken(nextToken);
    ++service->pid;
    service->phase = ServicePhase::Running;
    spin(35);
    require(controller.state().settingsSession.isEmpty(), QStringLiteral("The previous launch retained its admin session."));
    service->signaled = true;
    await([&] { return !controller.state().settingsSession.isEmpty(); }, QStringLiteral("Restarted host was not authenticated."));
    require(controller.state().settingsSession != session &&
            server.authorization == "Basic " + (QByteArray("aurora-local:") + nextToken).toBase64(),
            QStringLiteral("Restart reused the old launch identity or token."));

    service->signaled = false;
    awaitPhase(controller, Phase::Failed);
    require(controller.state().serviceActive && controller.state().settingsSession.isEmpty(),
            QStringLiteral("Loss of Ready did not remove the published authorization."));
    service->signaled = true;
    awaitPhase(controller, Phase::Ready);
    require(controller.stop(), QStringLiteral("Explicit service stop was not accepted."));
    await([&] { return service->stops == 2; }, QStringLiteral("Explicit service stop did not reach SCM."));
    service->phase = ServicePhase::Stopped;
    awaitPhase(controller, Phase::Stopped);
    service->phase = ServicePhase::Running;
    awaitPhase(controller, Phase::Ready);
    shutdown(controller);
    require(service->stops == 2 && service->starts == 2 && replay->portChecks == 0 && replay->launches == 0,
            QStringLiteral("Closing the GUI controlled SCM or fell back to the bundled process."));
}

void testServiceDetection(const QDir &fixtures)
{
    using Backend = LifecycleController::Backend;
    const auto replay = std::make_shared<Replay>();
    const auto service = std::make_shared<ServiceReplay>();
    service->phase = ServicePhase::Absent;
    auto deps = fakeDependencies(replay);
    deps.makeService = [service] { return std::make_unique<FixtureService>(service); };
    LifecycleController controller(layoutFor(fixtures, QStringLiteral("Service detection")), std::move(deps),
                                    {800, 10, 30000}, nullptr, true);
    const auto awaitAbsent = [&] {
        await([&] {
            const auto state = controller.state();
            return state.backend == Backend::WindowsService && state.phase == Phase::Stopped &&
                state.serviceStatusKnown && !state.serviceInstalled && !state.serviceActive;
        }, QStringLiteral("Missing service did not publish a stopped service backend."));
        require(!controller.start() && !controller.restart() && replay->portChecks == 0 && replay->launches == 0,
                QStringLiteral("A missing service allowed a portable host launch."));
    };
    awaitAbsent();
    require(service->starts == 0, QStringLiteral("Restore tried to start an absent service."));

    service->phase = ServicePhase::Unavailable;
    awaitPhase(controller, Phase::Failed);
    require(controller.state().backend == Backend::WindowsService && !controller.state().serviceStatusKnown &&
            !controller.start(), QStringLiteral("An SCM access failure allowed a host launch."));

    service->phase = ServicePhase::Stopped;
    await([&] { return controller.state().serviceInstalled && controller.state().serviceStatusKnown; },
          QStringLiteral("Service installation was not observed."));
    require(controller.start(), QStringLiteral("The ordinary allow action did not accept the installed stopped service."));
    await([&] { return service->starts == 1; }, QStringLiteral("The ordinary allow action did not reach SCM."));
    service->companion = InstalledHostService::Companion::Missing;
    service->phase = ServicePhase::Running;
    await([&] { return controller.state().serviceUpgradeNeeded(); }, QStringLiteral("Legacy service needs an upgrade before host readiness."));
    service->companion = InstalledHostService::Companion::Starting;
    await([&] { return !controller.state().serviceUpgradeNeeded(); }, QStringLiteral("A starting companion was treated as outdated."));
    service->companion = InstalledHostService::Companion::Ready;
    service->signaled = true;
    awaitPhase(controller, Phase::Ready);
    require(!controller.readSettings([](auto) {}) && !controller.saveSettings({}, [](auto) {}),
            QStringLiteral("Unauthenticated service settings were available."));

    service->phase = ServicePhase::Stopping;
    awaitPhase(controller, Phase::Stopping);
    service->phase = ServicePhase::Absent;
    awaitAbsent();
    shutdown(controller);
}

#ifdef Q_OS_WIN
void testProvisionerAvailability(const QDir &fixtures)
{
    const QDir root(fixtures.filePath(QStringLiteral("Provisioning")));
    HostServiceProvisioner provisioner(root.path());
    require(!provisioner.available(), QStringLiteral("An empty package was reported available."));
    QFile helper(root.filePath(QStringLiteral("Components/Host/AuroraHostServiceProvisioner.exe")));
    require(QDir().mkpath(QFileInfo(helper).absolutePath()) && helper.open(QIODevice::WriteOnly),
            QStringLiteral("Could not stage the helper path."));
    helper.close();
    require(provisioner.available(), QStringLiteral("The exact package-relative helper was not recognized."));
}
#endif

void testPinnedReadiness(const QDir &fixtures, const QDir &identities, bool goodPin)
{
    const auto cert = identities.filePath(QStringLiteral("pinned-cert.pem"));
    const auto identity = goodPin ? QStringLiteral("pinned") : QStringLiteral("other");
    LoopbackFixture server(identities.filePath(identity + QStringLiteral("-cert.pem")),
                           identities.filePath(identity + QStringLiteral("-key.pem")));
    require(server.isListening(), QStringLiteral("Ephemeral TLS fixture could not listen."));
    const auto layout = layoutFor(fixtures, goodPin ? QStringLiteral("Pinned readiness") : QStringLiteral("Wrong pin"));
    require(QDir().mkpath(QFileInfo(layout.certificateFile()).absolutePath()) && QFile::copy(cert, layout.certificateFile()),
            QStringLiteral("Could not stage the synthetic certificate."));

    const auto replay = std::make_shared<Replay>();
    auto deps = fakeDependencies(replay);
    deps.openAdmin = [replay, port = server.serverPort()](const QString &profile, const QByteArray &frame,
                                                         QString &error) -> std::unique_ptr<ReadinessAdmin> {
        replay->onWorker();
        ++replay->adminOpens;
        auto admin = HostAdminClientFixture::open(profile, frame, port, error);
        if (!admin)
            return {};
        return std::make_unique<RealAdmin>(std::move(admin));
    };
    LifecycleController controller(layout, std::move(deps), {goodPin ? 2400 : 250, 10, 30000});
    require(controller.start(), QStringLiteral("TLS readiness fixture did not start."));
    if (goodPin) {
        await([&] { return controller.state().phase == Phase::Ready; }, QStringLiteral("Pinned readiness was refused."), 2800);
        QMutexLocker locker(&replay->frameMutex);
        const auto expected = "Basic " + (QByteArray("aurora-local:") + replay->frame).toBase64();
        require(server.receivedRequests == 1 && server.authorization == expected,
                QStringLiteral("Readiness did not authenticate with the current launch frame."));
    } else {
        awaitPhase(controller, Phase::Failed);
        require(replay->adminOpens >= 1 && replay->stops == 1 && server.connections > 0 && server.receivedBytes == 0,
                QStringLiteral("A wrong TLS peer received HTTP data or prevented cleanup."));
    }
    shutdown(controller);
}

SettingsReadResult readSettings(LifecycleController &controller)
{
    std::optional<SettingsReadResult> result;
    require(controller.readSettings([&](SettingsReadResult value) { result = std::move(value); }),
            QStringLiteral("Settings read was not accepted."));
    require(controller.settingsBusy() && !result &&
            !controller.readSettings([](SettingsReadResult) {}),
            QStringLiteral("Settings reads did not serialize asynchronously."));
    await([&] { return result.has_value(); }, QStringLiteral("Settings read did not complete."));
    require(!controller.settingsBusy(), QStringLiteral("Completed read kept the settings operation busy."));
    return std::move(*result);
}

SettingsSaveResult saveSettings(LifecycleController &controller, SettingsVersion version, int id, QJsonObject changes)
{
    std::optional<SettingsSaveResult> result;
    require(controller.saveSettings({std::move(version), id, std::move(changes)},
        [&](SettingsSaveResult value) { result = std::move(value); }),
        QStringLiteral("Settings save was not accepted."));
    require(controller.settingsBusy() && !result &&
            !controller.readSettings([](SettingsReadResult) {}),
            QStringLiteral("Settings saves did not serialize asynchronously."));
    await([&] { return result.has_value(); }, QStringLiteral("Settings save did not complete."));
    require(!controller.settingsBusy(), QStringLiteral("Completed save kept the settings operation busy."));
    return std::move(*result);
}

void testSettings(const QDir &fixtures, const QDir &identities)
{
    const auto cert = identities.filePath(QStringLiteral("pinned-cert.pem"));
    LoopbackFixture server(cert, identities.filePath(QStringLiteral("pinned-key.pem")));
    require(server.isListening(), QStringLiteral("Settings fixture could not listen."));
    const auto layout = layoutFor(fixtures, QStringLiteral("Authenticated settings"));
    require(QDir().mkpath(QFileInfo(layout.certificateFile()).absolutePath()) && QFile::copy(cert, layout.certificateFile()),
            QStringLiteral("Could not stage the synthetic settings certificate."));

    const auto name = QStringLiteral("sunshine_name");
    const auto audio = QStringLiteral("stream_audio");
    const auto port = QStringLiteral("port");
    const auto threads = QStringLiteral("min_threads");
    const auto extra = QStringLiteral("future_upstream");
    const auto account = QStringLiteral("credentials_file");
    const auto privacy = QStringLiteral("displaySource");
    server.config = {
        {name, QStringLiteral("Original")}, {audio, QStringLiteral("enabled")}, {port, QStringLiteral("48989")},
        {threads, QStringLiteral("2")}, {account, QStringLiteral("account.json")},
        {extra, QJsonObject{{QStringLiteral("keep"), 17}}}, {QStringLiteral("version"), QStringLiteral("fixture")}
    };

    const auto replay = std::make_shared<Replay>();
    auto deps = fakeDependencies(replay);
    deps.openAdmin = [replay, port = server.serverPort()](const QString &profile, const QByteArray &frame,
        QString &error) -> std::unique_ptr<ReadinessAdmin> {
        replay->onWorker();
        ++replay->adminOpens;
        auto admin = HostAdminClientFixture::open(profile, frame, port, error);
        if (!admin)
            return {};
        return std::make_unique<RealAdmin>(std::move(admin));
    };
    LifecycleController controller(layout, std::move(deps), {3500, 10, 30000});
    require(!controller.readSettings([](SettingsReadResult) {}) && controller.start(),
            QStringLiteral("Read was accepted before authentication, or launch was refused."));
    await([&] { return controller.state().phase == Phase::Ready; }, QStringLiteral("Settings launch never became ready."), 4000);
    const auto session = controller.state().settingsSession;
    require(!session.isEmpty(), QStringLiteral("Ready host did not publish a settings session."));

    const auto firstRead = readSettings(controller);
    const auto read = readSettings(controller);
    require(firstRead.status == SettingsStatus::Complete && firstRead.snapshot &&
            read.status == SettingsStatus::Complete && read.snapshot && read.snapshot->version.session == session &&
            read.snapshot->version.revision > firstRead.snapshot->version.revision &&
            read.snapshot->config.value(QStringLiteral("privacy")).isNull() &&
            read.snapshot->config.value(QStringLiteral("values")).toObject().value(name).toString() == QStringLiteral("Original"),
            QStringLiteral("Settings view did not carry QML config and an authenticated revision."));

    auto result = saveSettings(controller, firstRead.snapshot->version, 11, {{threads, QStringLiteral("4")}});
    require(result.status == SettingsStatus::Stale && result.errors.contains(threads) && server.writes.isEmpty(),
            QStringLiteral("An old view revision reached POST."));

    const auto firstVersion = read.snapshot->version;
    result = saveSettings(controller, firstVersion, 12, {
        {name, QStringLiteral("  Updated  ")}, {audio, QStringLiteral("disabled")}, {threads, QStringLiteral("4")},
        {port, QStringLiteral("12345")}, {account, QStringLiteral("sunshine_state.json")}
    });
    require(result.status == SettingsStatus::Partial && result.saved.size() == 3 && result.saved.contains(name) &&
            result.saved.contains(audio) && result.saved.contains(threads) && result.errors.contains(port) &&
            result.errors.contains(account) && result.snapshot && server.writes.size() == 1 &&
            result.snapshot->config.value(QStringLiteral("values")).toObject().value(name).toString() == QStringLiteral("Updated"),
            QStringLiteral("Verified mutable settings and locked-field errors were not reported."));
    const auto receipt = result.receiptForQml();
    require(receipt.value(QStringLiteral("id")).toInt() == 12 && receipt.value(QStringLiteral("saved")).toArray().size() == 3 &&
            receipt.value(QStringLiteral("errors")).toObject().contains(port), QStringLiteral("The QML receipt shape differs."));
    const auto posted = server.writes.last();
    require(posted.value(name).toString() == QStringLiteral("Updated") &&
            posted.value(audio).toString() == QStringLiteral("disabled") &&
            posted.value(port).toString() == QStringLiteral("48989") &&
            posted.value(account).toString() == QStringLiteral("account.json") &&
            posted.value(extra).toObject().value(QStringLiteral("keep")).toInt() == 17 &&
            !posted.contains(QStringLiteral("status")) && !posted.contains(QStringLiteral("version")),
            QStringLiteral("Managed values, unknown config, or response metadata were mishandled."));

    auto version = result.snapshot->version;
    result = saveSettings(controller, version, 13, {{name, 73}, {port, QStringLiteral("1")}, {privacy, QStringLiteral("")}});
    require(result.status == SettingsStatus::Rejected && result.errors.contains(name) &&
            result.errors.contains(port) && result.errors.contains(privacy) && server.writes.size() == 1,
            QStringLiteral("Non-string or unavailable fields were accepted."));
    require(result.snapshot.has_value(), QStringLiteral("Expected fresh view after rejecting a privacy-only payload."));

    version = result.snapshot->version;
    server.config.insert(threads, QStringLiteral("6"));
    result = saveSettings(controller, version, 14, {{threads, QStringLiteral("7")}, {name, QStringLiteral("Conflict")}});
    require(result.status == SettingsStatus::Stale && result.saved.isEmpty() && result.snapshot &&
            result.errors.contains(threads) && result.errors.contains(name) && server.writes.size() == 1 &&
            result.snapshot->config.value(QStringLiteral("values")).toObject().value(threads).toString() == QStringLiteral("6"),
            QStringLiteral("A concurrent change to an edited field did not reject the stale edit."));

    version = result.snapshot->version;
    server.config.insert(extra, QJsonObject{{QStringLiteral("concurrent"), true}});
    server.ignoreNameOnWrite = true;
    result = saveSettings(controller, version, 15, {{name, QStringLiteral("Unconfirmed")}, {threads, QStringLiteral("8")}});
    require(result.status == SettingsStatus::Partial && result.saved.size() == 1 && result.saved.contains(threads) &&
            result.errors.contains(name) && result.snapshot && server.writes.size() == 2 &&
            server.writes.last().value(extra).toObject().value(QStringLiteral("concurrent")).toBool(),
            QStringLiteral("Readback mismatch or preservation of an unedited upstream value failed."));
    server.ignoreNameOnWrite = false;

    version = result.snapshot->version;
    server.failReadback = true;
    result = saveSettings(controller, version, 16, {{threads, QStringLiteral("10")}});
    require(result.status == SettingsStatus::TransportError && result.saved.isEmpty() && result.refreshRequired &&
            !result.snapshot && server.writes.size() == 3,
            QStringLiteral("A POST without verified readback was acknowledged."));
    result = saveSettings(controller, version, 17, {{threads, QStringLiteral("11")}});
    require(result.status == SettingsStatus::Stale && result.refreshRequired && server.writes.size() == 3,
            QStringLiteral("An uncertain write allowed reuse of its old settings revision."));
    server.failReadback = false;
    const auto refresh = readSettings(controller);
    require(refresh.snapshot && refresh.snapshot->config.value(QStringLiteral("values")).toObject().value(threads).toString() ==
            QStringLiteral("10") && replay->adminOpens == 1,
            QStringLiteral("Settings operations did not retain the authenticated admin client or refresh its values."));

    const auto lifecycleRequest = controller.state().request;
    replay->exitStatus = BundledHost::restartRequestedExitCode;
    replay->exitLaunch = 1;
    await([&] { return controller.state().phase == Phase::Ready && controller.state().settingsSession != session; },
          QStringLiteral("Automatic restart did not rotate the authenticated settings session."));
    require(controller.state().request == lifecycleRequest && !controller.state().settingsSession.isEmpty(),
            QStringLiteral("The settings token did not distinguish a new launch under the same lifecycle request."));
    result = saveSettings(controller, refresh.snapshot->version, 18, {{threads, QStringLiteral("11")}});
    require(result.status == SettingsStatus::Stale && server.writes.size() == 3,
            QStringLiteral("An old authenticated launch reached POST."));

    const auto current = readSettings(controller);
    require(current.snapshot.has_value(), QStringLiteral("Replacement session could not read settings."));
    server.holdNextRead = true;
    std::optional<SettingsSaveResult> stoppedSave;
    require(controller.saveSettings({current.snapshot->version, 19, {{threads, QStringLiteral("12")}}},
        [&](SettingsSaveResult value) { stoppedSave = std::move(value); }), QStringLiteral("Held write did not start."));
    await([&] { return server.heldRead; }, QStringLiteral("Write did not reach its fresh-config read."));
    require(controller.stop() && controller.state().settingsSession.isEmpty(),
            QStringLiteral("Stop did not invalidate the session immediately."));
    server.releaseRead();
    awaitPhase(controller, Phase::Stopped);
    await([&] { return stoppedSave.has_value(); }, QStringLiteral("Cancelled edit did not complete."));
    require(stoppedSave->status == SettingsStatus::Cancelled && stoppedSave->saved.isEmpty() &&
            server.writes.size() == 3, QStringLiteral("Stop let an in-flight GET progress to POST."));
    require(replay->adminOpens == 2 && !replay->touchedGui, QStringLiteral("An authenticated client leaked or ran on the GUI thread."));

    require(controller.start(), QStringLiteral("Could not start the final auth-refusal fixture launch."));
    awaitPhase(controller, Phase::Ready);
    server.refuseNextRead = true;
    const auto denied = readSettings(controller);
    require(denied.status == SettingsStatus::TransportError && !denied.snapshot,
            QStringLiteral("An unauthorized read returned a settings view."));
    awaitPhase(controller, Phase::Failed);
    require(controller.state().settingsSession.isEmpty(), QStringLiteral("Auth loss did not revoke the settings session."));
    shutdown(controller);
}

void testPairingForwarding(const QDir &fixtures, const QDir &identities)
{
    const auto cert = identities.filePath(QStringLiteral("pinned-cert.pem"));
    LoopbackFixture server(cert, identities.filePath(QStringLiteral("pinned-key.pem")));
    require(server.isListening(), QStringLiteral("Pairing fixture could not listen."));
    const auto layout = layoutFor(fixtures, QStringLiteral("Pairing forwarding"));
    require(QDir().mkpath(QFileInfo(layout.certificateFile()).absolutePath()) && QFile::copy(cert, layout.certificateFile()),
            QStringLiteral("Could not stage a synthetic pairing certificate."));

    const auto id = QStringLiteral("00112233445566778899aabbccddeeff");
    const auto pin = QStringLiteral("0123");
    const auto name = QStringLiteral("Offline fixture");
    server.pairings.append(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("name"), name},
        {QStringLiteral("address"), QStringLiteral("127.0.0.1")}, {QStringLiteral("sourcePort"), 12345}});

    const auto replay = std::make_shared<Replay>();
    auto deps = fakeDependencies(replay);
    deps.openAdmin = [replay, port = server.serverPort()](const QString &profile, const QByteArray &frame,
        QString &error) -> std::unique_ptr<ReadinessAdmin> {
        replay->onWorker();
        ++replay->adminOpens;
        auto admin = HostAdminClientFixture::open(profile, frame, port, error);
        if (!admin)
            return {};
        return std::make_unique<RealAdmin>(std::move(admin));
    };
    LifecycleController controller(layout, std::move(deps), {3500, 10, 30000});
    require(!controller.approvePairing({}, SupervisorPairingApproval::authorized(id, pin, name),
        [](HostAdminClient::ApprovalResult) {}), QStringLiteral("An unauthenticated launch accepted an approval."));
    require(controller.start(), QStringLiteral("Pairing fixture could not launch."));
    await([&] { return controller.state().phase == Phase::Ready; }, QStringLiteral("Pairing fixture was not ready."), 4000);
    const auto session = controller.state().settingsSession;
    const auto identity = controller.state().adminIdentity;
    require(identity.port == server.serverPort() && identity.certificateSha256.size() == 32,
            QStringLiteral("The ready host did not publish its pinned certificate identity."));
    std::optional<HostAdminClient::PendingResult> pending;
    require(controller.readPendingPairings(session, [&](HostAdminClient::PendingResult result) { pending = std::move(result); }) &&
            controller.adminBusy() && !controller.readSettings([](SettingsReadResult) {}),
            QStringLiteral("Pending lookup did not serialize with settings."));
    await([&] { return pending.has_value(); }, QStringLiteral("Pending lookup did not complete."));
    require(bool(*pending) && pending->pairings.size() == 1 && pending->pairings.first().id == id &&
            pending->pairings.first().sourcePort == 12345 && server.approvals.isEmpty(),
            QStringLiteral("Pending lookup changed its payload or implicitly issued an approval."));

    const auto approve = [&](const QString &selectedSession) {
        std::optional<HostAdminClient::ApprovalResult> result;
        require(controller.approvePairing(selectedSession, SupervisorPairingApproval::authorized(id, pin, name),
            [&](HostAdminClient::ApprovalResult value) { result = std::move(value); }),
            QStringLiteral("Authorized pairing operation could not be queued."));
        await([&] { return result.has_value(); }, QStringLiteral("Pairing approval did not complete."));
        return *result;
    };
    require(bool(approve(session)) && server.approvals.size() == 1 && replay->adminOpens == 1 &&
            server.approvals.first().value(QStringLiteral("pairing_id")).toString() == id &&
            server.approvals.first().value(QStringLiteral("pin")).toString() == pin,
            QStringLiteral("Approval did not use the launch's original authenticated client and exact payload."));

    const auto request = controller.state().request;
    replay->exitStatus = BundledHost::restartRequestedExitCode;
    replay->exitLaunch = 1;
    await([&] { return controller.state().phase == Phase::Ready && controller.state().settingsSession != session; },
          QStringLiteral("Pairing fixture did not rotate its authenticated session."));
    require(controller.state().request == request && approve(session).error == Error::StaleSession &&
            server.approvals.size() == 1 && replay->adminOpens == 2,
            QStringLiteral("Approval from a superseded launch reached POST."));

    pending.reset();
    const auto priorRequests = server.receivedRequests;
    require(controller.readPendingPairings(session, [&](HostAdminClient::PendingResult value) { pending = std::move(value); }),
            QStringLiteral("A stale pending lookup did not queue a result."));
    await([&] { return pending.has_value(); }, QStringLiteral("Stale pending lookup did not complete."));
    require(pending->error == Error::StaleSession && server.receivedRequests == priorRequests,
            QStringLiteral("A stale pending lookup reached the replacement host."));

    const auto newSession = controller.state().settingsSession;
    const auto priorBytes = server.receivedBytes;
    std::optional<HostAdminClient::ApprovalResult> cancelled;
    auto authorization = std::make_shared<std::atomic<bool>>(true);
    server.holdNextHandshake = true;
    require(controller.approvePairing(newSession, SupervisorPairingApproval::authorized(id, pin, name),
        [&](HostAdminClient::ApprovalResult result) { cancelled = std::move(result); },
        [authorization] { return authorization->load(); }),
        QStringLiteral("Externally authorized pairing could not be queued."));
    await([&] { return server.handshakeHeld; }, QStringLiteral("Externally authorized pairing never reached TLS."));
    authorization->store(false);
    server.releaseHandshake();
    await([&] { return cancelled.has_value(); }, QStringLiteral("Revoked pairing did not complete."));
    require(cancelled->error == Error::Cancelled && server.receivedBytes == priorBytes &&
            controller.state().phase == Phase::Ready, QStringLiteral("Revocation at TLS still sent an approval."));

    cancelled.reset();
    server.holdNextHandshake = true;
    require(controller.approvePairing(newSession, SupervisorPairingApproval::authorized(id, pin, name),
        [&](HostAdminClient::ApprovalResult result) { cancelled = std::move(result); }),
        QStringLiteral("Held approval could not be queued."));
    await([&] { return server.handshakeHeld; }, QStringLiteral("Approval did not reach the held handshake."));
    require(controller.stop(), QStringLiteral("Stop could not revoke the queued approval."));
    server.releaseHandshake();
    awaitPhase(controller, Phase::Stopped);
    await([&] { return cancelled.has_value(); }, QStringLiteral("Cancelled approval did not complete."));
    require(cancelled->error == Error::Cancelled && server.approvals.size() == 1 && server.receivedBytes == priorBytes &&
            controller.state().settingsSession.isEmpty(), QStringLiteral("Stopped generation still issued an approval."));
    shutdown(controller);
}


} // namespace

int main(int argc, char **argv)
{
    const QCoreApplication app(argc, argv);
    const QTemporaryDir root(QDir::current().filePath(QStringLiteral("sunshine-lifecycle-test-XXXXXX")));
    require(root.isValid() && app.arguments().size() == 2 && QSslSocket::supportsSsl(),
            QStringLiteral("The fixture requires a temporary directory and a Qt TLS backend."));
    const QDir fixtures(root.path());
    const QDir identities(app.arguments().at(1));
    testPortOwnership();
    testRetryAndRestart(fixtures);
    testCancellation(fixtures);
    testReadinessDeadline(fixtures);
    testCleanupAndDestruction(fixtures);
    testPinnedReadiness(fixtures, identities, true);
    testPinnedReadiness(fixtures, identities, false);
    testSettings(fixtures, identities);
    testPairingForwarding(fixtures, identities);
    testInstalledService(fixtures, identities);
    testServiceDetection(fixtures);
#ifdef Q_OS_WIN
    testProvisionerAvailability(fixtures);
#endif
    QTextStream(stdout) << "PASS: ephemeral port ownership and pinned admin, worker launch and cleanup, "
                          "retry, restart, cancellation, versioned settings, supervisor-authorized pairing, and SCM service management\n";
}
