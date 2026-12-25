// SPDX-License-Identifier: GPL-3.0-only
#include "NativeDesktop.h"
#include "StreamIdentity.h"

#include <QFileInfo>
#include <QUrl>

#include <algorithm>
#include <utility>

namespace {
using namespace Aurora::Discovery;
using Aurora::Stream::Route;
using Aurora::Wallpaper::FetchResult;
using aurora::tailscale::EmbeddedStatusClient;

QList<Device> visible(const NativeDevicePresence &presence)
{
    return visibleDevices(&presence.network(), &presence.lan(), &presence.tailnet());
}

bool sameRoute(const StreamHost &first, const StreamHost &second)
{
    return first.endpoint.address == second.endpoint.address && first.endpoint.port == second.endpoint.port &&
        first.viaEmbeddedTailnet == second.viaEmbeddedTailnet && sameHostIdentity(first.id, second.id);
}
}

void NativeDesktop::initializeDeviceWallpapers(const QString &runtime)
{
    if (!Aurora::Stream::isBundledStreamRuntime(runtime))
        return;
    wallpaperStream = runtime;
    wallpaperClock.start();
    wallpaperWake.setSingleShot(true);
    wallpaperWake.setTimerType(Qt::PreciseTimer);
    connect(&wallpaperWake, &QTimer::timeout, this, &NativeDesktop::refreshDeviceWallpapers);
    wallpaperClient = std::make_unique<Aurora::Wallpaper::PreviewClient>(directory, runtime);
    connect(tailnet.get(), &EmbeddedStatusClient::openFinished, this, [this](quint64 generation, quint64 id, const auto &result) {
        if (!wallpaperAttempt || wallpaperAttempt->relayRequest != id)
            return;
        wallpaperAttempt->relayRequest = 0;
        if (generation != tailnetGeneration || !wallpaperRouteCurrent() || !result.lease || !result.lease->isValid()) {
            tryWallpaperRoute();
            return;
        }
        wallpaperAttempt->relay = result.lease;
        wallpaperAttempt->leaseLifetime = std::make_unique<QObject>();
        checkWallpaperRoute();
    });
    connect(tailnet.get(), &EmbeddedStatusClient::leasesInvalidated, this, [this] {
        if (wallpaperAttempt && wallpaperAttempt->relay && !wallpaperAttempt->relay->isValid())
            finishWallpaperPreview(FetchResult::Unavailable);
    });
    connect(&wallpaperRoutes, &ServerInfo::Client::checkFinished, this,
            [this](quint64 id, const ServerInfo::CheckResult &result) {
        if (!wallpaperAttempt || wallpaperAttempt->check != id)
            return;
        wallpaperAttempt->check = 0;
        if (!wallpaperRouteCurrent() || result.status != ServerInfo::Status::Complete || !result.current) {
            tryWallpaperRoute();
            return;
        }

        auto &attempt = *wallpaperAttempt;
        const auto &host = *attempt.selected;
        const auto relay = attempt.relay;
        const Route route{relay ? relay->address() : host.endpoint.address,
                          relay ? relay->port() : host.endpoint.port, host.id, host.viaEmbeddedTailnet};
        if (Aurora::Stream::readPin(wallpaperStream, host.id).isEmpty()) {
            tryWallpaperRoute();
            return;
        }
        const auto devices = visible(*localPresence);
        const auto match = std::find_if(devices.cbegin(), devices.cend(), [&attempt](const auto &device) {
            return device.id == attempt.deviceId;
        });
        if (match == devices.cend()) {
            finishWallpaperPreview(FetchResult::Cancelled);
            return;
        }
        attempt.fetch = wallpaperClient->start(*match, &localPresence->network(),
                                               {attempt.authorization, route, attempt.leaseLifetime.get()});
        if (!attempt.fetch)
            tryWallpaperRoute();
    });
    connect(wallpaperClient.get(), &Aurora::Wallpaper::PreviewClient::finished, this, [this](quint64 id, FetchResult result) {
        if (!wallpaperAttempt || wallpaperAttempt->fetch != id)
            return;
        wallpaperAttempt->fetch = 0;
        if (wallpaperAttempt->playback.isNull() && (result == FetchResult::Unavailable || result == FetchResult::TimedOut))
            tryWallpaperRoute();
        else
            finishWallpaperPreview(result);
    });
}

QString NativeDesktop::cachedDeviceWallpaper(const Device &device) const
{
    const auto path = Aurora::Wallpaper::existingPreviewPath(directory, device, &localPresence->network());
    if (path.isEmpty())
        return {};
    auto url = QUrl::fromLocalFile(path);
    url.setQuery(QStringLiteral("revision=") + QString::number(QFileInfo(path).lastModified().toMSecsSinceEpoch()));
    return url.toString(QUrl::FullyEncoded);
}

bool NativeDesktop::wallpaperEnabled() const
{
    return snapshot.value(QStringLiteral("windowVisible")).toBool() && !connection &&
        !stoppingWallpapers && !exitAfterSession && !tailnetSwitch && !devicePower && tailnetStatus.account;
}

void NativeDesktop::fetchFirstSessionWallpaper()
{
    if (!wallpaperClient || wallpaperAttempt || !ownsConnection() || !connection->launched ||
        !connection->prepared || !connection->selected || stoppingWallpapers || exitAfterSession)
        return;
    const auto &session = *connection->prepared;
    if (session.generation != tailnetGeneration || session.attempt != connection->attempt) return;
    const auto devices = visible(*localPresence);
    const auto peer = std::find_if(devices.cbegin(), devices.cend(), [this](const Device &device) {
        return device.id == connection->peerId;
    });
    if (peer == devices.cend()) return;
    const auto &network = localPresence->network();
    const auto path = Aurora::Wallpaper::previewCachePath(directory, *peer, &network);
    if (path.isEmpty() || !Aurora::Wallpaper::existingPreviewPath(directory, *peer, &network).isEmpty()) return;

    // Only this verified session's endpoint and pin may be used, including public IPv6.
    auto route = session.route;
    route.certificateSha256 = connection->certificateSha256;
    auto device = *peer;
    if (connection->selected->publicIpv6) device.lan = *connection->selected;
    const auto authorization = wallpaperClient->setContext(quint64(deviceEpoch), true);
    wallpaperSchedule.started(path, wallpaperClock.elapsed(), peer->wallpaperRevision, true);
    wallpaperAttempt.emplace(WallpaperAttempt{peer->id, path, deviceEpoch, authorization});
    auto &attempt = *wallpaperAttempt;
    attempt.playback = session.attempt;
    attempt.leaseLifetime = std::make_unique<QObject>();
    attempt.fetch = wallpaperClient->start(device, &network,
        {authorization, route, attempt.leaseLifetime.get(), connection->clientGranted});
    if (!attempt.fetch) {
        wallpaperSchedule.cancel(path);
        releaseWallpaperPreview();
    }
}

void NativeDesktop::refreshDeviceWallpapers()
{
    if (!wallpaperClient)
        return;
    if (wallpaperAttempt && !wallpaperAttempt->playback.isNull()) {
        if (!stoppingWallpapers && !exitAfterSession && ownsConnection() && connection->launched &&
            connection->attempt == wallpaperAttempt->playback && deviceEpoch == wallpaperAttempt->epoch)
            return;
        releaseWallpaperPreview();
    }
    const bool enabled = wallpaperEnabled();
    wallpaperWake.stop();
    // Detach before setContext(), which can synchronously emit finished(Cancelled).
    if (wallpaperAttempt && !wallpaperRouteCurrent()) {
        wallpaperSchedule.cancel(wallpaperAttempt->cachePath);
        releaseWallpaperPreview();
    }
    const auto authorization = wallpaperClient->setContext(quint64(deviceEpoch), enabled);
    if (wallpaperAttempt || stoppingWallpapers || exitAfterSession)
        return;
    if (!enabled) {
        if (devicePower) wallpaperWake.start(1000);
        return;
    }
    if (tailnetBusy) {
        wallpaperWake.start(1000);
        return;
    }

    const auto now = wallpaperClock.elapsed();
    // Give missing covers priority over refreshes, without delaying device cards.
    const auto devices = visible(*localPresence);
    const Device *next = nullptr;
    QString nextPath;
    bool needsFirstImage = false;
    wallpaperSchedule.expire(now);
    for (const auto &device : devices) {
        if (!device.online || !device.canConnect())
            continue;
        const auto path = Aurora::Wallpaper::previewCachePath(directory, device, &localPresence->network());
        if (path.isEmpty())
            continue;
        if (wallpaperSchedule.matches(directory, path, device.wallpaperRevision)) {
            wallpaperSchedule.cancel(path);
            continue;
        }
        if (wallpaperSchedule.due(path, device.wallpaperRevision) > now)
            continue;
        const bool missing = !QFileInfo::exists(path);
        if (next && !missing) continue;
        // Discovery can precede the first pairing. Never consume the retry window
        // for a host whose certificate has not been saved yet.
        const auto paired = [this](const auto &route) {
            return route && !Aurora::Stream::readPin(wallpaperStream, route->id).isEmpty();
        };
        if (!paired(device.lan) && !paired(device.tailnet)) continue;
        next = &device;
        nextPath = path;
        needsFirstImage = missing;
        if (missing) break;
    }
    if (!next) return;
    wallpaperSchedule.started(nextPath, now, next->wallpaperRevision, needsFirstImage && !next->wallpaperRevision.isEmpty());
    wallpaperAttempt.emplace(WallpaperAttempt{next->id, nextPath, deviceEpoch, authorization});
    if (next->lan)
        wallpaperAttempt->routes.enqueue(*next->lan);
    if (next->tailnet)
        wallpaperAttempt->routes.enqueue(*next->tailnet);
    tryWallpaperRoute();
}

bool NativeDesktop::wallpaperRouteCurrent() const
{
    if (!wallpaperAttempt || !wallpaperAttempt->selected || wallpaperAttempt->epoch != deviceEpoch ||
        !wallpaperEnabled())
        return false;
    const auto devices = visible(*localPresence);
    const auto &attempt = *wallpaperAttempt;
    return std::any_of(devices.cbegin(), devices.cend(), [this, &attempt](const Device &device) {
        return device.online && device.canConnect() && device.id == attempt.deviceId &&
            Aurora::Wallpaper::previewCachePath(directory, device, &localPresence->network()) == attempt.cachePath &&
            ((device.lan && sameRoute(*device.lan, *attempt.selected)) ||
             (device.tailnet && sameRoute(*device.tailnet, *attempt.selected)));
    });
}

void NativeDesktop::tryWallpaperRoute()
{
    auto &attempt = *wallpaperAttempt;
    attempt.leaseLifetime.reset();
    attempt.relay.reset();
    if (attempt.routes.isEmpty()) {
        finishWallpaperPreview(FetchResult::Unavailable);
        return;
    }
    attempt.selected = attempt.routes.dequeue();
    if (!wallpaperRouteCurrent()) {
        finishWallpaperPreview(FetchResult::Cancelled);
        return;
    }
    // Avoid opening a relay or probing a peer we cannot authenticate.
    // The check callback reads the pin again just before launching.
    if (Aurora::Stream::readPin(wallpaperStream, attempt.selected->id).isEmpty()) {
        tryWallpaperRoute();
        return;
    }
    if (attempt.selected->viaEmbeddedTailnet) {
        attempt.relayRequest = tailnet->requestOpen(tailnetGeneration, attempt.deviceId, attempt.selected->endpoint.address);
        if (!attempt.relayRequest)
            tryWallpaperRoute();
    } else {
        checkWallpaperRoute();
    }
}

void NativeDesktop::checkWallpaperRoute()
{
    auto &attempt = *wallpaperAttempt;
    const auto relay = attempt.relay;
    const auto endpoint = relay ? std::optional<Endpoint>({relay->address(), relay->port()}) : std::nullopt;
    wallpaperRoutes.updateDiscovery(quint64(deviceEpoch), localPresence->network(),
                                    localPresence->lan().devices, localPresence->tailnet().devices, embeddedSelected);
    attempt.check = wallpaperRoutes.revalidate(*attempt.selected, endpoint);
    if (!attempt.check)
        tryWallpaperRoute();
}

void NativeDesktop::releaseWallpaperPreview()
{
    const auto prior = std::exchange(wallpaperAttempt, std::nullopt);
    if (!prior)
        return;
    if (prior->check)
        wallpaperRoutes.cancel(prior->check);
    if (prior->relayRequest)
        tailnet->cancelOpen(prior->relayRequest);
    if (prior->fetch)
        wallpaperClient->cancel(prior->fetch);
}

void NativeDesktop::finishWallpaperPreview(FetchResult result)
{
    if (wallpaperAttempt && result == FetchResult::Updated) {
        wallpaperSchedule.updated(wallpaperAttempt->cachePath);
        wallpaperSchedule.succeeded(wallpaperAttempt->cachePath);
    }
    releaseWallpaperPreview();
    wallpaperWake.start(0);
    if (result == FetchResult::Updated) {
        updateDeviceCatalog(tailnetStatus);
        emit stateChanged(snapshot);
    }
}
