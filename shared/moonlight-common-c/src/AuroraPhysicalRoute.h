// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <stdint.h>
#include <string.h>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

#if defined(_MSC_VER)
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#endif

static inline int aurora_physical_link(const MIB_IF_ROW2 *row) {
    return row->OperStatus == IfOperStatusUp &&
        row->InterfaceAndOperStatusFlags.HardwareInterface &&
        row->TunnelType == TUNNEL_TYPE_NONE &&
        (row->Type == IF_TYPE_ETHERNET_CSMACD || row->Type == IF_TYPE_IEEE80211);
}

// Windows takes an IPv4 interface index in network order, IPv6 in host order.
static inline int aurora_bind_physical(uintptr_t fd, int family, uint32_t index) {
    if (!index || (family != AF_INET && family != AF_INET6)) return 0;
    MIB_IF_ROW2 link = {0};
    link.InterfaceIndex = index;
    if (GetIfEntry2(&link) != NO_ERROR || !aurora_physical_link(&link)) return 0;
    const int v4 = family == AF_INET;
    const int level = v4 ? IPPROTO_IP : IPPROTO_IPV6;
    const int option = v4 ? IP_UNICAST_IF : IPV6_UNICAST_IF;
    const DWORD value = v4 ? htonl(index) : index;
    DWORD actual = 0;
    int size = sizeof(actual);
    // getsockopt returns the interface index in host order for both families.
    return setsockopt((SOCKET)fd, level, option, (const char *)&value, sizeof(value)) == 0 &&
           getsockopt((SOCKET)fd, level, option, (char *)&actual, &size) == 0 &&
           size == sizeof(actual) && actual == index;
}

// Ask Windows for the best route *on each physical adapter*. No route or
// adapter settings are modified. Prefer on-link subnets before gateway cost.
static inline uint32_t aurora_physical_index(int family, const void *ip) {
    if (!ip || (family != AF_INET && family != AF_INET6)) return 0;
    SOCKADDR_INET dst = {0};
    dst.si_family = (ADDRESS_FAMILY)family;
    if (family == AF_INET) memcpy(&dst.Ipv4.sin_addr, ip, 4);
    else memcpy(&dst.Ipv6.sin6_addr, ip, 16);

    MIB_IF_TABLE2 *links = NULL;
    if (GetIfTable2(&links) != NO_ERROR) return 0;
    uint32_t selected = 0;
    uint64_t cost = UINT64_MAX;
    int prefix = -1;
    for (ULONG i = 0; i < links->NumEntries; ++i) {
        MIB_IF_ROW2 *link = &links->Table[i];
        if (!aurora_physical_link(link)) continue;
        MIB_IPFORWARD_ROW2 route = {0};
        SOCKADDR_INET src = {0};
        if (GetBestRoute2(&link->InterfaceLuid, 0, NULL, &dst, 0, &route, &src) != NO_ERROR ||
            route.InterfaceIndex != link->InterfaceIndex || src.si_family != family ||
            route.Loopback || !route.ValidLifetime) continue;
        if (family == AF_INET && src.Ipv4.sin_addr.s_addr == INADDR_ANY) continue;
        if (family == AF_INET6 && (src.Ipv6.sin6_addr.s6_addr[0] & 0xe0) != 0x20) continue;
        MIB_IPINTERFACE_ROW linkIp = {0};
        linkIp.Family = (ADDRESS_FAMILY)family;
        linkIp.InterfaceLuid = link->InterfaceLuid;
        if (GetIpInterfaceEntry(&linkIp) != NO_ERROR || !linkIp.Connected) continue;
        int bits = route.DestinationPrefix.PrefixLength;
        uint64_t metric = (uint64_t)route.Metric + linkIp.Metric;
        if (bits > prefix || (bits == prefix && metric < cost)) {
            selected = link->InterfaceIndex;
            prefix = bits;
            cost = metric;
        }
    }
    FreeMibTable(links);
    return selected;
}
#elif defined(__APPLE__)
#include "AuroraPhysicalRouteDarwin.h"
#endif

#if defined(_WIN32) || (defined(__APPLE__) && TARGET_OS_OSX && !TARGET_OS_IPHONE)
// Only direct Aurora endpoints. Local forwards and tailnet addresses have
// their own sockets and must not be scoped to an Internet interface.
static inline int aurora_direct_target(int family, const void *ip) {
    if (!ip) return 0;
    const uint8_t *b = (const uint8_t *)ip;
    if (family == AF_INET6)
        return (b[0] & 0xe0) == 0x20 && memcmp(b, "\x20\x01\x00\x02\x00\x00", 6) != 0;
    return family == AF_INET && b[0] != 0 && b[0] != 127 && b[0] < 224 &&
           !(b[0] == 100 && (b[1] & 0xc0) == 64) && !(b[0] == 198 && (b[1] & 0xfe) == 18);
}
#endif
