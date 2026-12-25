// SPDX-License-Identifier: GPL-3.0-only
#include "NativeDesktop.h"
#include "platform/DirectNetwork.h"
#include "StreamIdentity.h"
#include "ui/StreamSessionWindow.h"

#include <QMetaEnum>
#include <QNetworkProxy>
#include <QTcpSocket>

#include <algorithm>
#include <utility>

namespace {
using namespace Aurora::Discovery;
using namespace Aurora::Session;

const char *sessionEndName(SessionEnd reason)
{
    switch (reason) {
    case SessionEnd::Exited: return "Exited";
    case SessionEnd::Cancelled: return "Cancelled";
    case SessionEnd::InvalidCandidate: return "InvalidCandidate";
    case SessionEnd::RuntimeUnavailable: return "RuntimeUnavailable";
    case SessionEnd::RuntimeProbeFailed: return "RuntimeProbeFailed";
    case SessionEnd::RelayUnavailable: return "RelayUnavailable";
    case SessionEnd::RelayLost: return "RelayLost";
    case SessionEnd::TransportLost: return "TransportLost";
    case SessionEnd::RouteSwitched: return "RouteSwitched";
    case SessionEnd::AttachmentFailed: return "AttachmentFailed";
    case SessionEnd::SurfaceLost: return "SurfaceLost";
    case SessionEnd::InvalidLaunch: return "InvalidLaunch";
    case SessionEnd::WorkerStartFailed: return "WorkerStartFailed";
    case SessionEnd::WorkerCrashed: return "WorkerCrashed";
    }
    return "Unknown";
}

QList<Device> availableDevices(const NativeDevicePresence &presence)
{
    return visibleDevices(&presence.network(), &presence.lan(), &presence.tailnet());
}

std::optional<Endpoint> relayEndpoint(const Aurora::Stream::Route &route)
{
    if (!route.viaEmbeddedTailnet)
        return {};
    return Endpoint{route.address, quint16(route.port)};
}

SessionPlaybackSettings playbackSettings(const Aurora::Preferences::StreamPreferenceSnapshot &selection)
{
    return {selection.launchOptions(), selection.sessionControlSnapshot()};
}

void selectSessionBitrate(Aurora::Preferences::StreamPreferenceSnapshot &selection, const QString &option,
                          const QVariantMap &videoSettings, bool preparing)
{
    if (option != QLatin1String("fps") && option != QLatin1String("resolution"))
        return;
    const Aurora::Preferences::SessionControlChange rate{QStringLiteral("bitrate"),
        videoSettings.value(QStringLiteral("bitrate")).toString()};
    // A manual rate stays fixed. For automatic rates, use the same preset as
    // the next launch, without turning it into a permanent user override.
    if (!selection.overrides.contains(rate.option)) {
        const auto automatic = selection.value(rate.option);
        if (!preparing && rate.value == automatic)
            return;
        if (preparing && automatic.toInt() <= videoSettings.value(QStringLiteral("liveVideoBitrateLimit")).toInt()) {
            selection.overrides.insert(rate.option, automatic);
            return;
        }
    }
    if (rate.isValid())
        selection.overrides.insert(rate.option, rate.value);
}
}

void NativeDesktop::initializeStreamSessions(const QString &applicationDirectory)
{
    const auto runtime = Aurora::Stream::findStreamRuntime(applicationDirectory);
    sessionSupervisor = std::make_unique<SessionSupervisor>(runtime, tailnet.get());
    connect(sessionSupervisor.get(), &SessionSupervisor::macStartupClosed, this, [this](bool failed) {
        if (connection)
            cancelConnection(failed ? tr("无法启动串流窗口。") : QString());
    });
    connect(&sessionWindow, &StreamSessionWindow::cancelStartup, this, [this] {
        if (connection && !connection->launched)
            cancelConnection();
    });
    connect(sessionSupervisor.get(), &SessionSupervisor::phaseChanged, this, [this] {
        const auto phase = sessionSupervisor->phase();
        if (phase == SessionSupervisor::Phase::Connecting)
            showConnectionProgress(tr("正在接收画面…"));
        diagnostics.stream(QMetaEnum::fromType<SessionSupervisor::Phase>().valueToKey(int(phase)), "entered");
    });
    connect(sessionSupervisor.get(), &SessionSupervisor::connectionChanged, this, [this] {
        if (sessionSupervisor->phase() == SessionSupervisor::Phase::Streaming)
            diagnostics.performance(sessionSupervisor->connectionMetrics(), sessionSupervisor->networkPoor());
    });
    connect(sessionSupervisor.get(), &SessionSupervisor::finished, this,
            [this](const QUuid &, quint64, const SessionResult &result) {
        diagnostics.sessionEnd(sessionEndName(result.reason), result.exitCode, result.forced,
                               int(result.commandError), result.relayError);
    });
    connect(sessionSupervisor.get(), &SessionSupervisor::controlResult, this,
            [this](const Aurora::Stream::Control::Diagnostic &result) { diagnostics.control(result); });
    connect(sessionSupervisor.get(), &SessionSupervisor::videoSettingsApplied, this, [this](bool applied) {
        diagnostics.stream("VideoSettings", applied ? "Applied" : "Failed");
    });
    initializePathObservation(applicationDirectory);
    connect(sessionSupervisor.get(), &SessionSupervisor::prepared, this, &NativeDesktop::receivePrepared);
    connect(sessionSupervisor.get(), &SessionSupervisor::phaseChanged, this, &NativeDesktop::schedulePublicIpv6Probe);
    connect(sessionSupervisor.get(), &SessionSupervisor::connectionChanged, this, [this] {
        if (sessionSupervisor->phase() == SessionSupervisor::Phase::Streaming)
            diagnostics.performance(sessionSupervisor->connectionMetrics(), sessionSupervisor->networkPoor());
    });
    connect(sessionSupervisor.get(), &SessionSupervisor::finished, this, &NativeDesktop::sessionFinished);
    connect(sessionSupervisor.get(), &SessionSupervisor::videoSettingRequested, this,
            [this](const QString &option, const QString &value) { changeVideoSetting(option, value); });
    connect(sessionSupervisor.get(), &SessionSupervisor::playbackReconfigureRequested, this, [this](const QString &line) {
        const auto change = Aurora::Preferences::SessionControlChange::fromReconfigureLine(line);
        if (!change || !changeVideoSetting(change->option, change->value))
            sessionSupervisor->denyPlaybackReconfigure();
    });
    connect(sessionSupervisor.get(), &SessionSupervisor::videoSettingsApplied, this, &NativeDesktop::finishVideoSetting);
    connect(sessionSupervisor.get(), &SessionSupervisor::preferenceChangeRequested, this,
            [this](const QString &option, const QString &value) {
        if (!ownsConnection() || !connection->launched)
            return;
        if (option == QLatin1String("display-mode"))
            return;
        if (option == QLatin1String("adaptive-bitrate")) {
            if (value == "on" || value == "off")
                setAdaptiveBitrateEnabled(value == "on");
            return;
        }
        if (option == QLatin1String("fullscreen-top-bar-reveal")) {
            if (value == "on" || value == "off")
                setFullScreenTopBarReveal(value == "on");
            return;
        }
        if (option == QLatin1String("fullscreen-floating-ball")) {
            if (value == "on" || value == "off")
                setFullScreenFloatingBall(value == "on");
            return;
        }
        if (option == "clipboard-sync" || option == "auto-unlock") {
            if (value != "on" && value != "off") return;
            if (option == "clipboard-sync") changeClipboardSync(value == "on");
            else emit sessionWindow.autoUnlockRequested(value == "on");
            return;
        }
        const Aurora::Preferences::SessionControlChange change{option, value};
        if (!change.isValid())
            return;
        connection->playbackPreferences.overrides.insert(change.option, change.value);
        sessionSupervisor->synchronizePlaybackPreferences(playbackSettings(connection->playbackPreferences), change.option);
        const auto saved = deviceStreamPreferences().applySessionControlChange(change);
        if (saved == Aurora::Preferences::SessionControlSaveResult::SaveFailed)
            reportConnection(tr("无法保存串流设置。"), true);
    });
    connect(&localPresence->routeClient(), &ServerInfo::Client::checkFinished, this, &NativeDesktop::routeChecked);
    connectionStatusRetry.setInterval(120);
    connect(&connectionStatusRetry, &QTimer::timeout, this, &NativeDesktop::requestConnectionStatus);
    trustDeadline.setSingleShot(true);
    connect(&trustDeadline, &QTimer::timeout, this, [this] {
        diagnostics.stream("Trust", "Timeout");
        failRoute(tr("等待串流组件验证配对超时。"), true);
    });
    initializeCompanion();
    initializePairingClient();
    initializeRouteQuality();
    initializeDeviceWallpapers(runtime);
    initializeDevicePower(runtime);
}

bool NativeDesktop::handleConnectAction(const QString &action, const QJsonObject &request)
{
    if (action != QLatin1String("connect"))
        return false;
    if (!sessionSupervisor || !localPresence || connection || exitAfterSession ||
        tailnetSwitch || tailnetConfirmation || tailnetVerification || !tailnetStatus.account ||
        tailnetStatus.state != aurora::tailscale::BackendState::Connected ||
        !snapshot.value(QStringLiteral("windowVisible")).toBool() ||
        request.value(QStringLiteral("deviceEpoch")).toInt(-1) != deviceEpoch)
        return true;

    const auto id = request.value(QStringLiteral("deviceId")).toString();
    const auto devices = availableDevices(*localPresence);
    const auto selected = std::find_if(devices.cbegin(), devices.cend(), [&id](const Device &device) {
        return device.id == id && device.online && device.canConnect();
    });
    if (selected == devices.cend()) {
        diagnostics.stream("SelectDevice", "Unavailable");
        reportConnection(tr("这台设备目前无法连接，请刷新设备列表。"), true);
        return true;
    }

    const auto safetySessionId = QString::fromLatin1(QUuid::createUuid().toRfc4122().toHex());
    cancelPublicIpv6Probe();
    connection.emplace(Connection{selected->id, selected->name, *tailnetStatus.account, embeddedSelected, safetySessionId, selected->platform});
    refreshDeviceWallpapers();
    localPresence->setSessionActive(true);
    diagnostics.stream("CheckAccount", "started");
#ifdef Q_OS_MACOS
    if (!sessionSupervisor->openMacWindow(connection->name)) {
        if (connection) cancelConnection(tr("无法启动串流窗口。"));
        return true;
    }
#else
    SessionView pending;
    const auto error = sessionWindow.prepare({}, connection->name, *sessionSupervisor, pending);
    if (!error.isEmpty()) {
        cancelConnection(error);
        return true;
    }
    sessionWindow.show();
#endif
    showConnectionProgress(tr("正在选择线路…"));
    reportConnection({}, false);
    connectionStatusRetry.start();
    requestConnectionStatus();
    return true;
}

void NativeDesktop::requestConnectionStatus()
{
    if (!ownsConnection() || connection->statusDeadline.hasExpired()) {
        if (connection) diagnostics.stream("CheckAccount", connection->statusDeadline.hasExpired() ? "Timeout" : "AccountChanged");
        cancelConnection(tr("暂时无法确认当前 Tailscale 账号，请重试。"));
        return;
    }
    if (tailnetBusy || tailnetConfirmation || tailnetVerification || connection->verificationGeneration)
        return;
    // A canceled discovery lease may still be closing in tsnet. Retry the
    // status request without using previously displayed credentials or routes.
    readTailnet(false);
    if (tailnetBusy)
        connection->verificationGeneration = tailnetGeneration;
}

bool NativeDesktop::ownsConnection() const
{
    return connection && tailnetStatus.state == aurora::tailscale::BackendState::Connected &&
        tailnetStatus.account && *tailnetStatus.account == connection->account &&
        embeddedSelected == connection->embedded &&
        std::any_of(tailnetStatus.peers.cbegin(), tailnetStatus.peers.cend(), [this](const auto &peer) {
            return peer.nodeId == connection->peerId;
        });
}

void NativeDesktop::connectionAccountReady(bool statusUnavailable)
{
    if (!connection)
        return;
    if (statusUnavailable) {
        if (connection->streamingConfirmed)
            return;
        diagnostics.stream("CheckAccount", "Unavailable");
        cancelConnection(tr("暂时无法确认 Tailscale 网络状态，连接已停止。"));
        return;
    }
    if (!ownsConnection()) {
        diagnostics.stream("CheckAccount", tailnetStatus.account == connection->account ? "PeerUnavailable" : "AccountChanged");
        if (tailnetStatus.state != aurora::tailscale::BackendState::Connected)
            cancelConnection(tr("Tailscale 已断开，连接已停止。"));
        else if (!(tailnetStatus.account == connection->account) || embeddedSelected != connection->embedded)
            cancelConnection(tr("Tailscale 账号或本机设备已变化，连接已停止。"));
        else if (connection->streamingConfirmed && !std::exchange(connection->peerMissingInLastStatus, true)) {
            const auto attempt = connection->attempt;
            QTimer::singleShot(1000, this, [this, attempt] {
                if (connection && connection->attempt == attempt && connection->peerMissingInLastStatus)
                    readTailnet(false);
            });
        } else {
            cancelConnection(tr("当前 Tailscale 网络中已找不到被控设备，连接已停止。"));
        }
        return;
    }
    connection->peerMissingInLastStatus = false;
    if (connection->routesVerified || connection->verificationGeneration != tailnetGeneration)
        return;
    diagnostics.stream("CheckAccount", "verified");
    connection->routesVerified = true;
    connectionStatusRetry.stop();

    const auto devices = availableDevices(*localPresence);
    const auto selected = std::find_if(devices.cbegin(), devices.cend(), [this](const Device &device) {
        return device.id == connection->peerId && device.online && device.canConnect();
    });
    if (selected == devices.cend()) {
        diagnostics.stream("SelectRoute", "Unavailable");
        cancelConnection(tr("暂时没有可用的连接路径，请刷新设备列表后重试。"));
        return;
    }
    if (selected->lan && routeAvailable(*selected->lan))
        connection->preferredLan = selected->lan;
    connection->tailnetFallback = selected->tailnet;
    for (unsigned i = 0; i < 2; ++i) {
        const int kind = aurora_route_initial(bool(connection->preferredLan), bool(selected->tailnet), i);
        if (kind == AURORA_ROUTE_NONE) break;
        connection->routes.enqueue(kind == AURORA_ROUTE_LAN ? *selected->lan : *selected->tailnet);
    }
    // Reuse a fresh LAN observation. For stale addresses, overlap the LAN
    // and system Tailnet transport checks. No HTTP, grants or launch requests
    // are sent on these sockets. Only the winner proceeds to pinned HTTPS.
    if (connection->routes.size() < 2 || !connection->routes.head().recentlyReached.hasExpired()) {
        prepareNextRoute();
        return;
    }
    auto *race = new QTimer(this);
    race->setSingleShot(true);
    connection->startupRace = race;
    auto choose = [this, race](int index) {
        if (!connection || connection->startupRace != race)
            return;
        connection->startupRace.clear();
        race->stop();
        race->deleteLater();
        if (!ownsConnection()) {
            cancelConnection(tr("连接信息已变化，请重试。"));
            return;
        }
        if (index > 0)
            connection->routes.move(index, 0);
        prepareNextRoute();
    };
    auto dial = [this, race, choose](int index) {
        if (!connection || connection->startupRace != race)
            return;
        const auto &route = connection->routes.at(index);
        // Embedded targets require an authorized local relay, never dial the
        // system interface with an embedded peer address.
        if (route.viaEmbeddedTailnet || !route.recentlyReached.hasExpired()) {
            choose(index);
            return;
        }
        auto *socket = new QTcpSocket(race);
        socket->setProxy(QNetworkProxy::NoProxy);
        if (!Aurora::DirectNetwork::prepareTcp(*socket, route.endpoint.address)) {
            // Remove the failed leg before ending the race. The timeout must
            // not put it back in front of the remaining candidate.
            connection->routes.removeAt(index);
            choose(0);
            return;
        }
        connect(socket, &QTcpSocket::connected, race, [choose, index] { choose(index); });
        connect(socket, &QTcpSocket::errorOccurred, race, [choose, index](QAbstractSocket::SocketError) {
            if (index == 0) choose(1);
        });
        socket->connectToHost(route.endpoint.address, quint16(route.endpoint.port - 5));
    };
    connect(race, &QTimer::timeout, race, [choose] { choose(0); });
    race->start(650);
    QTimer::singleShot(150, race, [dial] { dial(1); });
    dial(0);
}

bool NativeDesktop::routeAvailable(const StreamHost &route) const
{
    return route.viaEmbeddedTailnet || Aurora::DirectNetwork::routeAvailable(route.endpoint.address);
}

QString NativeDesktop::noDirectRouteMessage() const
{
    return tr("当前 Wi-Fi 或有线网络无法直连这台设备，也没有可用的备用路径。");
}

void NativeDesktop::prepareNextRoute()
{
    if (!ownsConnection()) {
        cancelConnection(tr("连接信息已变化，请重试。"));
        return;
    }
    while (!connection->routes.isEmpty()) {
        const auto &route = connection->routes.head();
        if ((!route.publicIpv6 || connection->publicRetryAfter.value(route.endpoint.address).hasExpired()) &&
            routeAvailable(route)) break;
        connection->routes.dequeue();
    }
    if (connection->routes.isEmpty()) {
        diagnostics.stream("SelectRoute", "NoRoute");
        cancelConnection(noDirectRouteMessage());
        return;
    }
    endRouteQuality();
    auto &next = *connection;
    releaseWallpaperPreview();
    next.launched = false;
    next.streamingConfirmed = false;
    next.networkRescan = false;
    next.peerMissingInLastStatus = false;
    next.selected = next.routes.dequeue();
    next.prepared.reset();
    next.controls.reset();
    if (next.selected->publicIpv6)
        next.certificateSha256 = next.publicCertificateSha256;
    else if (!next.clientGranted || !next.resumeCertificateSha256.isEmpty())
        next.certificateSha256 = next.resumeCertificateSha256;
    next.waitingForEncoder = false;
    next.retryRoute = false;
    next.failure.clear();
    const auto &host = *next.selected;
    diagnostics.stream("SelectRoute", host.publicIpv6 ? "PublicIPv6" :
                       host.viaEmbeddedTailnet || canPairOverRoute(host) ? "Tailscale" : "LAN");
    SessionCandidate candidate{tailnetGeneration, host.id, next.name,
                               DirectRoute{host.endpoint.address, host.endpoint.port}, next.hostPlatform};
    if (host.viaEmbeddedTailnet)
        candidate.route = EmbeddedRoute{next.peerId, host.endpoint.address};
    next.attempt = sessionSupervisor->prepare(std::move(candidate));
    if (next.attempt.isNull())
        cancelConnection(tr("已有串流会话正在结束，请稍后重试。"));
}

void NativeDesktop::receivePrepared(const PreparedSession &session)
{
    if (!connection || connection->attempt != session.attempt)
        return;
    if (!ownsConnection() || session.generation != tailnetGeneration) {
        cancelConnection(tr("连接信息已变化，请重试。"));
        return;
    }
    connection->prepared = session;
    showConnectionProgress(tr("正在验证设备…"));
    if (connection->selected->publicIpv6) {
        if (!session.verifiesHostIdentity ||
            connection->certificateSha256.size() != Aurora::Pairing::HostCertificateSha256Size ||
            (!connection->resumeCertificateSha256.isEmpty() &&
             connection->resumeCertificateSha256 != connection->certificateSha256)) {
            failRoute(tr("公网 IPv6 路径缺少已验证的证书绑定。"), true);
            return;
        }
#ifdef Q_OS_WIN
        connection->controls = SessionControlRoute{*connection->selected, {}, {}};
#endif
        verifyStreamTrust();
        return;
    }
    if (session.verifiesHostIdentity) {
        // The player verifies the UUID, client authorization and leaf fingerprint
        // in its HTTPS serverinfo. Discovery never constitutes authorization.
        auto &link = *connection;
#ifdef Q_OS_WIN
        link.controls = SessionControlRoute{*link.selected, {}, relayEndpoint(session.route), true};
#endif
        if (!link.resumeCertificateSha256.isEmpty() ||
            (link.clientGranted && !link.clientGrantDue.hasExpired() && !link.certificateSha256.isEmpty())) {
            verifyStreamTrust();
            return;
        }
        const auto pin = clientGrantCache.hostFingerprint(link.peerId);
        const auto observed = checkedPublicIpv6Peers.constFind(link.peerId);
        if (observed != checkedPublicIpv6Peers.cend() && !observed->nextCheck.hasExpired() &&
            !observed->hostPin.isEmpty() && !pin.isEmpty() && observed->hostPin != pin) {
            cancelConnection(tr("被控端证书已变化，连接已停止。"));
            return;
        }
        if (!link.grantRetried && clientGrantCache.hasRecentGrant(link.peerId)) {
            const auto client = Aurora::Stream::readClientFingerprint(session.executable);
            const bool knownInstance = observed != checkedPublicIpv6Peers.cend() &&
                !observed->nextCheck.hasExpired() && !observed->grantInstance.isEmpty();
            const auto deadline = knownInstance
                ? clientGrantCache.reuse(link.peerId, pin, observed->grantInstance, client)
                : clientGrantCache.playbackDeadline(link.peerId, pin, client);
            if (deadline) {
                link.clientGrantRequired = link.clientGranted = link.triedCachedGrant = true;
                link.clientGrantDue = *deadline;
                link.certificateSha256 = pin;
                diagnostics.stream("Trust", "CachedGrant");
                if (knownInstance) {
                    Aurora::Pairing::Client::Result routes{};
                    routes.pinnedSha256 = pin;
                    const auto address = publicIpv6Addresses.value(link.peerId);
                    if (!address.isNull()) routes.publicIpv6.append(address);
                    updatePublicRoutes(routes);
                }
                verifyStreamTrust();
                return;
            }
        }
        // ClientGrant already returns HostRoutes, the fingerprint and host instance.
        if (!beginHostIdentity(Aurora::Pairing::RequestKind::ClientGrant))
            cancelConnection(tr("无法启动已认证的客户端授权。"));
        return;
    }
    connection->probe = localPresence->routeClient().revalidate(*connection->selected, relayEndpoint(session.route));
    if (!connection->probe)
        failRoute(tr("无法重新检查被控端的串流地址。"), true);
}

void NativeDesktop::routeChecked(quint64 request, const ServerInfo::CheckResult &result)
{
    if (!connection || connection->probe != request)
        return;
    connection->probe = 0;
    if (!ownsConnection() || connection->prepared->generation != tailnetGeneration) {
        cancelConnection(tr("连接信息已变化，请重试。"));
        return;
    }
    if (result.status != ServerInfo::Status::Complete || !result.current) {
        diagnostics.stream(connection->waitingForEncoder ? "WaitForEncoder" : "VerifyRoute",
                           result.status == ServerInfo::Status::Timeout ? "Timeout" : "Failed", int(result.status));
        if (result.status == ServerInfo::Status::NoPhysicalRoute)
            return failRoute(noDirectRouteMessage(), true);
        failRoute(connection->waitingForEncoder ? tr("被控端的编码器尚未准备好。")
                                                : tr("无法验证被控端的串流地址。"), true);
        return;
    }
    if (!result.current->encoderProbePending) {
#ifdef Q_OS_WIN
        connection->controls = SessionControlRoute{*connection->selected, result,
                                                    relayEndpoint(connection->prepared->route)};
#endif
        if (canPairOverRoute(*connection->selected)) {
            if (connection->resumeCertificateSha256.isEmpty() && !connection->requestedHostRoutes) {
                connection->requestedHostRoutes = true;
                if (beginHostIdentity())
                    return;
            }
            verifyStreamTrust();
        } else if (!beginHostIdentity()) {
            failRoute(tr("当前直连路径无法绑定到 Tailscale 已确认的被控端证书。"), true);
        }
        return;
    }
    const auto endpoint = relayEndpoint(connection->prepared->route);
    connection->waitingForEncoder = true;
    diagnostics.stream("WaitForEncoder", "started");
    connection->probe = localPresence->routeClient().waitForEncoder(*connection->selected, endpoint);
    if (!connection->probe)
        failRoute(tr("无法读取被控端的编码器状态。"), true);
    else
        reportConnection(tr("正在等待被控端准备画面…"), false);
}

void NativeDesktop::verifyStreamTrust()
{
    const auto &prepared = *connection->prepared;
    if (connection->clientGrantRequired) {
        if (connection->clientGranted && !connection->clientGrantDue.hasExpired())
            launchPreparedSession();
        else if (!beginHostIdentity(Aurora::Pairing::RequestKind::ClientGrant))
            cancelConnection(tr("无法启动已认证的客户端授权。"));
        return;
    }
    using Aurora::Stream::HostTrust;
    const auto finish = [this](HostTrust result) {
        cancelTrustCheck();
        if (!ownsConnection() || connection->prepared->generation != tailnetGeneration) {
            cancelConnection(tr("连接信息已变化，请重试。"));
            return;
        }
        switch (result) {
        case HostTrust::Trusted:
            launchPreparedSession();
            return;
        case HostTrust::NeedsPairing:
            diagnostics.stream("Trust", "NeedsPairing");
            if (connection->resumeCertificateSha256.isEmpty() && beginPairing())
                return;
            failRoute(tr("被控端还没有可用于串流的凭据。"), true);
            return;
        case HostTrust::Mismatch:
            diagnostics.stream("Trust", "Mismatch");
            failRoute(tr("已保存的串流证书与 Tailscale 确认的证书不一致。"), true);
            return;
        case HostTrust::Unverified:
            diagnostics.stream("Trust", "Unverified");
            failRoute(tr("当前路径未通过配对验证。"), true);
            return;
        case HostTrust::StartFailed:
            diagnostics.stream("Trust", "StartFailed");
            failRoute(tr("无法启动串流组件验证配对。"), false);
            return;
        }
    };
    if (!connection->certificateSha256.isEmpty()) {
        finish(Aurora::Stream::hostTrust(prepared.executable, prepared.route.hostId, connection->certificateSha256));
        return;
    }
    trustCheck = std::make_unique<Aurora::Stream::StreamProcess>();
    trustDeadline.start(16000);
    if (!Aurora::Stream::startLegacyTrustCheck(*trustCheck, prepared.executable, prepared.route, this, finish))
        finish(HostTrust::StartFailed);
}

void NativeDesktop::cancelTrustCheck()
{
    trustDeadline.stop();
    if (auto *worker = trustCheck.release()) {
        disconnect(worker, nullptr, this, nullptr);
        worker->cancel();
        worker->deleteLater();
    }
}

void NativeDesktop::launchPreparedSession()
{
    // Authorization and worker preparation may outlive the network that
    // supplied the candidate. Never carry an interface index across them.
    if (!routeAvailable(*connection->selected))
        return failRoute(noDirectRouteMessage(), true);
    const auto &attempt = *connection->prepared;
    SessionView view;
    auto defaults = streamPreferences.read();
    // The old global experimental switch must not override per-device HDR.
    defaults.overrides.remove("hdr");
    auto selection = defaults.withHostOverrides(deviceStreamPreferences().read().overrides);
    selection.overrides.insert(QStringLiteral("display-mode"), QStringLiteral("windowed"));
    connection->playbackPreferences = std::move(selection);
    showConnectionProgress(tr("正在启动远程桌面…"));
    unlockSaveError_.clear();
    refreshCompanionPreferences();
    auto initial = playbackSettings(connection->playbackPreferences);
    view.launchOptions = std::move(initial.launchOptions);
    view.sessionPreferences = std::move(initial.sessionPreferences);
    view.startFullScreen = false;
#ifdef Q_OS_WIN
    const auto windowError = sessionWindow.prepare(attempt.attempt, connection->name, *sessionSupervisor, view);
    if (!windowError.isEmpty()) {
        diagnostics.stream("PrepareWindow", "Failed");
        failRoute(windowError, false);
        return;
    }
#endif
    // Require the same Windows platform on the selected entry and the
    // current authenticated peer. A display name or local OS is not evidence.
    const bool interactiveWindows = ownsConnection() &&
        connection->hostPlatform.compare("windows", Qt::CaseInsensitive) == 0 &&
        std::any_of(tailnetStatus.peers.cbegin(), tailnetStatus.peers.cend(), [this](const auto &peer) {
            return peer.nodeId == connection->peerId && peer.platform.compare("windows", Qt::CaseInsensitive) == 0;
        });
    if (!sessionSupervisor->start({attempt.attempt, attempt.generation, connection->controls,
                                  connection->certificateSha256, !connection->resumeCertificateSha256.isEmpty(),
                                  connection->safetySessionId, interactiveWindows},
                                 std::move(view))) {
        failRoute(tr("无法启动串流会话。"), false);
        return;
    }
    connection->launched = true;
    // Playback owns its lease. Start a separate HTTPS request on the next event turn.
    QTimer::singleShot(0, this, [this, id = attempt.attempt] {
        if (connection && connection->attempt == id) fetchFirstSessionWallpaper();
    });
    attachCompanion();
#ifdef Q_OS_WIN
    sessionWindow.show();
#endif
    reportConnection({}, false);
}

Aurora::Preferences::StreamPreferences NativeDesktop::deviceStreamPreferences() const
{
    const auto &active = *connection;
    return Aurora::Preferences::StreamPreferences::forDevice(directory, active.account.tailnetId,
                                                              active.account.ownerId, active.selected->id);
}

bool NativeDesktop::changeVideoSetting(const QString &option, const QString &value)
{
    const Aurora::Preferences::SessionControlChange change{option, value};
    if (!ownsConnection() || !connection->launched || connection->pendingVideoSetting || !change.isPlaybackSetting())
        return false;

    auto &active = *connection;
#ifdef Q_OS_WIN
    if (sessionSupervisor->videoSettings().value(option).toString() == value)
        return false;
#endif
    auto updated = active.playbackPreferences;
    updated.overrides.insert(change.option, change.value);
    selectSessionBitrate(updated, option, sessionSupervisor->videoSettings(), true);
    active.pendingVideoSetting = change;
    const auto attempt = active.attempt;
    if (sessionSupervisor->reconfigureVideo(playbackSettings(updated), change.option))
        return true;
    if (connection && connection->attempt == attempt)
        connection->pendingVideoSetting.reset();
    return false;
}

void NativeDesktop::finishVideoSetting(bool applied, const QUuid &attempt)
{
    if (!connection || connection->attempt != attempt || !connection->pendingVideoSetting)
        return;
    const auto change = *std::exchange(connection->pendingVideoSetting, std::nullopt);
    if (!applied || !ownsConnection())
        return;

    connection->playbackPreferences.overrides.insert(change.option, change.value);
    if (change.option == "resolution") {
        const auto fps = sessionSupervisor->videoSettings().value("fps").toString();
        if (!fps.isEmpty())
            connection->playbackPreferences.overrides.insert("fps", fps);
    }
    selectSessionBitrate(connection->playbackPreferences, change.option, sessionSupervisor->videoSettings(), false);
    sessionSupervisor->synchronizePlaybackPreferences(playbackSettings(connection->playbackPreferences), change.option);
    const bool video = change.isVideoSetting();
    if (deviceStreamPreferences().applySessionControlChange(change) == Aurora::Preferences::SessionControlSaveResult::SaveFailed) {
        reportConnection(video ? tr("串流画质已应用，无法保存到此设备的设置。")
                               : tr("串流音频已应用，无法保存到此设备的设置。"), true);
    }
}

bool NativeDesktop::canQueryPublicFallback() const
{
    return ownsConnection() && !connection->launched && !connection->requestedHostRoutes &&
        !connection->lookingForPublicFallback && connection->selected &&
        canPairOverRoute(*connection->selected);
}

void NativeDesktop::sessionFinished(const QUuid &attempt, quint64, const SessionResult &result)
{
    endRouteQuality();
    sessionWindow.close(attempt);
    if (exitAfterSession) {
        exitAfterSession = false;
        requestExit();
        return;
    }
    if (!connection || connection->attempt != attempt)
        return;
    releaseWallpaperPreview();

    clientGrantRenewal.stop();
    if (!connection->streamingConfirmed && result.reason == SessionEnd::Exited &&
        result.exitCode && *result.exitCode != 0 && connection->clientGranted)
        clientGrantCache.forgetGrant(connection->peerId);
    if (pairingAttempt && pairingAttempt->renewingGrant) {
        pairingAttempt->interruptedPlayback = result;
        pairingClient->cancel(pairingAttempt->exchange);
        return;
    }

    if (!connection->streamingConfirmed && connection->triedCachedGrant && !connection->grantRetried &&
        result.reason == SessionEnd::Exited && result.exitCode == Aurora::StreamSession::AuthorizationExpired &&
        connection->selected && ownsConnection()) {
        connection->grantRetried = true;
        connection->clientGranted = false;
        connection->routes.prepend(*connection->selected);
        diagnostics.stream("Trust", "RefreshExpiredGrant");
        QTimer::singleShot(0, this, [this, attempt] {
            if (connection && connection->attempt == attempt)
                prepareNextRoute();
        });
        return;
    }

    const auto alternate = std::exchange(connection->pendingRouteSwitch, std::nullopt);
    if (result.reason == SessionEnd::RouteSwitched && alternate && ownsConnection() && connection->selected) {
        connection->resumeCertificateSha256 = connection->certificateSha256;
        connection->routes.clear();
        connection->routes.enqueue(*alternate);
        connection->routes.enqueue(*connection->selected);
        connection->retryRoute = true;
        reportConnection(tr("正在切换到更稳定的串流路径…"), false);
        if (!connection || connection->attempt != attempt)
            return;
    }

    if (result.canResumeAfterLoss && beginRouteRecovery())
        return;

    const bool failedRelay = result.reason == SessionEnd::RelayUnavailable || result.reason == SessionEnd::RelayLost;
    if (!connection->streamingConfirmed && connection->launched && connection->selected &&
        (result.reason == SessionEnd::TransportLost ||
         (result.reason == SessionEnd::Exited && result.exitCode && *result.exitCode != 0 &&
          *result.exitCode != Aurora::StreamSession::AuthorizationExpired)) &&
        !routeAvailable(*connection->selected)) {
        connection->failure = noDirectRouteMessage();
        connection->retryRoute = true;
    }
    const bool resumeFailed = !connection->resumeCertificateSha256.isEmpty() &&
        result.reason != SessionEnd::Cancelled &&
        !(result.reason == SessionEnd::Exited && result.exitCode == 0);
    const bool ipv6StartupFailed = !connection->streamingConfirmed && connection->selected &&
        connection->selected->publicIpv6 && result.reason != SessionEnd::Cancelled &&
        !(result.reason == SessionEnd::Exited && result.exitCode == 0);
    const bool tailnetStartupFailed = !connection->streamingConfirmed && ownsConnection() && connection->selected &&
        canPairOverRoute(*connection->selected) && connection->certificateSha256.size() == Aurora::Pairing::HostCertificateSha256Size &&
        connection->certificateSha256 == connection->publicCertificateSha256 &&
        (failedRelay || result.reason == SessionEnd::TransportLost ||
            (result.reason == SessionEnd::Exited && result.exitCode && *result.exitCode != 0));
    if (tailnetStartupFailed) {
        for (const auto &route : connection->publicRoutes)
            connection->routes.enqueue(route);
    }
    if ((connection->retryRoute || (failedRelay && !connection->launched) || resumeFailed || ipv6StartupFailed ||
         tailnetStartupFailed) &&
        !connection->routes.isEmpty() && ownsConnection()) {
        QTimer::singleShot(0, this, [this, attempt] {
            if (connection && connection->attempt == attempt)
                prepareNextRoute();
        });
        return;
    }
    if ((failedRelay || connection->retryRoute) && canQueryPublicFallback()) {
        connection->lookingForPublicFallback = true;
        connection->requestedHostRoutes = true;
        connection->prepared.reset();
        if (beginHostIdentity())
            return;
    }
    const auto reason = connection->failure;
    connection->attempt = {};
    if (!reason.isEmpty())
        cancelConnection(reason);
    else if (result.reason == SessionEnd::Cancelled || (result.reason == SessionEnd::Exited && result.exitCode == 0))
        cancelConnection();
    else if (result.reason == SessionEnd::RuntimeUnavailable || result.reason == SessionEnd::RuntimeProbeFailed)
        cancelConnection(tr("内置串流组件缺失或版本不匹配。"));
    else if (failedRelay)
        cancelConnection(tr("Tailscale 串流连接已断开。"));
    else
        cancelConnection(tr("串流会话异常结束，请重试。"));
}

void NativeDesktop::cancelConnection(const QString &reason)
{
    if (sessionSupervisor) sessionSupervisor->closeMacStartup();
    if (pairingAttempt && pairingAttempt->exchange) {
        if (!pairingAttempt->cancellation)
            pairingAttempt->cancellation = reason;
        pairingClient->cancel(pairingAttempt->exchange);
        return;
    }
    sessionWindow.close({});
    sessionWindow.closeUnlockDialog();
    companion_.reset();
    endRouteQuality();
    const auto prior = std::exchange(connection, std::nullopt);
    if (!prior)
        return;
    if (!reason.isEmpty()) diagnostics.stream("Connection", "Failed");
    connectionStatusRetry.stop();
    clientGrantRenewal.stop();
    localPresence->setSessionActive(bool(devicePower));
    if (prior->startupRace)
        prior->startupRace->deleteLater();
    if (prior->probe)
        localPresence->routeClient().cancel(prior->probe);
    cancelTrustCheck();
    sessionSupervisor->cancel(prior->attempt);
    reportConnection(reason, !reason.isEmpty());
    releaseWallpaperPreview();
    if (prior->launched || prior->streamingConfirmed || prior->pairingAttempted)
        wallpaperWake.start(0);
    schedulePublicIpv6Probe();
}

void NativeDesktop::failRoute(const QString &reason, bool tryNext)
{
    if (!connection)
        return;
    if (!tryNext || !ownsConnection() || (connection->routes.isEmpty() && !canQueryPublicFallback())) {
        cancelConnection(reason);
        return;
    }
    cancelTrustCheck();
    connection->retryRoute = true;
    connection->failure = reason;
    if (!sessionSupervisor->cancel(connection->attempt))
        cancelConnection(reason);
}

void NativeDesktop::showConnectionProgress(const QString &message)
{
#ifdef Q_OS_MACOS
    sessionSupervisor->showMacProgress(message);
#else
    sessionWindow.showProgress(message);
#endif
}

void NativeDesktop::reportConnection(const QString &message, bool failed)
{
    snapshot.insert(QStringLiteral("connectionPending"), bool(connection));
    const bool progress = connection && !connection->launched && !failed && !message.isEmpty();
    if (progress)
        showConnectionProgress(message);
    snapshot.insert(QStringLiteral("refreshFeedback"), progress ? QString() : message);
    snapshot.insert(QStringLiteral("refreshFailed"), failed);
    snapshot.insert(QStringLiteral("deviceRefreshResult"), false);
    snapshot.insert(QStringLiteral("refreshRevision"), snapshot.value(QStringLiteral("refreshRevision")).toInt() + 1);
    emit stateChanged(snapshot);
}
