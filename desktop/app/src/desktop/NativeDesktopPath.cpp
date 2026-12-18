// SPDX-License-Identifier: GPL-3.0-only
#include "NativeDesktop.h"
#include <QLoggingCategory>

namespace {
Q_LOGGING_CATEGORY(pathLog, "aurora.session.control", QtWarningMsg)
}

using Aurora::Session::SessionSupervisor;
using aurora::tailscale::EmbeddedStatusClient;

void NativeDesktop::initializePathObservation(const QString &directory)
{
    pathClock.start();
    pathPoll.setInterval(AURORA_PATH_INTERVAL_MS);
    pathExpiry.setSingleShot(true);
    pathExpiry.setTimerType(Qt::PreciseTimer);
    connect(&pathPoll, &QTimer::timeout, this, &NativeDesktop::sampleStreamPath);
    connect(&pathExpiry, &QTimer::timeout, this, [this] {
        if (streamPath.expire(pathClock.elapsed())) publishCompanionState();
    });
    const auto observe = [this](EmbeddedStatusClient *client, bool embedded) {
        connect(client, &EmbeddedStatusClient::pathFinished, this, [this, embedded](quint64 id, const QString &value) {
            if (!connection || !connection->selected || !pathPoll.isActive()) return;
            const auto now = pathClock.elapsed();
            const bool valid = ownsConnection() && canPairOverRoute(*connection->selected);
            const auto &history = streamPath.history;
            const auto previousStable = history.stable;
            const bool first = !history.seen;
            using Observation = Aurora::Session::StreamPath::Observation;
            const auto observation = streamPath.accept(connection->attempt, embedded, id, valid ? value : QString(), now);
            if (observation == Observation::Ignored) return;
            const bool changed = observation == Observation::Changed;
            if (first || changed || previousStable != history.stable)
                qCInfo(pathLog) << "tailnet-path" << "first" << aurora_path_name(history.first)
                                << "current" << aurora_path_name(history.current)
                                << "stable" << aurora_path_name(history.stable) << "changedAtMs" << history.changed_ms;
            if (history.observed_ms == now && history.current != AURORA_PATH_UNKNOWN)
                pathExpiry.start(AURORA_PATH_EXPIRE_MS);
            if (changed) publishCompanionState();
        });
    };
    observe(tailnet.get(), true);
#ifdef Q_OS_WIN
    systemPathObserver = std::make_unique<EmbeddedStatusClient>(
        EmbeddedStatusClient::bundledExecutable(directory), QString(), nullptr,
        EmbeddedStatusClient::Mode::SystemPathOnly);
    observe(systemPathObserver.get(), false);
#else
    Q_UNUSED(directory)
#endif
    connect(sessionSupervisor.get(), &SessionSupervisor::phaseChanged, this, &NativeDesktop::updatePathObservation);
}

void NativeDesktop::updatePathObservation()
{
    pathPoll.stop();
    pathExpiry.stop();
    streamPath = {};
    if (!ownsConnection() || !connection->selected ||
        sessionSupervisor->phase() != SessionSupervisor::Phase::Streaming) return;
    streamPath.reset(connection->attempt, connection->embedded);
    const auto &route = *connection->selected;
    const auto &fallback = connection->tailnetFallback;
    if (!route.publicIpv6 && (route.viaEmbeddedTailnet || canPairOverRoute(route) ||
        (fallback && fallback->endpoint.address == route.endpoint.address))) {
        pathPoll.start();
        QTimer::singleShot(0, this, &NativeDesktop::sampleStreamPath);
    }
    publishCompanionState();
}

void NativeDesktop::sampleStreamPath()
{
    if (!pathPoll.isActive() || !ownsConnection() || !connection->selected ||
        connection->attempt != streamPath.attempt || !canPairOverRoute(*connection->selected)) return;
    auto *observer = connection->embedded ? tailnet.get() : systemPathObserver.get();
    if (!observer || streamPath.pending) return;
    // The selected peer is the overlay destination even when playback uses a loopback lease.
    streamPath.requestedAt = pathClock.elapsed();
    streamPath.pending = observer->requestPath(connection->account.nodeId, connection->peerId,
                                               connection->selected->endpoint.address);
}

QString NativeDesktop::streamPathLabel() const
{
    if (!connection || !connection->selected || connection->attempt != streamPath.attempt ||
        streamPath.attempt.isNull()) return {};
    const auto &route = *connection->selected;
    if (route.publicIpv6) return tr("公网 IPv6");
    if (!pathPoll.isActive()) return tr("局域网");
    if (streamPath.history.current == AURORA_PATH_DIRECT) return tr("Tailscale · P2P 直连");
    if (streamPath.history.current == AURORA_PATH_DERP) return tr("Tailscale · DERP 中继");
    if (streamPath.history.current == AURORA_PATH_PEER_RELAY) return tr("Tailscale · Peer Relay");
    return tr("Tailscale · 未知");
}
