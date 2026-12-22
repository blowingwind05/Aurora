// SPDX-License-Identifier: GPL-3.0-only
#include "NativeDesktop.h"
#include "ui/StreamSessionWindow.h"
#include "StreamIdentity.h"
#include "pairing/PairingWire.h"
#include "aurora_identity.h"

#include <algorithm>
#include <utility>

namespace {
using Aurora::Discovery::StreamHost;
using Aurora::Pairing::RequestKind;
using Aurora::Pairing::Client::TailnetExchange;
using GrantStatus = Aurora::Pairing::Client::Status;

const char *exchangeName(RequestKind kind)
{
    switch (kind) {
    case RequestKind::HostRoutes: return "HostRoutes";
    case RequestKind::ClientGrant: return "ClientGrant";
    case RequestKind::HostIdentity: return "HostIdentity";
    case RequestKind::Pair: return "Pair";
    }
    return "Unknown";
}

const char *pairingStatus(GrantStatus status)
{
    switch (status) {
    case GrantStatus::Paired: return "Paired";
    case GrantStatus::Cancelled: return "Cancelled";
    case GrantStatus::AuthorizationChanged: return "AuthorizationChanged";
    case GrantStatus::LeaseClosed: return "LeaseClosed";
    case GrantStatus::TransportError: return "TransportError";
    case GrantStatus::BridgeTimeout: return "BridgeTimeout";
    case GrantStatus::OfferTimeout: return "OfferTimeout";
    case GrantStatus::Timeout: return "Timeout";
    case GrantStatus::Rejected: return "Rejected";
    case GrantStatus::InvalidOffer: return "InvalidOffer";
    case GrantStatus::RuntimeFailed: return "RuntimeFailed";
    case GrantStatus::TrustMissing: return "TrustMissing";
    case GrantStatus::TrustFailed: return "TrustFailed";
    case GrantStatus::HostIdentityVerified: return "HostIdentityVerified";
    case GrantStatus::ClientGranted: return "ClientGranted";
    case GrantStatus::GrantUnsupported: return "GrantUnsupported";
    case GrantStatus::GrantUnavailable: return "GrantUnavailable";
    }
    return "Unknown";
}
}

void NativeDesktop::initializePairingClient()
{
    pairingClient = std::make_unique<TailnetExchange>(tailnet.get());
    connect(pairingClient.get(), &TailnetExchange::timing, this,
        [this](quint64 id, int attempt, int kind, bool embedded, int status, qint64 channel,
               qint64 offer, qint64 reply, qint64 elapsed, qint64 total, int retry) {
            diagnostics.exchange(id, attempt, exchangeName(RequestKind(kind)), embedded,
                status < 0 ? "started" : pairingStatus(GrantStatus(status)), status,
                channel, offer, reply, elapsed, total, retry);
        });
    connect(pairingClient.get(), &TailnetExchange::finished, this, &NativeDesktop::pairingFinished);
    publicIpv6Client = std::make_unique<TailnetExchange>(tailnet.get());
    publicIpv6ProbeTimer.setSingleShot(true);
    connect(&publicIpv6ProbeTimer, &QTimer::timeout, this, &NativeDesktop::probePublicIpv6);
    connect(publicIpv6Client.get(), &TailnetExchange::finished, this,
            [this](quint64 exchange, const Aurora::Pairing::Client::Result &result) {
        if (!publicIpv6Probe || publicIpv6Probe->exchange != exchange)
            return;
        const auto probe = std::exchange(publicIpv6Probe, std::nullopt);
        if (canProbePublicIpv6()) {
            checkedPublicIpv6Peers.insert(probe->peerId,
                {probe->tailnetAddress, QDeadlineTimer(AURORA_ROUTE_RECHECK_MS)});
            if (result.status == GrantStatus::HostIdentityVerified) {
                auto &check = checkedPublicIpv6Peers[probe->peerId];
                check.hostPin = result.pinnedSha256;
                check.grantInstance = result.grantInstance;
                rememberPublicIpv6(probe->peerId, result.publicIpv6);
            }
        }
        schedulePublicIpv6Probe();
    });
    clientGrantRenewal.setSingleShot(true);
    connect(&clientGrantRenewal, &QTimer::timeout, this, &NativeDesktop::renewClientGrant);
}

bool NativeDesktop::canProbePublicIpv6() const
{
    return publicIpv6Client && localPresence && !connection && !exitAfterSession && !tailnetBusy &&
        !manualRefresh && !tailnetSwitch && !tailnetVerification && !tailnetConfirmation &&
        tailnetStatus.state == aurora::tailscale::BackendState::Connected && catalogAccount &&
        catalogAccount == tailnetStatus.account &&
        sessionSupervisor->phase() == Aurora::Session::SessionSupervisor::Phase::Idle;
}

void NativeDesktop::schedulePublicIpv6Probe()
{
    if (!publicIpv6Probe && !publicIpv6ProbeTimer.isActive() && canProbePublicIpv6())
        publicIpv6ProbeTimer.start(0);
}

void NativeDesktop::probePublicIpv6()
{
    if (publicIpv6Probe || !canProbePublicIpv6())
        return;

    const auto &network = localPresence->network();
    const auto devices = Aurora::Discovery::visibleDevices(&network, &localPresence->lan(), &localPresence->tailnet());
    for (const auto &device : devices) {
        if (!device.online || !device.tailnet)
            continue;
        const auto &address = device.tailnet->endpoint.address;
        const auto checked = checkedPublicIpv6Peers.constFind(device.id);
        if (checked != checkedPublicIpv6Peers.cend() && checked->tailnetAddress == address &&
            !checked->nextCheck.hasExpired())
            continue;
        const auto *peer = Aurora::Discovery::findTailnetPeer(&network, address);
        if (!peer || peer->id != device.id)
            continue;

        Aurora::Pairing::Client::Request request;
        request.epoch = tailnetGeneration;
        request.peerId = device.id;
        request.verifiedHost = *device.tailnet;
        request.leaseLifetime = this;
        request.kind = RequestKind::HostRoutes;
        const auto generation = tailnetGeneration;
        const auto exchange = publicIpv6Client->start(std::move(request), network, *catalogAccount, embeddedSelected,
            [this, generation] { return canProbePublicIpv6() && generation == tailnetGeneration; });
        if (exchange) {
            publicIpv6Probe = PublicIpv6Probe{exchange, device.id, address};
            return;
        }
    }
}

void NativeDesktop::cancelPublicIpv6Probe()
{
    publicIpv6ProbeTimer.stop();
    if (const auto probe = std::exchange(publicIpv6Probe, std::nullopt))
        publicIpv6Client->cancel(probe->exchange);
}

void NativeDesktop::resetPublicIpv6()
{
    cancelPublicIpv6Probe();
    publicIpv6Addresses.clear();
    checkedPublicIpv6Peers.clear();
}

void NativeDesktop::rememberPublicIpv6(const QString &peerId, const QList<QHostAddress> &addresses)
{
    const auto address = std::find_if(addresses.cbegin(), addresses.cend(), Aurora::Pairing::globalIpv6);
    if (address == addresses.cend()) {
        if (!publicIpv6Addresses.remove(peerId)) return;
    } else {
        if (publicIpv6Addresses.value(peerId) == *address) return;
        publicIpv6Addresses.insert(peerId, *address);
    }
    updateDeviceCatalog(tailnetStatus);
    emit stateChanged(snapshot);
}

void NativeDesktop::updatePublicRoutes(const Aurora::Pairing::Client::Result &result)
{
    if (!connection || !connection->selected || result.pinnedSha256 != connection->certificateSha256)
        return;
    const auto &selected = *connection->selected;
    QList<StreamHost> routes;
    for (const auto &address : result.publicIpv6) {
        // Keep the active address for later comparisons after a route change.
        if (Aurora::Pairing::globalIpv6(address))
            routes.append({{address, Aurora::Discovery::BundledSunshinePort},
                selected.id, selected.name, false, false, false, false, true});
    }
    const bool changed = !std::equal(routes.cbegin(), routes.cend(),
        connection->publicRoutes.cbegin(), connection->publicRoutes.cend(),
        [](const StreamHost &a, const StreamHost &b) { return a.endpoint.address == b.endpoint.address; });
    if (changed) {
        connection->publicRetryAfter.clear();
        // A comparison still in progress owns a copy of the old candidates.
        if (routeQuality && routeQuality->mode == RouteCheckMode::Playing)
            endRouteQuality();
    }
    if (!result.grantInstance.isEmpty() && result.status == GrantStatus::ClientGranted) {
        const auto address = connection->tailnetFallback ? connection->tailnetFallback->endpoint.address : QHostAddress{};
        checkedPublicIpv6Peers.insert(connection->peerId, {address, QDeadlineTimer(AURORA_ROUTE_RECHECK_MS),
                                                          result.pinnedSha256, result.grantInstance});
    }
    connection->publicCertificateSha256 = result.pinnedSha256;
    connection->publicRoutes = std::move(routes);
    rememberPublicIpv6(connection->peerId, result.publicIpv6);
}

bool NativeDesktop::canPairOverRoute(const StreamHost &route) const
{
    if (route.viaEmbeddedTailnet != connection->embedded)
        return false;
    const auto *peer = Aurora::Discovery::findTailnetPeer(&localPresence->network(), route.endpoint.address);
    return peer && peer->id == connection->peerId;
}

bool NativeDesktop::beginPairing()
{
    if (!ownsConnection() || connection->pairingAttempted || connection->clientGrantRequired ||
        clientGrantCache.knowsPeer(connection->peerId) ||
        tailnetConfirmation || tailnetVerification || !connection->selected || !connection->prepared)
        return false;

    if (!canPairOverRoute(*connection->selected)) {
        const auto tailnetRoute = std::find_if(connection->routes.cbegin(), connection->routes.cend(), [this](const StreamHost &route) {
            return canPairOverRoute(route) && Aurora::Discovery::sameHostIdentity(route.id, connection->selected->id);
        });
        if (tailnetRoute != connection->routes.cend())
            connection->preferAfterPairing = connection->selected;
        return false;
    }

    const auto &prepared = *connection->prepared;
    if (prepared.generation != tailnetGeneration || prepared.route.viaEmbeddedTailnet != connection->embedded)
        return false;
    return beginTailscaleExchange(connection->selected->endpoint.address, RequestKind::Pair);
}

bool NativeDesktop::beginHostIdentity(RequestKind kind)
{
    if (!ownsConnection() || tailnetConfirmation || tailnetVerification)
        return false;
    if (kind == RequestKind::HostRoutes && !connection->lookingForPublicFallback && connection->prepared &&
        connection->prepared->verifiesHostIdentity && (!connection->clientGranted || connection->recoveringRoute) &&
        (connection->clientGrantRequired || clientGrantCache.knowsPeer(connection->peerId)) &&
        (connection->recoveringRoute || !clientGrantCache.hasRecentGrant(connection->peerId))) {
        kind = RequestKind::ClientGrant;
    }
    const bool discoveryOnly = (kind == RequestKind::HostRoutes && connection->lookingForPublicFallback) ||
        (kind != RequestKind::Pair && connection->recoveringRoute);
    if (!discoveryOnly && (!connection->prepared || connection->prepared->generation != tailnetGeneration ||
                           !connection->prepared->verifiesHostIdentity))
        return false;

    const auto &network = localPresence->network();
    const auto peer = std::find_if(network.devices.cbegin(), network.devices.cend(),
        [this](const auto &device) { return device.id == connection->peerId; });
    if (peer == network.devices.cend())
        return false;

    const auto addresses = Aurora::Discovery::tailnetAddresses(*peer);
    for (const auto &address : addresses) {
        if ((!connection->embedded || address.protocol() == QAbstractSocket::IPv4Protocol) &&
            Aurora::Discovery::findTailnetPeer(&network, address) == &*peer) {
            return beginTailscaleExchange(address, kind);
        }
    }
    return false;
}

void NativeDesktop::renewClientGrant()
{
    if (!ownsConnection() || !connection->clientGranted ||
        sessionSupervisor->phase() != Aurora::Session::SessionSupervisor::Phase::Streaming)
        return;
    if (connection->pendingRouteSwitch || !beginHostIdentity(RequestKind::ClientGrant))
        scheduleClientGrantRenewal(aurora_grant_delay_ms(false, 0));
}

void NativeDesktop::scheduleClientGrantRenewal(int delayMs)
{
    if (!connection)
        return;
    connection->clientGrantDue.setRemainingTime(delayMs);
    clientGrantRenewal.start(delayMs);
}

bool NativeDesktop::beginTailscaleExchange(const QHostAddress &peerAddress, RequestKind kind)
{
    if (pairingAttempt || !ownsConnection() || !connection->selected)
        return false;

    const bool discoveryOnly = (kind == RequestKind::HostRoutes && connection->lookingForPublicFallback) ||
        (kind != RequestKind::Pair && connection->recoveringRoute);
    if (!discoveryOnly && !connection->prepared)
        return false;
    const auto generation = discoveryOnly ? tailnetGeneration : connection->prepared->generation;

    Aurora::Pairing::Client::Request request;
    request.epoch = generation;
    request.peerId = connection->peerId;
    request.verifiedHost = *connection->selected;
    request.verifiedHost.endpoint.address = peerAddress;
    request.leaseLifetime = sessionSupervisor.get();
    request.kind = kind;
    if (connection->prepared) {
        request.leasedRoute = connection->prepared->route;
        request.streamProgram = connection->prepared->executable;
        if (kind == RequestKind::ClientGrant) {
            request.leasedRoute.certificateSha256 = connection->certificateSha256.isEmpty()
                ? clientGrantCache.hostFingerprint(connection->peerId) : connection->certificateSha256;
        }
    }

    const auto session = connection->attempt;
    const bool retryStartup = !discoveryOnly && !connection->launched;
    const auto exchange = pairingClient->start(std::move(request), localPresence->network(),
        connection->account, connection->embedded,
        [this, generation, session] {
            return ownsConnection() && tailnetGeneration == generation && connection->attempt == session;
        }, retryStartup);
    if (!exchange)
        return false;

    if (kind == RequestKind::Pair)
        connection->pairingAttempted = true;
    const bool renewal = kind == RequestKind::ClientGrant &&
        sessionSupervisor->phase() == Aurora::Session::SessionSupervisor::Phase::Streaming;
    pairingAttempt.emplace(PairingAttempt{generation, kind, exchange, {}, renewal});
    if (!renewal)
        sessionWindow.showProgress(tr("正在验证设备…"));
    return true;
}

void NativeDesktop::pairingFinished(quint64 request, const Aurora::Pairing::Client::Result &result)
{
    if (!pairingAttempt || request != pairingAttempt->exchange)
        return;
    pairingAttempt->exchange = 0;
    const auto cancellation = pairingAttempt->cancellation;
    const auto kind = pairingAttempt->kind;
    const bool renewal = pairingAttempt->renewingGrant;
    if (renewal) diagnostics.stream("RenewGrant", pairingStatus(result.status), int(result.status));
    const auto interrupted = std::move(pairingAttempt->interruptedPlayback);
    const bool current = ownsConnection() && pairingAttempt->generation == tailnetGeneration;
    pairingAttempt.reset();
    if (cancellation) {
        cancelConnection(*cancellation);
        if (exitAfterSession)
            requestExit();
        return;
    }
    if (!current || result.status == GrantStatus::AuthorizationChanged) {
        cancelConnection(tr("Tailscale 身份核验已中止，请重试。"));
        return;
    }
    if (interrupted) {
        sessionFinished(connection->attempt, tailnetGeneration, *interrupted);
        return;
    }
    if (renewal) {
        const bool granted = result.status == GrantStatus::ClientGranted && result.pinnedSha256 == connection->certificateSha256;
        scheduleClientGrantRenewal(aurora_grant_delay_ms(granted, 0));
        if (granted) {
            clientGrantCache.remember(connection->peerId, result.pinnedSha256, result.grantInstance,
                result.clientCertificateSha256, connection->clientGrantDue);
            updatePublicRoutes(result);
        } else if (result.status == GrantStatus::Rejected) {
            clientGrantCache.forgetGrant(connection->peerId);
        }
        updateRouteQuality();
        return;
    }
    if (kind != RequestKind::Pair) {
        const bool grant = kind == RequestKind::ClientGrant;
        if (result.status != (grant ? GrantStatus::ClientGranted : GrantStatus::HostIdentityVerified) ||
            result.pinnedSha256.size() != Aurora::Pairing::HostCertificateSha256Size) {
            if (grant) {
                switch (result.status) {
                case GrantStatus::Rejected:
                    clientGrantCache.forgetGrant(connection->peerId);
                    cancelConnection(tr("被控端未授予当前设备串流权限。"));
                    break;
                case GrantStatus::TrustFailed:
                    cancelConnection(tr("被控端证书与已确认的证书不一致，串流已停止。"));
                    break;
                case GrantStatus::RuntimeFailed:
                    cancelConnection(tr("内置串流组件无法生成客户端授权证明。"));
                    break;
                case GrantStatus::GrantUnsupported:
                    if (!connection->clientGrantRequired && !clientGrantCache.knowsPeer(connection->peerId) &&
                        !connection->requestedHostRoutes && !connection->recoveringRoute) {
                        connection->requestedHostRoutes = true;
                        if (beginHostIdentity(RequestKind::HostIdentity))
                            return;
                    }
                    cancelConnection(tr("被控端不支持此客户端授权。"));
                    break;
                default:
                    cancelConnection(tr("暂时无法完成被控端串流授权，请稍后重试。"));
                    break;
                }
                return;
            }
            if (connection->recoveringRoute) {
                if (kind == RequestKind::HostRoutes && beginHostIdentity(RequestKind::HostIdentity))
                    return;
                cancelConnection(tr("无法通过 Tailscale 重新确认被控端，串流未恢复。"));
                return;
            }
            if (connection->lookingForPublicFallback) {
                cancelConnection(tr("Tailscale 串流路径不可用，未取得已验证的公网 IPv6 候选。"));
                return;
            }
            if (kind == RequestKind::HostRoutes) {
                if (clientGrantCache.knowsPeer(connection->peerId)) {
                    cancelConnection(tr("暂时无法通过 Tailscale 核对被控端串流授权。"));
                    return;
                }
                if (canPairOverRoute(*connection->selected)) {
                    verifyStreamTrust();
                    return;
                }
                if (beginHostIdentity(RequestKind::HostIdentity))
                    return;
            }
            failRoute(tr("无法通过 Tailscale 确认被控端证书。"), true);
            return;
        }
        if (!connection->resumeCertificateSha256.isEmpty() &&
            connection->resumeCertificateSha256 != result.pinnedSha256) {
            failRoute(tr("被控端证书已变化，无法恢复串流。"), false);
            return;
        }
        connection->certificateSha256 = result.pinnedSha256;
        if (result.supportsClientGrant) {
            connection->clientGrantRequired = true;
            clientGrantCache.noteSupport(connection->peerId, result.pinnedSha256);
        }
        if (grant) {
            connection->clientGranted = true;
            scheduleClientGrantRenewal(aurora_grant_delay_ms(true, 0));
            clientGrantCache.remember(connection->peerId, result.pinnedSha256, result.grantInstance,
                result.clientCertificateSha256, connection->clientGrantDue);
        } else if (result.supportsClientGrant && connection->prepared && !connection->clientGranted) {
            const auto renewal = clientGrantCache.reuse(connection->peerId, result.pinnedSha256, result.grantInstance,
                Aurora::Stream::readClientFingerprint(connection->prepared->executable));
            if (renewal) {
                connection->clientGranted = true;
                connection->clientGrantDue = *renewal;
            }
        }
        if (kind == RequestKind::HostRoutes || grant) {
            connection->requestedHostRoutes = true;
            updatePublicRoutes(result);
            if (!ownsConnection()) return;
        }
        if (connection->recoveringRoute) {
            beginRecoveryRouteQuality();
        } else if (connection->lookingForPublicFallback) {
            connection->lookingForPublicFallback = false;
            for (const auto &route : connection->publicRoutes)
                connection->routes.enqueue(route);
            if (connection->routes.isEmpty()) {
                cancelConnection(tr("未发现已认证的公网 IPv6 候选。"));
                return;
            }
            prepareNextRoute();
        } else {
            verifyStreamTrust();
        }
        return;
    }
    if (result.status != Aurora::Pairing::Client::Status::Paired) {
        cancelConnection(tr("未完成自动配对。请检查被控端是否运行 Aurora 并允许同账号设备连接。"));
        return;
    }
    if (connection->preferAfterPairing) {
        connection->routes.prepend(*connection->selected);
        connection->routes.prepend(*std::exchange(connection->preferAfterPairing, std::nullopt));
        failRoute(tr("正在重新检查局域网连接…"), true);
        return;
    }
    launchPreparedSession();
}
