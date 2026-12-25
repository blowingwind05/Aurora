// SPDX-License-Identifier: GPL-3.0-only
#include "DirectNetwork.h"

#ifdef Q_OS_WIN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#endif

namespace Aurora::DirectNetwork {

Priority linkPriority(QNetworkInterface::InterfaceType type, QNetworkInterface::InterfaceFlags flags, bool hardware)
{
    using Link = QNetworkInterface;
    if (!flags.testFlag(Link::IsUp) || !flags.testFlag(Link::IsRunning) ||
        (flags & (Link::IsLoopBack | Link::IsPointToPoint))) return Priority::Excluded;
    if (type == Link::Ethernet || type == Link::Wifi)
        return hardware ? Priority::Preferred : Priority::Fallback;
#ifdef Q_OS_MACOS
    // Keep broadcast-capable bridges that Qt cannot classify. Windows
    // also reports this combination for point-to-point tunnel drivers.
    if (type == Link::Unknown && flags.testFlag(Link::CanBroadcast)) return Priority::Fallback;
#endif
    return Priority::Excluded;
}

QList<QNetworkInterface> orderedLinks(const QList<QNetworkInterface> &links)
{
    QList<QNetworkInterface> preferred, fallback;
    for (const auto &link : links) {
        bool hardware = true;
#ifdef Q_OS_WIN
        // A Hyper-V external switch may own the host's only LAN address.
        // Keep bridged Ethernet and failed hardware queries as fallbacks.
        MIB_IF_ROW2 row{};
        row.InterfaceIndex = link.index();
        hardware = GetIfEntry2(&row) == NO_ERROR && row.InterfaceAndOperStatusFlags.HardwareInterface;
#endif
        const auto priority = linkPriority(link.type(), link.flags(), hardware);
        if (priority == Priority::Preferred) preferred.append(link);
        if (priority == Priority::Fallback) fallback.append(link);
    }
    return preferred + fallback;
}

bool globalIpv6(const QHostAddress &address)
{
    if (address.protocol() != QAbstractSocket::IPv6Protocol || !address.scopeId().isEmpty()) return false;
    const auto bytes = address.toIPv6Address();
    return aurora_address_kind(bytes.c, sizeof(bytes.c)) == AURORA_ADDRESS_PUBLIC_V6;
}

QList<QHostAddress> publicIpv6Addresses(const QList<QNetworkInterface> &links)
{
    QList<QHostAddress> addresses;
    for (const auto &link : links) {
        for (const auto &entry : link.addressEntries()) {
            const auto ip = entry.ip();
            if (globalIpv6(ip) && current(entry) && !addresses.contains(ip))
                addresses.append(ip);
        }
    }
    return addresses;
}

} // namespace Aurora::DirectNetwork
