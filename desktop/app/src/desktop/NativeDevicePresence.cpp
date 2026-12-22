// SPDX-License-Identifier: GPL-3.0-only
#include "NativeDevicePresence.h"
#include "DesktopLog.h"
#include "discovery/KnownDevices.h"

#include <QHostInfo>
#include <QNetworkInterface>

#include <algorithm>
#include <utility>

namespace {
using namespace Aurora::Presence;
using namespace Aurora::Discovery;

Platform localPlatform()
{
#ifdef Q_OS_WIN
    return Platform::Windows;
#elif defined(Q_OS_MACOS)
    return Platform::MacOS;
#else
    return Platform::Unknown;
#endif
}

QList<LanSubnet> localLinks()
{
    QList<LanSubnet> result;
    for (const auto &link : QNetworkInterface::allInterfaces()) {
        if (!link.flags().testFlag(QNetworkInterface::IsUp) ||
            (link.type() != QNetworkInterface::Ethernet && link.type() != QNetworkInterface::Wifi))
            continue;
        for (const auto &entry : link.addressEntries()) {
            const LanSubnet subnet{entry.ip(), entry.netmask()};
            if (subnet.isUsable() && !result.contains(subnet))
                result.append(subnet);
        }
    }
    return result;
}

NetworkSnapshot networkFromStatus(const aurora::tailscale::Status &status)
{
    if (status.state != aurora::tailscale::BackendState::Connected || !status.account)
        return {};
    NetworkSnapshot result{status.localAddress, status.account->ownerId, status.account->nodeId, {}};
    for (const auto &peer : status.peers) {
        Device device;
        device.id = peer.nodeId;
        device.name = peer.name;
        device.platform = peer.platform;
        device.address = peer.address;
        device.alternateAddress = peer.alternateAddress;
        device.online = peer.online;
        result.devices.append(device);
    }
    return result;
}
}

NativeDevicePresence::NativeDevicePresence(const QString &directory, DesktopLog &log)
    : directory(directory), diagnostics(log)
{
    embeddedDeadline.setSingleShot(true);
    clock.start();
    arrivalTimer.setSingleShot(true);
    arrivalTimer.setTimerType(Qt::PreciseTimer);
    connect(&arrivalTimer, &QTimer::timeout, this, [this] { releaseArrivals(); });
    phoneRetry.setSingleShot(true);
    connect(&phoneRetry, &QTimer::timeout, this, &NativeDevicePresence::sendPhoneProbes);
    routeDeadline.setSingleShot(true);
    connect(&embeddedDeadline, &QTimer::timeout, this, &NativeDevicePresence::finishEmbeddedScan);
    connect(&routeDeadline, &QTimer::timeout, this, [this] {
        if (routeSurvey) routeSurvey->status = ServerInfo::Status::Timeout;
        finishRouteSurvey(true);
    });
    connect(&serverInfo, &ServerInfo::Client::batchFinished, this, &NativeDevicePresence::receiveRouteBatch);
}

void NativeDevicePresence::update(const aurora::tailscale::Status &status, bool embedded, bool scan)
{
    currentNetwork = networkFromStatus(status);
    if (!(account == status.account) || embeddedMode != embedded) {
        finishRouteSurvey(false);
        clearEmbeddedScan();
        account = status.account;
        embeddedMode = embedded;
        ++accountGeneration;
        cancelPeerScans();
        schedule = {};
        lanRequest = 0;
        sessionLanPeer.clear();
        lanDevices = {};
        tailnetDevices = {};
    }
    serverInfo.updateDiscovery(accountGeneration, currentNetwork, lanDevices.devices, tailnetDevices.devices, embeddedMode);
    if (!currentNetwork.isAuthenticated()) {
        schedule = {};
        cancelPeerScans();
        clearEmbeddedScan();
        if (transport) {
            transport->updateAccess({}, nullptr, accountGeneration);
            transport->stopResponding();
            diagnostics.presenceListener(false, false);
        }
        return;
    }

    if (!transport) {
        localIdentity = readOrCreatePresenceIdentity(directory);
        const Announcement announce{localIdentity, QHostInfo::localHostName(), localPlatform(), hosting};
        transport = std::make_unique<UdpPresenceTransport>(announce);
        connect(transport.get(), &UdpPresenceTransport::probeHandled, this,
            [this](const QByteArray &trace, bool allowed, bool built, bool sent, int error, bool hosting) {
                diagnostics.incomingProbe(trace, allowed, built, sent, error, hosting);
            });
        connect(transport.get(), &UdpPresenceTransport::peerInquiry, this, [this](const QString &id) {
            if (!embeddedMode) releaseArrivals(id);
        });
        connect(transport.get(), &UdpPresenceTransport::firstReply, this,
            [this](quint64 request, const Aurora::Presence::Response &reply) {
                if (sessionActive || !currentNetwork.isAuthenticated() || !sessionLanPeer.isEmpty()) return;
                const auto &a = reply.announcement;
                const PresentDevice first{a.id, reply.address, a.name, platformName(a.platform), a.hosting};
                if (request == lanRequest && lanDevices.devices.isEmpty()) {
                    lanDevices.devices.append(first);
                    emit changed();
                } else if (peerRequests.contains(request) && tailnetDevices.devices.isEmpty()) {
                    publishTailnetScan({first});
                }
            });
        connect(transport.get(), &UdpPresenceTransport::scanFinished, this, &NativeDevicePresence::receiveScan);
    }
    const auto links = localLinks();
    lanDevices.address = links.isEmpty() ? QHostAddress{} : links.first().address;
    tailnetDevices.known = readKnownDevices(directory, currentNetwork);
    transport->updateAccess(links, embedded ? nullptr : &status, accountGeneration);
    const auto listening = transport->startResponding();
    diagnostics.presenceListener(listening.ipv4, listening.ipv6);
    if (!scan || sessionActive)
        return;

    if (lanRequest)
        transport->cancelScan(lanRequest);
    diagnostics.beginPoll("devices.poll.lan");
    lanRequest = transport->probeLan();
    cancelPeerScans();
    if (!embedded) {
        clearEmbeddedScan();
        diagnostics.beginPoll("devices.poll.system");
        beginPeerScan();
    }
}

void NativeDevicePresence::cancelPeerScans()
{
    arrivalTimer.stop();
    phoneRetry.stop();
    phoneTargets.clear();
    if (transport) {
        for (auto request : std::as_const(peerRequests))
            transport->cancelScan(request);
        if (phoneRequest)
            transport->cancelScan(std::exchange(phoneRequest, 0));
    }
    peerRequests.clear();
    systemDevices.clear();
}

void NativeDevicePresence::beginPeerScan()
{
    const auto plan = schedule.update(currentNetwork.devices, clock.elapsed());
    if (schedule.waiting())
        arrivalTimer.start(schedule.remaining(clock.elapsed()));
    phoneDeadline.setRemainingTime(4000);
    for (const auto &phone : plan.phones)
        phoneTargets.enqueue({phone.id, tailnetAddresses(phone).first()});
    probeDesktops(plan.desktops);
    sendPhoneProbes();
}

void NativeDevicePresence::releaseArrivals(const QString &caller)
{
    if ((!arrivalTimer.isActive() && !caller.isEmpty()) || !schedule.waiting() ||
        sessionActive || !currentNetwork.isAuthenticated())
        return;
    const auto ready = schedule.release(currentNetwork.devices, clock.elapsed(), caller);
    if (schedule.waiting())
        arrivalTimer.start(schedule.remaining(clock.elapsed()));
    else
        arrivalTimer.stop();
    if (!ready.isEmpty() || (!schedule.waiting() && peerRequests.isEmpty()))
        probeDesktops(ready);
}

void NativeDevicePresence::probeDesktops(const QList<Device> &devices)
{
    if (embeddedMode) {
        for (const auto &peer : devices) {
            for (const auto &address : tailnetAddresses(peer))
                embeddedTargets.enqueue({peer.id, address});
        }
        sendEmbeddedProbes();
    } else if (!devices.isEmpty() || !schedule.waiting()) {
        QList<QHostAddress> targets;
        for (const auto &peer : devices)
            targets.append(tailnetAddresses(peer));
        peerRequests.insert(transport->probePeers(targets));
    }
}

// Phones do not host desktops. Send one startup inquiry on their preferred
// address, outside the desktop completion barrier and without UDP retries.
void NativeDevicePresence::sendPhoneProbes()
{
    if (phoneTargets.isEmpty() || sessionActive || !currentNetwork.isAuthenticated())
        return;
    if (!embeddedMode) {
        QList<QHostAddress> targets;
        while (!phoneTargets.isEmpty())
            targets.append(phoneTargets.dequeue().second);
        phoneRequest = transport->probePeers(targets, false);
        return;
    }
    if (!embeddedClient || phoneDeadline.hasExpired() || !(embeddedStatus.account == account))
        return;
    while (!phoneTargets.isEmpty()) {
        const auto target = phoneTargets.first();
        const auto probe = EmbeddedProbe::start(embeddedStatus, embeddedGeneration, target.second, localIdentity);
        if (probe && (!embeddedTargets.isEmpty() ||
            !embeddedClient->requestPresence(embeddedGeneration, target.first, target.second, probe->packet(), true))) {
            phoneRetry.start(35);
            return;
        }
        phoneTargets.dequeue();
    }
}

void NativeDevicePresence::scanEmbedded(aurora::tailscale::EmbeddedStatusClient &client,
                                        const aurora::tailscale::Status &status, quint64 generation)
{
    clearEmbeddedScan();
    if (sessionActive || !currentNetwork.isAuthenticated() || !embeddedMode || !status.account || !(status.account == account))
        return;
    if (localIdentity.isNull()) {
        diagnostics.embeddedDevices(aurora::tailscale::StatusError::Unavailable, 1, 0);
        return;
    }
    if (embeddedClient != &client) {
        disconnect(embeddedInquiries);
        disconnect(embeddedReplies);
        disconnect(embeddedOpens);
        embeddedClient = &client;
        embeddedInquiries = connect(&client, &aurora::tailscale::EmbeddedStatusClient::peerInquiry, this,
            [this](quint64 generation, const QString &peer) {
                if (embeddedMode && embeddedDeadline.isActive() && generation == embeddedGeneration)
                    releaseArrivals(peer);
            });
        embeddedOpens = connect(&client, &aurora::tailscale::EmbeddedStatusClient::openFinished,
                                this, &NativeDevicePresence::receiveProbeLease);
        embeddedReplies = connect(&client, &aurora::tailscale::EmbeddedStatusClient::presenceFinished, this,
            [this](quint64 replyGeneration, quint64 request, const aurora::tailscale::PresenceResult &result) {
                if (replyGeneration != embeddedGeneration || !embeddedDeadline.isActive())
                    return;
                const auto it = embeddedProbes.find(request);
                if (it == embeddedProbes.end())
                    return;
                if (result.error == aurora::tailscale::StatusError::None) {
                    const auto response = it.value().decodeResult(QString::fromLatin1(result.packet.toBase64()),
                                                                   embeddedStatus, embeddedGeneration);
                    if (!response) {
                        embeddedError = aurora::tailscale::StatusError::InvalidResponse;
                        ++embeddedFailures;
                    } else if (std::none_of(embeddedDevices.cbegin(), embeddedDevices.cend(),
                                                [&response](const PresentDevice &known) {
                                                    return known.address == response->address;
                                                })) {
                        const auto &item = response->announcement;
                        embeddedDevices.append({item.id, response->address, item.name, platformName(item.platform), item.hosting});
                    }
                } else {
                    embeddedError = result.error;
                    ++embeddedFailures;
                }
                embeddedProbes.erase(it);
                if (embeddedDevices.size() == 1 && tailnetDevices.devices.isEmpty() &&
                    !sessionActive && currentNetwork.isAuthenticated() && embeddedStatus.account == account &&
                    (!embeddedTargets.isEmpty() || !embeddedProbes.isEmpty() || schedule.waiting()))
                    publishTailnetScan(embeddedDevices);
                sendEmbeddedProbes();
            });
    }
    embeddedStatus = status;
    embeddedGeneration = generation;
    diagnostics.beginPoll("devices.poll.embedded");
    embeddedDeadline.start(4000);
    beginPeerScan();
}

void NativeDevicePresence::sendEmbeddedProbes()
{
    if (!embeddedClient || !embeddedDeadline.isActive())
        return;
    while (embeddedProbes.size() < 8 && !embeddedTargets.isEmpty()) {
        const auto target = embeddedTargets.dequeue();
        const auto probe = EmbeddedProbe::start(embeddedStatus, embeddedGeneration, target.second, localIdentity);
        if (!probe) {
            embeddedError = aurora::tailscale::StatusError::Unavailable;
            ++embeddedFailures;
            continue;
        }
        const auto request = embeddedClient->requestPresence(embeddedGeneration, target.first, target.second, probe->packet());
        if (!request) {
            embeddedTargets.prepend(target);
            QTimer::singleShot(35, this, &NativeDevicePresence::sendEmbeddedProbes);
            return;
        }
        embeddedProbes.insert(request, *probe);
    }
    if (embeddedTargets.isEmpty() && embeddedProbes.isEmpty() && !schedule.waiting())
        finishEmbeddedScan();
}

void NativeDevicePresence::finishEmbeddedScan()
{
    if (!embeddedTargets.isEmpty() || !embeddedProbes.isEmpty()) {
        embeddedError = aurora::tailscale::StatusError::Timeout;
        embeddedFailures += embeddedTargets.size() + embeddedProbes.size();
    }
    diagnostics.embeddedDevices(embeddedError, embeddedFailures, embeddedDevices.size());
    if (embeddedStatus.account == account && currentNetwork.isAuthenticated())
        publishTailnetScan(std::move(embeddedDevices));
    clearEmbeddedScan();
    startRouteSurvey();
}

void NativeDevicePresence::publishTailnetScan(QList<PresentDevice> devices)
{
    // Both transports resolve live primary/alternate replies against the same
    // account inventory. Peer status only determines which addresses to probe.
    tailnetDevices.devices = std::move(devices);
    tailnetDevices.known = rememberKnownDevices(directory, currentNetwork, tailnetDevices.devices);
    emit changed();
}

void NativeDevicePresence::clearEmbeddedScan()
{
    embeddedError = aurora::tailscale::StatusError::None;
    embeddedFailures = 0;
    embeddedDeadline.stop();
    arrivalTimer.stop();
    embeddedProbes.clear();
    embeddedTargets.clear();
    embeddedDevices.clear();
}

void NativeDevicePresence::setHosting(bool ready)
{
    hosting = ready;
    if (transport)
        transport->updateAnnouncement(QHostInfo::localHostName(), localPlatform(), hosting);
}

void NativeDevicePresence::setSessionActive(bool active)
{
    sessionActive = active;
    if (!active) {
        cancelSessionLanProbe(lanRequest);
        return;
    }
    sessionLanPeer.clear();
    if (transport) {
        if (const auto request = std::exchange(lanRequest, 0))
            transport->cancelScan(request);
    }
    cancelPeerScans();
    clearEmbeddedScan();
    finishRouteSurvey(false);
}

quint64 NativeDevicePresence::probeSessionLan(const QString &peerId)
{
    if (!sessionActive || !transport || lanRequest || !currentNetwork.isAuthenticated() ||
        tailnetDevices.known.value(peerId).isNull())
        return 0;
    sessionLanPeer = peerId;
    return lanRequest = transport->probeLan();
}

void NativeDevicePresence::cancelSessionLanProbe(quint64 request)
{
    if (!request || request != lanRequest || sessionLanPeer.isEmpty())
        return;
    lanRequest = 0;
    sessionLanPeer.clear();
    transport->cancelScan(request);
}

QByteArray NativeDevicePresence::announcementPacket(bool canHost) const
{
    return announcementTemplate({localIdentity, QHostInfo::localHostName(), localPlatform(), canHost});
}

void NativeDevicePresence::receiveScan(quint64 request, const Aurora::Presence::ScanResult &result)
{
    const bool lan = request == lanRequest;
    if (request == phoneRequest) {
        phoneRequest = 0;
        return;
    }
    if (!lan && !peerRequests.remove(request))
        return;
    if (lan) lanRequest = 0;
    const auto activePeer = lan ? std::exchange(sessionLanPeer, {}) : QString{};
    if (activePeer.isEmpty())
        diagnostics.devices(lan, result.status, result.replies.size());
    if (result.status != ScanStatus::Complete || !currentNetwork.isAuthenticated()) {
        if (!activePeer.isEmpty())
            emit sessionLanProbed(request, {});
        return;
    }

    QList<PresentDevice> replies;
    replies.reserve(result.replies.size());
    for (const auto &reply : result.replies) {
        const auto &device = reply.announcement;
        replies.append({device.id, reply.address, device.name, platformName(device.platform), device.hosting});
    }
    if (!lan) {
        systemDevices.append(replies);
        if (!peerRequests.isEmpty() || arrivalTimer.isActive())
            return;
        publishTailnetScan(std::exchange(systemDevices, {}));
        startRouteSurvey();
        return;
    }
    lanDevices.devices = std::move(replies);
    const auto &devices = lanDevices.devices;
    if (!activePeer.isEmpty()) {
        // Keep the normal catalog survey suspended while streaming. The reply is only a
        // route hint. The playback coordinator must still prove the exact endpoint over TLS.
        serverInfo.updateDiscovery(accountGeneration, currentNetwork, devices, tailnetDevices.devices, embeddedMode);
        emit sessionLanProbed(request, nearbyHostAddresses(currentNetwork, tailnetDevices.known, activePeer, devices));
        return;
    }
    emit changed();
    startRouteSurvey();
}

void NativeDevicePresence::startRouteSurvey()
{
    if (sessionActive || !currentNetwork.isAuthenticated() || lanRequest || !peerRequests.isEmpty() || arrivalTimer.isActive() ||
        embeddedDeadline.isActive() || routeSurvey)
        return;
    serverInfo.updateDiscovery(accountGeneration, currentNetwork, lanDevices.devices, tailnetDevices.devices, embeddedMode);
    diagnostics.beginPoll("devices.routes");
    routeSurvey.emplace();
    for (const auto &device : lanDevices.devices) {
        if (device.hosting)
            routeSurvey->candidates.append({device.address, {}});
    }
    for (const auto &device : tailnetDevices.devices) {
        if (!device.hosting)
            continue;
        if (!embeddedMode)
            routeSurvey->candidates.append({device.address, {}});
        else if (device.address.protocol() == QAbstractSocket::IPv4Protocol) {
            if (const auto *peer = findTailnetPeer(&currentNetwork, device.address))
                routeSurvey->targets.enqueue({peer->id, device.address});
        }
    }
    routeDeadline.start(4000);
    if (!routeSurvey->candidates.isEmpty()) {
        routeSurvey->batch = serverInfo.probeBatch(routeSurvey->candidates, routeSurvey->targets.isEmpty() ? 4000 : 1600);
        if (!routeSurvey->batch) routeSurvey->status = ServerInfo::Status::Unavailable;
        routeSurvey->candidates.clear();
    }
    continueRouteSurvey();
}

void NativeDevicePresence::continueRouteSurvey()
{
    if (!routeSurvey || routeSurvey->opening || routeSurvey->batch)
        return;
    if (!routeSurvey->candidates.isEmpty() && (routeSurvey->candidates.size() >= 8 || routeSurvey->targets.isEmpty())) {
        routeSurvey->batch = serverInfo.probeBatch(routeSurvey->candidates, qMax(1, routeDeadline.remainingTime()));
        routeSurvey->candidates.clear();
        if (!routeSurvey->batch) {
            routeSurvey->status = ServerInfo::Status::Unavailable;
            finishRouteSurvey(true);
        }
        return;
    }
    if (!embeddedClient || routeSurvey->targets.isEmpty()) {
        finishRouteSurvey(true);
        return;
    }
    const auto next = routeSurvey->targets.first();
    const auto opening = embeddedClient->requestOpen(embeddedGeneration, next.first, next.second);
    if (opening) {
        routeSurvey->opening = opening;
        routeSurvey->openingAddress = next.second;
        routeSurvey->targets.dequeue();
    } else {
        QTimer::singleShot(40, this, &NativeDevicePresence::continueRouteSurvey);
    }
}

void NativeDevicePresence::receiveProbeLease(quint64 generation, quint64 request,
                                             const aurora::tailscale::OpenResult &result)
{
    if (!routeSurvey || routeSurvey->opening != request)
        return;
    routeSurvey->opening = 0;
    if (generation != embeddedGeneration) {
        finishRouteSurvey(false);
        return;
    }
    if (result.lease && result.lease->isValid()) {
        routeSurvey->leases.append(result.lease);
        routeSurvey->candidates.append({routeSurvey->openingAddress,
                                           Endpoint{result.lease->address(), result.lease->port()}});
    } else {
        routeSurvey->status = result.error == aurora::tailscale::StatusError::Timeout
            ? ServerInfo::Status::Timeout : ServerInfo::Status::Unavailable;
    }
    continueRouteSurvey();
}

void NativeDevicePresence::receiveRouteBatch(quint64 request, const ServerInfo::BatchResult &result)
{
    if (!routeSurvey || routeSurvey->batch != request)
        return;
    routeSurvey->batch = 0;
    routeSurvey->leases.clear();
    if (result.status != ServerInfo::Status::Complete) routeSurvey->status = result.status;
    if (result.status == ServerInfo::Status::AccessChanged) {
        finishRouteSurvey(false);
        return;
    }
    for (const auto &route : result.hosts) {
        const auto address = route.endpoint.address;
        const bool onLan = !route.viaEmbeddedTailnet &&
            std::any_of(lanDevices.devices.cbegin(), lanDevices.devices.cend(), [&address](const PresentDevice &item) {
                return item.address == address;
            });
        (onLan ? routeSurvey->lan : routeSurvey->tailnet).append(route);
    }
    continueRouteSurvey();
}

void NativeDevicePresence::finishRouteSurvey(bool keep)
{
    if (!routeSurvey)
        return;
    auto survey = std::exchange(routeSurvey, std::nullopt);
    routeDeadline.stop();
    if (survey->opening && embeddedClient)
        embeddedClient->cancelOpen(survey->opening);
    if (survey->batch)
        serverInfo.cancel(survey->batch);
    if (keep) {
        diagnostics.routes(survey->status, survey->lan.size() + survey->tailnet.size());
        lanDevices.hosts = std::move(survey->lan);
        tailnetDevices.hosts = std::move(survey->tailnet);
        emit changed();
    }
}
