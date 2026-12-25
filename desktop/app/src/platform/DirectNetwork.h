// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "aurora_presence.h"
#include <QDeadlineTimer>
#include <QNetworkInterface>

class QTcpSocket;
class QTimer;

namespace Aurora::DirectNetwork {

// Discovery order is a hint. Resolve the actual destination again on every dial.
enum class Priority { Excluded, Preferred, Fallback };
Priority linkPriority(QNetworkInterface::InterfaceType type, QNetworkInterface::InterfaceFlags flags, bool hardware);
QList<QNetworkInterface> orderedLinks(const QList<QNetworkInterface> &links);
bool globalIpv6(const QHostAddress &address);
QList<QHostAddress> publicIpv6Addresses(const QList<QNetworkInterface> &links);
bool routeAvailable(const QHostAddress &address);
// Single-shot timer coalescing notifications from the platform network stack.
QTimer *watchRouteChanges(QObject *owner);
// Call on a fresh socket before connectToHost[Encrypted]. Loopback and
// Tailscale succeed without allocating a descriptor. Discard on failure.
bool prepareTcp(QTcpSocket &socket, const QHostAddress &address);
bool bindLanProbe(qintptr descriptor, int interfaceIndex);

inline bool current(const QNetworkAddressEntry &entry)
{
    return !entry.isLifetimeKnown() || !entry.validityLifetime().hasExpired();
}

inline bool lanAddress(const QHostAddress &address)
{
    return address.protocol() == QAbstractSocket::IPv4Protocol &&
           aurora_ipv4_kind(address.toIPv4Address()) == AURORA_ADDRESS_LAN_V4;
}

} // namespace Aurora::DirectNetwork
