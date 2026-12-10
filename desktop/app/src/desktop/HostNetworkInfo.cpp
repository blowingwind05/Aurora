// SPDX-License-Identifier: GPL-3.0-only
#include "HostNetworkInfo.h"
#include "pairing/PairingWire.h"

#include <QByteArray>
#include <QNetworkInterface>

#ifdef Q_OS_WIN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#elif defined(Q_OS_MACOS)
#include <QHash>
#include <net/route.h>
#include <netinet/in.h>
#include <sys/sysctl.h>
#include <cstddef>
#include <cstring>
#endif

#include <algorithm>

namespace {

struct LanInfo
{
    QString adapter;
    QHostAddress address;
    QHostAddress gateway;
};

bool activeLink(const QNetworkInterface &link)
{
    const auto flags = link.flags();
    return flags.testFlag(QNetworkInterface::IsUp) && flags.testFlag(QNetworkInterface::IsRunning) &&
        !flags.testFlag(QNetworkInterface::IsLoopBack);
}

QString interfaceName(const QNetworkInterface &link)
{
    const auto readableName = link.humanReadableName().trimmed();
    return readableName.isEmpty() ? link.name() : readableName;
}

#ifdef Q_OS_WIN
bool hardwareInterface(ULONG index)
{
    // Windows also reports virtual Ethernet adapters as Ethernet.
    MIB_IF_ROW2 row{};
    row.InterfaceIndex = index;
    return GetIfEntry2(&row) == NO_ERROR && row.InterfaceAndOperStatusFlags.HardwareInterface;
}

QHostAddress ipv4Address(const SOCKET_ADDRESS &socket)
{
    if (socket.lpSockaddr && socket.iSockaddrLength >= int(sizeof(sockaddr_in)) &&
        socket.lpSockaddr->sa_family == AF_INET) {
        const QHostAddress address(socket.lpSockaddr);
        if (address.toIPv4Address() != 0)
            return address;
    }
    return {};
}

QString adapterName(const IP_ADAPTER_ADDRESSES &adapter)
{
    const auto friendly = adapter.FriendlyName ? QString::fromWCharArray(adapter.FriendlyName).simplified() : QString();
    const auto description = adapter.Description ? QString::fromWCharArray(adapter.Description).simplified() : QString();
    if (friendly.isEmpty())
        return description;
    if (description.isEmpty() || friendly.contains(description, Qt::CaseInsensitive))
        return friendly;
    return friendly + QStringLiteral(" · ") + description;
}

LanInfo readLanInfo(const QHostAddress &preferredLan)
{
    // Windows orders these adapters by route metric. Retry if the table grew.
    ULONG size = 15 * 1024;
    QByteArray buffer;
    IP_ADAPTER_ADDRESSES *adapters = nullptr;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 3 && result == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.resize(size);
        adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
        result = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS, nullptr, adapters, &size);
    }
    if (result != NO_ERROR)
        return {};

    LanInfo routed;
    LanInfo fallback;
    for (auto *adapter = adapters; adapter; adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp ||
            (adapter->IfType != IF_TYPE_ETHERNET_CSMACD && adapter->IfType != IF_TYPE_IEEE80211) ||
            !hardwareInterface(adapter->IfIndex))
            continue;

        QHostAddress address;
        for (auto *entry = adapter->FirstUnicastAddress; entry; entry = entry->Next) {
            const auto candidate = ipv4Address(entry->Address);
            if (!candidate.isNull() && candidate == preferredLan) {
                address = candidate;
                break;
            }
            if (address.isNull())
                address = candidate;
        }

        QHostAddress gateway;
        for (auto *entry = adapter->FirstGatewayAddress; entry && gateway.isNull(); entry = entry->Next)
            gateway = ipv4Address(entry->Address);

        const LanInfo info{adapterName(*adapter), address, gateway};
        if (!address.isNull() && address == preferredLan)
            return info;
        if (routed.gateway.isNull() && !gateway.isNull())
            routed = info;
        if (fallback.address.isNull() && (!address.isNull() || fallback.adapter.isEmpty()))
            fallback = info;
    }
    return routed.gateway.isNull() ? fallback : routed;
}
#endif

bool physicalLanLink(const QNetworkInterface &link)
{
    if (link.type() != QNetworkInterface::Ethernet && link.type() != QNetworkInterface::Wifi)
        return false;
#ifdef Q_OS_WIN
    return hardwareInterface(link.index());
#else
    return true;
#endif
}

#ifdef Q_OS_MACOS
struct Ipv4Routes
{
    int primaryIndex = 0;
    QHash<int, QHostAddress> gateways;
};

Ipv4Routes readIpv4Routes()
{
    int mib[] = {CTL_NET, PF_ROUTE, 0, AF_INET, NET_RT_FLAGS, RTF_GATEWAY};
    size_t size = 0;
    if (sysctl(mib, 6, nullptr, &size, nullptr, 0) != 0 || size == 0)
        return {};

    QByteArray table(size, Qt::Uninitialized);
    if (sysctl(mib, 6, table.data(), &size, nullptr, 0) != 0)
        return {};

    Ipv4Routes routes;
    const auto *next = reinterpret_cast<const unsigned char *>(table.constData());
    const auto *end = next + size;
    while (end - next >= qsizetype(sizeof(rt_msghdr))) {
        rt_msghdr message;
        std::memcpy(&message, next, sizeof(message));
        if (message.rtm_msglen < sizeof(message) || message.rtm_msglen > end - next)
            break;
        const auto *addresses = next + sizeof(message);
        next += message.rtm_msglen;
        if (message.rtm_version != RTM_VERSION || !(message.rtm_flags & RTF_UP) ||
            (message.rtm_flags & (RTF_HOST | RTF_REJECT | RTF_BLACKHOLE)) ||
            (message.rtm_addrs & (RTA_DST | RTA_GATEWAY)) != (RTA_DST | RTA_GATEWAY) ||
            next - addresses < 2 * qsizetype(sizeof(sockaddr_in)))
            continue;

        // Darwin pads each routing socket address to a 32-bit boundary.
        sockaddr_in destination, gateway;
        std::memcpy(&destination, addresses, sizeof(destination));
        std::memcpy(&gateway, addresses + sizeof(destination), sizeof(gateway));
        if (destination.sin_len != sizeof(destination) || destination.sin_family != AF_INET ||
            destination.sin_addr.s_addr != INADDR_ANY ||
            gateway.sin_len != sizeof(gateway) || gateway.sin_family != AF_INET ||
            gateway.sin_addr.s_addr == INADDR_ANY)
            continue;
        if (message.rtm_addrs & RTA_NETMASK) {
            const auto *mask = addresses + sizeof(destination) + sizeof(gateway);
            if (mask == next || mask[0] > next - mask)
                continue;
            // Scoped routes can store an interface index after the four IPv4 mask bytes.
            constexpr size_t maskStart = offsetof(sockaddr_in, sin_addr);
            const size_t maskEnd = std::min<size_t>(mask[0], maskStart + sizeof(in_addr));
            if (maskEnd > maskStart &&
                std::any_of(mask + maskStart, mask + maskEnd, [](auto byte) { return byte != 0; }))
                continue;
        }
        const bool scoped = message.rtm_flags & RTF_IFSCOPE;
        if (!scoped || !routes.gateways.contains(message.rtm_index))
            routes.gateways.insert(message.rtm_index, QHostAddress(reinterpret_cast<const sockaddr *>(&gateway)));
        if (!scoped && routes.primaryIndex == 0)
            routes.primaryIndex = message.rtm_index;
    }
    return routes;
}
#endif

#ifndef Q_OS_WIN
LanInfo readLanInfo(const QList<QNetworkInterface> &links, const QHostAddress &preferredLan)
{
#ifdef Q_OS_MACOS
    const auto routes = readIpv4Routes();
#endif
    LanInfo fallback;
    LanInfo routed;
    for (const auto &link : links) {
        if (!activeLink(link) || link.name().startsWith(QLatin1String("utun")))
            continue;
        const auto entries = link.addressEntries();
        QHostAddress address;
        for (const auto &entry : entries) {
            const auto candidate = entry.ip();
            if (candidate.protocol() != QAbstractSocket::IPv4Protocol || candidate.toIPv4Address() == 0)
                continue;
            if (candidate == preferredLan) {
                address = candidate;
                break;
            }
            if (address.isNull())
                address = candidate;
        }
        const auto name = interfaceName(link);
        const auto label = name == link.name() ? name : QStringLiteral("%1 (%2)").arg(name, link.name());
#ifdef Q_OS_MACOS
        const LanInfo info{label, address, routes.gateways.value(link.index())};
#else
        const LanInfo info{label, address, {}};
#endif
        if (!address.isNull() && address == preferredLan)
            return info;
#ifdef Q_OS_MACOS
        if (link.index() == routes.primaryIndex || (routed.gateway.isNull() && !info.gateway.isNull()))
            routed = info;
#endif
        if (fallback.address.isNull() && (!address.isNull() || (fallback.adapter.isEmpty() && physicalLanLink(link))))
            fallback = info;
    }
    return routed.gateway.isNull() ? fallback : routed;
}
#endif

QString localPublicIpv6(const QList<QNetworkInterface> &links)
{
    QString fallback;
    for (const auto &link : links) {
        if (!activeLink(link))
            continue;

        const auto entries = link.addressEntries();
        const auto address = std::find_if(entries.cbegin(), entries.cend(), [](const QNetworkAddressEntry &entry) {
            return Aurora::Pairing::globalIpv6(entry.ip());
        });
        if (address == entries.cend())
            continue;
        if (physicalLanLink(link))
            return address->ip().toString();
        if (fallback.isEmpty())
            fallback = address->ip().toString();
    }
    return fallback;
}

QString tailscaleInterfaceName(const QList<QNetworkInterface> &links, const QHostAddress &address)
{
    if (address.isNull())
        return {};
    for (const auto &link : links) {
        const auto entries = link.addressEntries();
        if (std::any_of(entries.cbegin(), entries.cend(), [&address](const QNetworkAddressEntry &entry) {
                return entry.ip() == address;
            }))
            return interfaceName(link);
    }
    return {};
}
}

HostNetworkInfo readHostNetworkInfo(const QHostAddress &preferredLan, const QHostAddress &tailscaleAddress)
{
    const auto links = QNetworkInterface::allInterfaces();
#ifdef Q_OS_WIN
    const auto lan = readLanInfo(preferredLan);
#else
    const auto lan = readLanInfo(links, preferredLan);
#endif
    return {lan.adapter, lan.address.toString(), lan.gateway.toString(),
        tailscaleInterfaceName(links, tailscaleAddress), localPublicIpv6(links)};
}
