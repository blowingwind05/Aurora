// SPDX-License-Identifier: GPL-3.0-only
#include "HostNetworkInfo.h"
#include "platform/DirectNetwork.h"

#include <QByteArray>
#include <QHash>
#include <QNetworkInterface>

#ifdef Q_OS_WIN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#elif defined(Q_OS_MACOS)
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

struct Ipv4Routes
{
    int primaryIndex = 0;
    QHash<int, QHostAddress> gateways;
#ifdef Q_OS_WIN
    QHash<int, QString> labels;
#endif
};

QString interfaceName(const QNetworkInterface &link)
{
    const auto readableName = link.humanReadableName().trimmed();
    return readableName.isEmpty() ? link.name() : readableName;
}

#ifdef Q_OS_WIN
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

Ipv4Routes readIpv4Routes()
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

    Ipv4Routes routes;
    for (auto *adapter = adapters; adapter; adapter = adapter->Next) {
        if (!adapter->IfIndex || adapter->OperStatus != IfOperStatusUp) continue;
        routes.labels.insert(adapter->IfIndex, adapterName(*adapter));
        QHostAddress gateway;
        for (auto *entry = adapter->FirstGatewayAddress; entry && gateway.isNull(); entry = entry->Next)
            gateway = ipv4Address(entry->Address);
        if (!gateway.isNull()) routes.gateways.insert(adapter->IfIndex, gateway);
    }
    return routes;
}
#elif defined(Q_OS_MACOS)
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

LanInfo readLanInfo(const QList<QNetworkInterface> &links, const QHostAddress &preferredLan)
{
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    const auto routes = readIpv4Routes();
#else
    const Ipv4Routes routes;
#endif
    LanInfo fallback;
    LanInfo routed;
    for (const auto &link : links) {
        const auto entries = link.addressEntries();
        QHostAddress address;
        for (const auto &entry : entries) {
            const auto candidate = entry.ip();
            if (!Aurora::DirectNetwork::lanAddress(candidate) || !Aurora::DirectNetwork::current(entry))
                continue;
            if (candidate == preferredLan) {
                address = candidate;
                break;
            }
            if (address.isNull())
                address = candidate;
        }
        if (address.isNull()) continue;
#ifdef Q_OS_WIN
        const auto label = routes.labels.value(link.index(), interfaceName(link));
#else
        const auto name = interfaceName(link);
        const auto label = name == link.name() ? name : QStringLiteral("%1 (%2)").arg(name, link.name());
#endif
        const LanInfo info{label, address, routes.gateways.value(link.index())};
        if (address == preferredLan)
            return info;
        if (link.index() == routes.primaryIndex || (routed.gateway.isNull() && !info.gateway.isNull()))
            routed = info;
        if (fallback.address.isNull())
            fallback = info;
    }
    return routed.gateway.isNull() ? fallback : routed;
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
    const auto direct = Aurora::DirectNetwork::orderedLinks(links);
    const auto lan = readLanInfo(direct, preferredLan);
    return {lan.adapter, lan.address.toString(), lan.gateway.toString(),
        tailscaleInterfaceName(links, tailscaleAddress), Aurora::DirectNetwork::publicIpv6Addresses(direct).value(0).toString()};
}
