// SPDX-License-Identifier: GPL-3.0-only
#include "NativeDevicePresence.h"
#include "DesktopLog.h"
#include "discovery/KnownDevices.h"

#include <QCoreApplication>
#include <QTemporaryDir>
#include <cstdio>
#include <stdexcept>

using namespace Aurora::Discovery;
using namespace Aurora::Presence;
using namespace aurora::tailscale;

#define CHECK(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (false)

// Deliver synthetic replies synchronously before Qt starts the queued UDP
// or TCP operations. No live account, listener, broadcasts or host needed.
class NativeDevicePresenceFixtures
{
    QTemporaryDir root;
    DesktopLog log;
    NativeDevicePresence presence{root.path(), log};
    const QUuid guid = QUuid::createUuid();
    const QHostAddress nearAddress{"192.168.23.20"};
    const QHostAddress remoteAddress{"100.64.1.2"};
    const Response reply{nearAddress, {guid, "untrusted announcement", Platform::Windows, true}};
    const StreamHost route{{nearAddress, BundledSunshinePort}, "host-id", "host"};
    const bool embedded;
    Status status;
    quint64 scan = 0;

    QList<Device> visible() const
    {
        return visibleDevices(&presence.network(), &presence.lan(), &presence.tailnet());
    }

    void first()
    {
        presence.lanScanner->firstReply(scan, reply);
    }

    void finish()
    {
        presence.lanScanner->cancelScan(scan);
        presence.lanScanner->scanFinished(scan, {ScanStatus::Complete, {reply}});
    }

    void checkRevalidation()
    {
        // An allowed route holds the revalidation slot until cancelled.
        // A rejected target completes immediately and frees it.
        auto &client = presence.routeClient();
        const auto request = client.revalidate(route);
        CHECK(request && !client.revalidate(route));
        client.cancel(request);
    }

    void confirmRoute()
    {
        const auto batch = presence.lanBatch;
        CHECK(batch);
        presence.lanInfo.cancel(batch);
        presence.lanInfo.batchFinished(batch, {ServerInfo::Status::Complete, {route}});
    }

public:
    explicit NativeDevicePresenceFixtures(bool useEmbedded) : embedded(useEmbedded)
    {
        CHECK(root.isValid());
        status.state = BackendState::Connected;
        status.account = AccountIdentity{123, "local", "tailnet"};
        status.localAddress = QHostAddress("100.64.1.1");
        status.peers.append(Peer{"peer", "Account desktop", "windows", remoteAddress, {}, true});
        Device peer;
        peer.id = "peer";
        peer.address = remoteAddress;
        rememberKnownDevices(root.path(), {status.localAddress, 123, "local", {peer}},
                             {{guid, remoteAddress, "desktop", "windows", true}});
        presence.warmupLan(embedded);
        scan = presence.catalogRequest;
        CHECK(scan && !presence.transport && !presence.scanning());
        presence.transport = std::make_unique<UdpPresenceTransport>(
            Announcement{presence.localIdentity, {}, Platform::Windows, false}, UdpBindings{{}, {}});
    }

    void forgetAndRediscover()
    {
        presence.update(status, embedded, false);
        CHECK(visible().size() == 1 && !visible().first().online);
        CHECK(!presence.forgetOfflineDevice("not-a-device"));
        const auto late = quint64(101);
        presence.peerRequests.insert(late);
        CHECK(presence.forgetOfflineDevice("peer"));
        presence.receiveScan(late, {ScanStatus::Complete, {{remoteAddress, reply.announcement}}});
        presence.update(status, embedded, false);
        CHECK(visible().isEmpty());
        CHECK(readKnownDevices(root.path(), presence.network()).isEmpty());
        presence.publishTailnetScan({{guid, remoteAddress, "desktop", "windows", true}});
        CHECK(visible().size() == 1 && visible().first().online);
        CHECK(!presence.forgetOfflineDevice("peer"));
        CHECK(readKnownDevices(root.path(), presence.network()).value("peer") == guid);
    }

    void beforeStatus()
    {
        first();
        finish();
        presence.update(Status{BackendState::Starting}, embedded, true);
        CHECK(visible().isEmpty() && presence.lan().devices.isEmpty() && !presence.lanBatch);
        presence.update(status, embedded, true);
        CHECK(!presence.catalogRequest && visible().size() == 1);
        CHECK(visible().first().name == "Account desktop" && visible().first().online);
        CHECK(!visible().first().canConnect());
        if (embedded) presence.embeddedDeadline.start(4000);
        confirmRoute();
        CHECK(presence.scanning() && visible().first().canConnect());
        CHECK(visible().first().lan->id == route.id);
        checkRevalidation();
        presence.setSessionActive(true);
        CHECK(visible().first().canConnect() && !presence.scanning());
    }

    void afterStatus()
    {
        presence.update(status, embedded, true);
        CHECK(presence.catalogRequest == scan && !presence.lanBatch);
        first();
        confirmRoute();
        CHECK(visible().first().canConnect());
        finish();
        CHECK(!presence.lanBatch && visible().first().canConnect());
        checkRevalidation();
        presence.receiveLan({{QUuid::createUuid(), nearAddress, "other", "windows", true}});
        CHECK(!visible().first().canConnect());
    }

    void partialScan(ScanStatus outcome)
    {
        presence.update(status, embedded, true);
        presence.lanScanner->cancelScan(scan);
        presence.lanScanner->scanFinished(scan, {outcome, {reply}});
        const bool usable = outcome == ScanStatus::SocketError;
        CHECK(bool(presence.lanBatch) == usable);
        if (usable) {
            CHECK(!visible().first().canConnect());
            confirmRoute();
            const auto device = visible().first();
            CHECK(device.lan && device.lan->endpoint.address == nearAddress);
        }

        presence.setSessionActive(true);
        QList<QHostAddress> candidates;
        quint64 completed = 0;
        QObject::connect(&presence, &NativeDevicePresence::sessionLanProbed,
            [&](quint64 id, const QList<QHostAddress> &addresses) { completed = id; candidates = addresses; });
        const auto request = presence.probeSessionLan("peer");
        CHECK(request);
        presence.receiveScan(request, {outcome, {reply}});
        CHECK(completed == request);
        CHECK(candidates == (usable ? QList<QHostAddress>{nearAddress} : QList<QHostAddress>{}));
    }

    void lateLan()
    {
        presence.update(status, embedded, true);
        presence.routeSurvey.emplace();
        first();
        confirmRoute();
        CHECK(visible().first().canConnect() && presence.routeSurvey);
        presence.finishRouteSurvey(true);
        checkRevalidation();
        const QHostAddress second("192.168.23.21");
        presence.receiveLan({{guid, nearAddress, "first", "windows", true},
                             {guid, second, "second", "windows", true}});
        CHECK(presence.lanProbing.size() == 1 && presence.lanProbing.contains(second));
        CHECK(visible().first().canConnect());
    }

    void delayedPeers()
    {
        first();
        auto empty = status;
        empty.peers.clear();
        presence.update(empty, embedded, true);
        CHECK(!presence.lanBatch && visible().isEmpty());
        presence.update(status, embedded, true);
        CHECK(presence.catalogRequest == scan && !presence.schedule.waiting());
        confirmRoute();
        CHECK(visible().first().canConnect());
    }

    void accountChanged()
    {
        first();
        presence.update(status, embedded, true);
        const auto old = presence.lanBatch;
        CHECK(old);
        status.account = AccountIdentity{456, "other-node", "other-tailnet"};
        presence.update(status, embedded, true);
        finish();
        presence.lanInfo.batchFinished(old, {ServerInfo::Status::Complete, {route}});
        CHECK(!presence.lanBatch && presence.lan().devices.isEmpty() && visible().isEmpty());
    }

    void discard(int reason)
    {
        first();
        if (reason == 0) presence.update(Status{BackendState::NeedsLogin}, embedded, true);
        if (reason == 1) presence.warmup->deadline.setRemainingTime(0);
        if (reason == 2) presence.scannedLinks.append({nearAddress, QHostAddress("255.255.255.0")});
        if (reason == 3) presence.update({}, embedded, false);
        presence.update(status, reason == 4 ? !embedded : embedded, true);
        finish();
        CHECK(!presence.warmup && presence.catalogRequest != scan && !presence.lanBatch);
        CHECK(presence.lan().devices.isEmpty() && !visible().first().canConnect());
    }
};

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    try {
        for (bool embedded : {true, false}) {
            NativeDevicePresenceFixtures(embedded).forgetAndRediscover();
            NativeDevicePresenceFixtures(embedded).beforeStatus();
            NativeDevicePresenceFixtures(embedded).afterStatus();
            for (const auto outcome : {ScanStatus::SocketError, ScanStatus::Cancelled, ScanStatus::AccessChanged})
                NativeDevicePresenceFixtures(embedded).partialScan(outcome);
            NativeDevicePresenceFixtures(embedded).lateLan();
            NativeDevicePresenceFixtures(embedded).delayedPeers();
            NativeDevicePresenceFixtures(embedded).accountChanged();
            for (int i = 0; i < 5; ++i) NativeDevicePresenceFixtures(embedded).discard(i);
        }
        std::puts("PASS embedded and system LAN startup, parallel routing, account isolation and stale replies");
    } catch (const std::exception &error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
