// SPDX-License-Identifier: GPL-3.0-only
#include "DirectNetwork.h"

#include <QTcpSocket>
#include <QtEndian>
#include <QSignalBlocker>

#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
#include "../../../../shared/moonlight-common-c/src/AuroraPhysicalRoute.h"
#ifdef Q_OS_MACOS
#include <fcntl.h>
#endif
#endif

namespace Aurora::DirectNetwork {
namespace {
struct Egress {
    int family = 0; // No physical binding for loopback and Tailscale.
    quint32 index = 0;
};

Egress resolve(const QHostAddress &address)
{
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    if (address.isLoopback()) return {};
    bool v4 = false;
    const auto ipv4 = qToBigEndian(address.toIPv4Address(&v4));
    const int family = v4 ? AF_INET : AF_INET6;
    const auto ipv6 = address.toIPv6Address();
    const auto *ip = v4 ? reinterpret_cast<const quint8 *>(&ipv4) : ipv6.c;
    if (!aurora_direct_target(family, ip)) {
        const auto kind = aurora_address_kind(ip, v4 ? 4 : 16);
        if (kind == AURORA_ADDRESS_TAILNET_NODE || kind == AURORA_ADDRESS_TAILNET_RESERVED) return {};
        return {family, 0};
    }
    // A mapped address must never silently use an unscoped IPv6 socket.
    if ((v4 && address.protocol() != QAbstractSocket::IPv4Protocol) || !address.scopeId().isEmpty())
        return {family, 0};
    return {family, aurora_physical_index(family, ip)};
#else
    return {};
#endif
}
}

bool routeAvailable(const QHostAddress &address)
{
    const auto route = resolve(address);
    return !route.family || route.index != 0;
}

bool prepareTcp(QTcpSocket &socket, const QHostAddress &address)
{
    if (socket.state() != QAbstractSocket::UnconnectedState || socket.socketDescriptor() != -1)
        return false;
    const auto route = resolve(address);
    if (!route.family) return true;
    if (!route.index) return false;
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    // QSslSocket delegates to its own TCP socket. Adopt the scoped descriptor
    // in BoundState so both plain TCP and TLS connect on that same socket.
#ifdef Q_OS_WIN
    const auto fd = WSASocketW(route.family, SOCK_STREAM, IPPROTO_TCP, nullptr, 0,
                               WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if (fd == INVALID_SOCKET) return false;
#else
    const auto fd = ::socket(route.family, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return false;
#endif
    sockaddr_storage local{};
    local.ss_family = route.family;
    const int size = route.family == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_in6);
#ifdef Q_OS_MACOS
    local.ss_len = size;
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        ::close(fd);
        return false;
    }
#endif
    const QSignalBlocker block(socket);
    if (::bind(fd, reinterpret_cast<const sockaddr *>(&local), size) == 0 &&
        aurora_bind_physical(uintptr_t(fd), route.family, route.index) &&
        socket.setSocketDescriptor(qintptr(fd), QAbstractSocket::BoundState)) {
        const auto port = socket.localPort();
        if (!port || socket.socketDescriptor() != qintptr(fd) || socket.state() != QAbstractSocket::BoundState)
            return false;
        // Check before connected() can start the application protocol. A
        // delayed dial must not reuse a replaced socket or a departed link.
        QObject::connect(&socket, &QAbstractSocket::stateChanged, &socket,
            [&socket, fd, port, address, route](QAbstractSocket::SocketState state) {
                if (state == QAbstractSocket::ConnectedState &&
                    (socket.socketDescriptor() != qintptr(fd) || socket.localPort() != port ||
                     resolve(address).index != route.index))
                    socket.abort();
            });
        return true;
    }
#ifdef Q_OS_WIN
    closesocket(fd);
#else
    ::close(fd);
#endif
#endif
    return false;
}

bool bindLanProbe(qintptr descriptor, int interfaceIndex)
{
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    // Broadcast has a source interface, not a unicast peer route.
    return descriptor != -1 && interfaceIndex > 0 &&
           aurora_bind_physical(uintptr_t(descriptor), AF_INET, quint32(interfaceIndex));
#else
    return true;
#endif
}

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
