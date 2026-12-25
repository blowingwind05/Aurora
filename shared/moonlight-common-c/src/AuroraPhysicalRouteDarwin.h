// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#if defined(__APPLE__) && defined(__MACH__)
#include <TargetConditionals.h>
#if TARGET_OS_OSX && !TARGET_OS_IPHONE

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/sockio.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/if_media.h>
#include <net/if_types.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

static inline int aurora_darwin_unicast(int family, const uint8_t *ip)
{
    if (!ip) return 0;
    if (family == AF_INET6)
        return (ip[0] & 0xe0) == 0x20 && memcmp(ip, "\x20\x01\x00\x02\x00\x00", 6) != 0;
    return family == AF_INET && ip[0] != 0 && ip[0] != 127 && ip[0] < 224 &&
           !(ip[0] == 100 && (ip[1] & 0xc0) == 64) &&
           !(ip[0] == 198 && (ip[1] & 0xfe) == 18);
}

static inline const uint8_t *aurora_darwin_ip(const struct sockaddr *sa, int family)
{
    if (!sa || sa->sa_family != family) return NULL;
    if (family == AF_INET && sa->sa_len >= sizeof(struct sockaddr_in))
        return (const uint8_t *)sa + offsetof(struct sockaddr_in, sin_addr);
    if (family == AF_INET6 && sa->sa_len >= sizeof(struct sockaddr_in6))
        return (const uint8_t *)sa + offsetof(struct sockaddr_in6, sin6_addr);
    return NULL;
}

// Both Wi-Fi and Ethernet appear as enN on macOS. A name or MAC alone
// cannot distinguish a physical adapter from a bridge or a virtual link.
static inline uint32_t aurora_darwin_link(const struct ifaddrs *a)
{
    const unsigned int required = IFF_UP | IFF_RUNNING | IFF_BROADCAST;
    const char *name = a->ifa_name;
    if (!a->ifa_addr || a->ifa_addr->sa_family != AF_LINK || !name ||
        (a->ifa_flags & required) != required || (a->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT)) ||
        strncmp(name, "en", 2) || !name[2] || name[2 + strspn(name + 2, "0123456789")]) return 0;

    const struct sockaddr_dl *dl = (const struct sockaddr_dl *)a->ifa_addr;
    const size_t offset = offsetof(struct sockaddr_dl, sdl_data);
    if (dl->sdl_len < offset || dl->sdl_type != IFT_ETHER || dl->sdl_alen != 6 ||
        offset + dl->sdl_nlen + 6 > dl->sdl_len) return 0;
    const uint8_t *mac = (const uint8_t *)dl + offset + dl->sdl_nlen;
    return (mac[0] & 1) || !memcmp(mac, "\0\0\0\0\0\0", 6) ? 0 : dl->sdl_index;
}

static inline uint32_t aurora_darwin_bound(int fd, int family)
{
    uint32_t actual = 0;
    socklen_t size = sizeof(actual);
    const int v4 = family == AF_INET;
    if (getsockopt(fd, v4 ? IPPROTO_IP : IPPROTO_IPV6, v4 ? IP_BOUND_IF : IPV6_BOUND_IF,
                   &actual, &size) || size != sizeof(actual)) return UINT32_MAX;
    return actual;
}

// Never replace a conflicting scope. The caller discards the socket on failure.
static inline int aurora_darwin_scope(int fd, int family, uint32_t index, const char *name)
{
    struct ifmediareq media;
    memset(&media, 0, sizeof(media));
    if (!if_indextoname(index, media.ifm_name) || strcmp(media.ifm_name, name) ||
        ioctl(fd, SIOCGIFMEDIA, &media) != 0 ||
        (media.ifm_status & (IFM_AVALID | IFM_ACTIVE)) != (IFM_AVALID | IFM_ACTIVE)) return 0;
    const int type = IFM_TYPE(media.ifm_active);
    if (type != IFM_ETHER && type != IFM_IEEE80211) return 0;

    const uint32_t previous = aurora_darwin_bound(fd, family);
    if (previous && previous != index) return 0;
    const int v4 = family == AF_INET;
    return setsockopt(fd, v4 ? IPPROTO_IP : IPPROTO_IPV6, v4 ? IP_BOUND_IF : IPV6_BOUND_IF,
                      &index, sizeof(index)) == 0 && aurora_darwin_bound(fd, family) == index;
}

// BSD netmasks can omit trailing zero bytes and have an unspecified family.
static inline int aurora_darwin_prefix(const struct sockaddr *mask, int family,
                                       const uint8_t *src, const uint8_t *dst)
{
    if (!mask || (mask->sa_family && mask->sa_family != family)) return 0;
    const size_t offset = family == AF_INET ? offsetof(struct sockaddr_in, sin_addr)
                                            : offsetof(struct sockaddr_in6, sin6_addr);
    const size_t length = family == AF_INET ? 4 : 16;
    int bits = 0;
    for (size_t i = 0; i < length && offset + i < mask->sa_len; ++i) {
        const uint8_t byte = ((const uint8_t *)mask)[offset + i];
        if ((src[i] ^ dst[i]) & byte) return 0;
        for (unsigned bit = 128; bit; bit >>= 1) {
            if (!(byte & bit)) return bits;
            ++bits;
        }
    }
    return bits;
}

// -1 rejects a missing, ambiguous or redirected source. A wildcard is valid
// only on a caller's not-yet-connected socket, never on a route probe.
static inline int aurora_darwin_source(int fd, int family, const struct ifaddrs *list,
                                       const char *name, const uint8_t *target)
{
    struct sockaddr_storage local;
    socklen_t size = sizeof(local);
    if (getsockname(fd, (struct sockaddr *)&local, &size) ||
        size < (family == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6))) return -1;
    const uint8_t *src = aurora_darwin_ip((const struct sockaddr *)&local, family);
    const size_t length = family == AF_INET ? 4 : 16;
    static const uint8_t any[16] = {0};
    if (!src) return -1;
    const int wildcard = !target && !memcmp(src, any, length);
    int score = -1;
    for (const struct ifaddrs *a = list; a; a = a->ifa_next) {
        const uint8_t *addr = aurora_darwin_ip(a->ifa_addr, family);
        if (!aurora_darwin_unicast(family, addr)) continue;
        if (target && !memcmp(addr, target, length)) return -1;
        if (target && family == AF_INET && (a->ifa_flags & IFF_BROADCAST)) {
            const uint8_t *broadcast = aurora_darwin_ip(a->ifa_broadaddr, family);
            if (broadcast && !memcmp(broadcast, target, length)) return -1;
        }
        if (!wildcard && memcmp(addr, src, length)) continue;
        if (!a->ifa_name || strcmp(a->ifa_name, name)) {
            if (!wildcard) return -1;
            continue;
        }
        if (!(a->ifa_flags & IFF_UP) || (a->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT))) return -1;
        const int bits = target ? aurora_darwin_prefix(a->ifa_netmask, family, addr, target) : 0;
        if (bits > score) score = bits;
    }
    return score;
}

static inline int aurora_bind_physical(uintptr_t fd, int family, uint32_t index)
{
    if (fd > INT_MAX || !index || (family != AF_INET && family != AF_INET6)) return 0;
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list)) return 0;
    int ok = 0;
    for (const struct ifaddrs *a = list; a; a = a->ifa_next) {
        if (aurora_darwin_link(a) != index) continue;
        ok = aurora_darwin_source((int)fd, family, list, a->ifa_name, NULL) >= 0 &&
             aurora_darwin_scope((int)fd, family, index, a->ifa_name);
        break;
    }
    freeifaddrs(list);
    return ok;
}

static inline uint32_t aurora_physical_index(int family, const void *ip)
{
    const uint8_t *target = (const uint8_t *)ip;
    if (!aurora_darwin_unicast(family, target)) return 0;
    struct sockaddr_storage storage;
    memset(&storage, 0, sizeof(storage));
    if (family == AF_INET) {
        struct sockaddr_in *v4 = (struct sockaddr_in *)&storage;
        v4->sin_len = sizeof(*v4);
        v4->sin_family = AF_INET;
        v4->sin_port = htons(48984);
        memcpy(&v4->sin_addr, ip, sizeof(v4->sin_addr));
    } else {
        struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)&storage;
        v6->sin6_len = sizeof(*v6);
        v6->sin6_family = AF_INET6;
        v6->sin6_port = htons(48984);
        memcpy(&v6->sin6_addr, ip, sizeof(v6->sin6_addr));
    }
    const struct sockaddr *dst = (const struct sockaddr *)&storage;
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list)) return 0;

    // One independent, scoped lookup per link. UDP connect sends no payload.
    // Keep kernel policy in force: never retry a failed probe without its scope.
    uint32_t selected = 0;
    int best = -1;
    for (const struct ifaddrs *a = list; a; a = a->ifa_next) {
        const uint32_t index = aurora_darwin_link(a);
        if (!index) continue;
        const int fd = socket(family, SOCK_DGRAM, IPPROTO_UDP);
        if (fd < 0) continue;
        if (aurora_darwin_scope(fd, family, index, a->ifa_name) &&
            connect(fd, dst, dst->sa_len) == 0 && aurora_darwin_bound(fd, family) == index) {
            const int score = aurora_darwin_source(fd, family, list, a->ifa_name, target);
            if (score > best) {
                best = score;
                selected = index;
            }
        }
        close(fd);
    }
    freeifaddrs(list);
    return selected;
}

#endif // macOS
#endif // Darwin
