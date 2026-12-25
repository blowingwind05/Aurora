// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "aurora_presence.h"
#include <QDeadlineTimer>
#include <QNetworkInterface>

namespace Aurora::DirectNetwork {

// Only order discovery and advertisement candidates. The OS still chooses
// the route for all unicast sockets.
enum class Priority { Excluded, Preferred, Fallback };
Priority linkPriority(QNetworkInterface::InterfaceType type, QNetworkInterface::InterfaceFlags flags, bool hardware);
QList<QNetworkInterface> orderedLinks(const QList<QNetworkInterface> &links);
bool globalIpv6(const QHostAddress &address);
QList<QHostAddress> publicIpv6Addresses(const QList<QNetworkInterface> &links);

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
