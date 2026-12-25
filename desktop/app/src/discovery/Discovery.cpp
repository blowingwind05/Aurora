// SPDX-License-Identifier: GPL-3.0-only
#include "Discovery.h"
#include "aurora_presence.h"
#include <QVector>

#include <QCollator>
#include <QSet>

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace Aurora::Discovery {
namespace {

// Keep address families and IPv6 scopes distinct for catalog and presence keys.
QString addressKey(const QHostAddress &address)
{
    return address.toString();
}

QHostAddress normalizeMappedAddress(const QHostAddress &address)
{
    if (address.protocol() == QAbstractSocket::IPv6Protocol) {
        const QHostAddress ipv4(address.toIPv4Address());
        if (address.isEqual(ipv4, QHostAddress::ConvertV4MappedToIPv4))
            return ipv4;
    }
    return address;
}

using StreamRoutes = QHash<QString, const StreamHost *>;

struct PresenceIds {
    QVector<QUuid> values{QUuid{}};
    QHash<QUuid, int> keys;
    int key(const QUuid &id) {
        if (id.isNull()) return 0;
        auto it = keys.constFind(id);
        if (it != keys.cend()) return *it;
        const int token = values.size();
        values.append(id);
        keys.insert(id, token);
        return token;
    }
};

StreamRoutes streamRoutes(const QList<StreamHost> &hosts)
{
    StreamRoutes routes;
    for (const auto &host : hosts) {
        if (host.endpoint.port != BundledSunshinePort)
            continue;
        const auto key = addressKey(host.endpoint.address);
        if (key.isEmpty() || routes.contains(key))
            throw std::invalid_argument("Aurora stream routes require unique addresses on the bundled port");
        routes.insert(key, &host);
    }
    return routes;
}

} // namespace

bool Device::canConnect() const
{
    return lan.has_value() || tailnet.has_value();
}

bool Device::supportsPower() const
{
    return (lan && lan->supportsPower) || (tailnet && tailnet->supportsPower);
}

bool NetworkSnapshot::isAuthenticated() const
{
    return owner > 0 && !localId.trimmed().isEmpty() && !localAddress.isNull();
}

QList<QHostAddress> tailnetAddresses(const Device &peer)
{
    QList<QHostAddress> addresses;
    if (!peer.address.isNull())
        addresses.append(peer.address);
    if (!peer.alternateAddress.isNull() && addressKey(peer.alternateAddress) != addressKey(peer.address))
        addresses.append(peer.alternateAddress);
    return addresses;
}

const Device *findTailnetPeer(const NetworkSnapshot *network, const QHostAddress &source)
{
    if (!network || !network->isAuthenticated() || source.isNull())
        return nullptr;

    const auto normalized = normalizeMappedAddress(source);
    const auto key = addressKey(normalized);
    if (normalized.isLoopback() || normalized == QHostAddress::AnyIPv4 || normalized == QHostAddress::AnyIPv6 ||
        key == addressKey(normalizeMappedAddress(network->localAddress)))
        return nullptr;

    const Device *match = nullptr;
    for (const auto &peer : network->devices) {
        const auto addresses = tailnetAddresses(peer);
        const bool ownsAddress = std::any_of(addresses.cbegin(), addresses.cend(), [&key](const QHostAddress &candidate) {
            return addressKey(normalizeMappedAddress(candidate)) == key;
        });
        if (!ownsAddress)
            continue;
        if (match)
            return nullptr;
        match = &peer;
    }
    return match;
}

KnownIdentities resolveKnownIdentities(const QList<Device> &peers, const QList<PresentDevice> &present,
                                       const KnownIdentities &saved)
{
    QHash<QString, QUuid> live;
    for (const auto &device : present) {
        const auto key = addressKey(device.address);
        if (key.isEmpty() || live.contains(key))
            throw std::invalid_argument("Tailnet presence requires unique addresses");
        live.insert(key, device.id);
    }

    KnownIdentities known;
    PresenceIds ids;
    for (const auto &peer : peers) {
        const auto addresses = tailnetAddresses(peer);
        const int first = ids.key(live.value(addressKey(addresses.value(0))));
        const int alternate = ids.key(live.value(addressKey(addresses.value(1))));
        const int resolved = aurora_presence_identity(first, alternate, ids.key(saved.value(peer.id)));
        if (resolved)
            known.insert(peer.id, ids.values.at(resolved));
    }
    return known;
}

QList<QHostAddress> nearbyHostAddresses(const NetworkSnapshot &network, const KnownIdentities &known,
                                       const QString &peerId, const QList<PresentDevice> &lan)
{
    const auto identity = known.value(peerId);
    if (identity.isNull() || !network.isAuthenticated() ||
        std::none_of(network.devices.cbegin(), network.devices.cend(), [&peerId](const Device &peer) {
            return peer.id == peerId;
        }))
        return {};

    QHash<QHostAddress, QUuid> owners;
    QList<QHostAddress> candidates;
    for (const auto &device : lan) {
        if (device.address.isNull() || device.id.isNull())
            continue;
        const auto existing = owners.constFind(device.address);
        if (existing != owners.cend() && *existing != device.id)
            owners.insert(device.address, QUuid{});
        else if (existing == owners.cend())
            owners.insert(device.address, device.id);
        if (device.hosting && device.id == identity && !candidates.contains(device.address))
            candidates.append(device.address);
    }
    candidates.erase(std::remove_if(candidates.begin(), candidates.end(), [&owners, &identity](const QHostAddress &address) {
        return owners.value(address) != identity;
    }), candidates.end());
    return candidates;
}

QList<Device> merge(const QList<Device> &peers, const LanSnapshot *lan, const TailnetSnapshot *tailnet,
                    const QLocale &locale)
{
    const auto lanRoutes = lan ? streamRoutes(lan->hosts) : StreamRoutes{};
    const auto tailnetRoutes = tailnet ? streamRoutes(tailnet->hosts) : StreamRoutes{};
    PresenceIds ids;
    QVector<aurora_presence_candidate> candidates;
    QVector<const StreamHost *> routes;
    QVector<const Device *> mesh;
    QVector<QString> hosts;
    auto append = [&](const QUuid &id, const StreamHost *route, bool remote, bool live) {
        int host = 0;
        if (route) {
            while (host < hosts.size() && !sameHostIdentity(hosts.at(host), route->id))
                ++host;
            if (host == hosts.size())
                hosts.append(route->id);
            ++host;
        }
        candidates.append(aurora_presence_candidate{ids.key(id), host, remote, live, route != nullptr});
        routes.append(route);
    };
    if (lan) {
        for (const auto &item : lan->devices)
            append(item.id, item.hosting ? lanRoutes.value(addressKey(item.address)) : nullptr, false, !item.address.isNull());
    }
    const int offset = candidates.size();
    if (tailnet) {
        QSet<QString> present;
        QSet<QString> unavailable;
        for (const auto &item : tailnet->devices) {
            present.insert(addressKey(item.address));
            if (!item.hosting) unavailable.insert(addressKey(item.address));
        }
        // A Tailscale re-registration may leave an older node in the roster.
        // Pick a whole peer before assigning LAN routes. Never transfer trust,
        // credentials or endpoints from the other node.
        QHash<QUuid, int> preferred;
        const auto rank = [&](int i) {
            const auto &candidate = candidates.at(i);
            return (candidate.live ? 4 : 0) + (candidate.stream ? 2 : 0) +
                   (mesh.at(i - offset)->online ? 1 : 0);
        };
        for (const auto &peer : peers) {
            const auto id = tailnet->known.value(peer.id);
            if (id.isNull()) continue;
            bool live = false;
            const StreamHost *route = nullptr;
            for (const auto &address : tailnetAddresses(peer)) {
                const auto key = addressKey(address);
                if (!route && !unavailable.contains(key)) route = tailnetRoutes.value(key);
                live |= present.contains(key);
            }
            const int index = candidates.size();
            mesh.append(&peer);
            append(id, route, true, live);
            const int previous = preferred.value(id, -1);
            if (previous >= 0) {
                auto &old = candidates[previous];
                auto &current = candidates[index];
                // Clones can share a presence ID but serve different desktops.
                if (old.host && current.host && old.host != current.host) continue;
                if (rank(index) <= rank(previous)) {
                    current.identity = 0;
                    continue;
                }
                old.identity = 0;
            }
            preferred.insert(id, index);
        }
    }

    QVector<aurora_presence_row> rows(candidates.size());
    const auto count = aurora_presence_merge(candidates.constData(), candidates.size(), false, rows.data());
    QList<Device> devices;
    for (size_t i = 0; i < count; ++i) {
        const auto &row = rows.at(i);
        Device device;
        if (row.mesh >= 0) {
            const auto &peer = *mesh.at(row.mesh - offset);
            device.id = peer.id;
            device.name = peer.name;
            device.platform = peer.platform;
            device.address = peer.address;
            device.alternateAddress = peer.alternateAddress;
            device.ipv6Address = peer.ipv6Address;
            device.tailnetVisible = true;
            for (const auto &item : tailnet->devices) {
                if (item.id == tailnet->known.value(peer.id) && tailnetAddresses(peer).contains(item.address)
                    && !item.wallpaperRevision.isEmpty()) {
                    device.wallpaperRevision = item.wallpaperRevision;
                    break;
                }
            }
            if (const auto *route = routes.at(row.mesh)) device.tailnet = *route;
        }
        if (row.lan >= 0) {
            const auto &nearby = lan->devices.at(row.lan);
            if (row.mesh < 0) {
                device.id = QStringLiteral("lan:") + nearby.id.toString(QUuid::Id128);
                device.name = nearby.name;
                device.platform = nearby.platform;
                device.address = nearby.address;
            }
            device.lanAddress = nearby.address;
            if (!nearby.wallpaperRevision.isEmpty()) device.wallpaperRevision = nearby.wallpaperRevision;
            if (const auto *route = routes.at(row.lan)) device.lan = *route;
        }
        device.online = row.online;
        devices.append(std::move(device));
    }

    QCollator collator(locale);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::stable_sort(devices.begin(), devices.end(), [&collator](const Device &left, const Device &right) {
        if (left.canConnect() != right.canConnect())
            return left.canConnect();
        if (left.online != right.online)
            return left.online;
        return collator.compare(left.name, right.name) < 0;
    });
    return devices;
}

QList<Device> visibleDevices(const NetworkSnapshot *network, const LanSnapshot *lan,
                             const TailnetSnapshot *tailnet, const QLocale &locale)
{
    if (!network || !network->isAuthenticated())
        return {};

    auto devices = merge(network->devices, lan, tailnet, locale);
    devices.erase(std::remove_if(devices.begin(), devices.end(), [](const Device &device) {
        return !device.tailnetVisible;
    }), devices.end());
    return devices;
}

QJsonObject qtDeviceRow(const Device &device, const QString &wallpaperUrl)
{
    auto lanAddress = device.lanAddress;
    if (lanAddress.isNull() && device.lan)
        lanAddress = device.lan->endpoint.address;
    const auto tailnetAddress = device.tailnet ? device.tailnet->endpoint.address
        : device.tailnetVisible ? device.address : QHostAddress{};

    return {
        {QStringLiteral("deviceId"), device.id},
        {QStringLiteral("displayName"), device.name},
        {QStringLiteral("online"), device.online},
        {QStringLiteral("canConnect"), device.canConnect()},
        {QStringLiteral("supportsPower"), device.supportsPower()},
        {QStringLiteral("canQueryPower"), device.canQueryPower()},
        {QStringLiteral("lanAddress"), lanAddress.toString()},
        {QStringLiteral("tailscaleAddress"), tailnetAddress.toString()},
        {QStringLiteral("ipv6Address"), device.ipv6Address},
        {QStringLiteral("wallpaperUrl"), wallpaperUrl}
    };
}

bool sameHostIdentity(const QString &first, const QString &second)
{
    if (first.size() != second.size() || first.isNull() != second.isNull())
        return false;

    // OrdinalIgnoreCase uses simple uppercase mapping without folding ASCII into non-ASCII.
    for (decltype(first.size()) i = 0; i < first.size(); ++i) {
        uint left = first.at(i).unicode();
        uint right = second.at(i).unicode();
        if ((left < 0x80) != (right < 0x80))
            return false;
        if (QChar::isHighSurrogate(left) && QChar::isHighSurrogate(right) && i + 1 < first.size()) {
            const uint leftTrail = first.at(i + 1).unicode();
            const uint rightTrail = second.at(i + 1).unicode();
            if (QChar::isLowSurrogate(leftTrail) && QChar::isLowSurrogate(rightTrail)) {
                left = QChar::surrogateToUcs4(left, leftTrail);
                right = QChar::surrogateToUcs4(right, rightTrail);
                ++i;
            }
        }
        if (QChar::toUpper(left) != QChar::toUpper(right))
            return false;
    }
    return true;
}

std::optional<RouteSelection> chooseRoute(const Device &device, const RouteProbe &probe,
                                          RouteRequirement requirement)
{
    for (const auto *route : {&device.lan, &device.tailnet}) {
        if (!*route)
            continue;
        auto current = probe(**route);
        if (current && sameHostIdentity(current->id, (*route)->id) &&
            (requirement != RouteRequirement::Power || current->supportsPower))
            return RouteSelection{**route, std::move(*current)};
    }
    return std::nullopt;
}

} // namespace Aurora::Discovery
