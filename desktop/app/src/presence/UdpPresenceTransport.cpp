// SPDX-License-Identifier: GPL-3.0-only
#include "UdpPresenceTransport.h"
#include "PresenceAddress.h"
#include "../platform/DirectNetwork.h"
#include "../../../../shared/protocol/aurora_presence.h"

#include <QNetworkDatagram>
#include <QCryptographicHash>
#include <QNetworkProxy>
#include <QSet>
#include <QTimer>
#include <QUdpSocket>

#include <algorithm>
#include <utility>

namespace Aurora::Presence {
namespace {

using Detail::isEndpointAddress;
using Detail::normalizeMappedAddress;
using aurora::tailscale::BackendState;

constexpr int ReceiveBatchSize = 64;

quint32 broadcastFor(const LanSubnet &link)
{
    if (link.address.protocol() != QAbstractSocket::IPv4Protocol ||
        link.mask.protocol() != QAbstractSocket::IPv4Protocol) return 0;
    return aurora_lan_broadcast(link.address.toIPv4Address(), link.mask.toIPv4Address());
}

bool canBind(const QHostAddress &binding, QAbstractSocket::NetworkLayerProtocol family)
{
    return binding.protocol() == family && !binding.isNull();
}

bool listen(QUdpSocket &socket, const QHostAddress &binding, QAbstractSocket::NetworkLayerProtocol family)
{
    return socket.state() == QAbstractSocket::BoundState ||
        (canBind(binding, family) && socket.bind(binding, Port, QUdpSocket::DontShareAddress));
}

} // namespace

bool LanSubnet::isUsable() const
{
    return broadcastFor(*this) != 0;
}

QHostAddress LanSubnet::broadcastAddress() const
{
    const auto broadcast = broadcastFor(*this);
    return broadcast ? QHostAddress(broadcast) : QHostAddress{};
}

bool LanSubnet::contains(const QHostAddress &remote) const
{
    const auto candidate = normalizeMappedAddress(remote);
    return isUsable() && candidate.protocol() == QAbstractSocket::IPv4Protocol &&
           aurora_lan_contains(address.toIPv4Address(), mask.toIPv4Address(), candidate.toIPv4Address());
}

bool LanSubnet::operator==(const LanSubnet &other) const
{
    return address == other.address && mask == other.mask && interfaceIndex == other.interfaceIndex;
}

struct UdpPresenceTransport::Plan
{
    QHostAddress source;
    QList<QHostAddress> destinations;
    std::optional<LanSubnet> subnet;
    bool retry = false;
};

struct UdpPresenceTransport::ProbeSocket : QObject
{
    ProbeSocket(DatagramProbe probe, QObject *parent)
        : QObject(parent), socket(this), probe(std::move(probe))
    {
        socket.setProxy(QNetworkProxy::NoProxy);
    }

    QUdpSocket socket;
    DatagramProbe probe;
    bool done = false;
};

struct UdpPresenceTransport::Scan : QObject
{

    Scan(quint64 requestId, quint64 policyRevision, QObject *parent)
        : QObject(parent), id(requestId), revision(policyRevision), deadline(this)
    {
        deadline.setSingleShot(true);
        deadline.setTimerType(Qt::PreciseTimer);
    }

    const quint64 id;
    const quint64 revision;
    QTimer deadline;
    QList<ProbeSocket *> groups;
    bool socketError = false;
    bool announced = false;
};

UdpPresenceTransport::UdpPresenceTransport(const Announcement &local, const UdpBindings &bindings, QObject *parent)
    : QObject(parent), local_(local), bindings_(bindings), ipv4_(new QUdpSocket(this)), ipv6_(new QUdpSocket(this))
{
    qRegisterMetaType<ScanResult>();
    for (auto *socket : {ipv4_, ipv6_}) {
        socket->setProxy(QNetworkProxy::NoProxy);
        connect(socket, &QUdpSocket::readyRead, this, [this, socket] { drainRequests(socket); });
    }
}

ListenerState UdpPresenceTransport::startResponding()
{
    if (local_.id.isNull())
        return {};
    return {listen(*ipv4_, bindings_.ipv4, QAbstractSocket::IPv4Protocol),
            listen(*ipv6_, bindings_.ipv6, QAbstractSocket::IPv6Protocol)};
}

void UdpPresenceTransport::stopResponding()
{
    ipv4_->close();
    ipv6_->close();
}

void UdpPresenceTransport::updateAnnouncement(const QString &name, Platform platform, bool hosting, const QByteArray &revision)
{
    local_.name = name;
    local_.platform = platform;
    local_.hosting = hosting;
    local_.wallpaperRevision = revision;
}

void UdpPresenceTransport::updateAccess(const QList<LanSubnet> &lan, const aurora::tailscale::Status *systemTailnet,
                                        quint64 accountGeneration)
{
    if (accountGeneration < generation_)
        return;

    QList<LanSubnet> links;
    for (const auto &link : lan) {
        if (link.isUsable() && !links.contains(link))
            links.append(link);
    }

    std::optional<aurora::tailscale::AccountIdentity> account;
    QHostAddress accountAddress;
    QHash<QString, QString> peers;
    if (systemTailnet && systemTailnet->state == BackendState::Connected && systemTailnet->account &&
        systemTailnet->account->ownerId > 0 && !systemTailnet->account->nodeId.trimmed().isEmpty() &&
        !systemTailnet->account->tailnetId.trimmed().isEmpty() && isEndpointAddress(systemTailnet->localAddress)) {
        account = systemTailnet->account;
        accountAddress = normalizeMappedAddress(systemTailnet->localAddress);
        const auto localKey = accountAddress.toString();
        QSet<QString> ambiguous;
        for (const auto &peer : systemTailnet->peers) {
            if (peer.nodeId.trimmed().isEmpty() || peer.nodeId == account->nodeId)
                continue;
            for (const auto &candidate : {peer.address, peer.alternateAddress}) {
                const auto address = normalizeMappedAddress(candidate);
                const auto key = address.toString();
                if (!isEndpointAddress(address) || key == localKey || ambiguous.contains(key))
                    continue;
                const auto existing = peers.constFind(key);
                if (existing != peers.cend() && existing.value() != peer.nodeId) {
                    peers.remove(key);
                    ambiguous.insert(key);
                } else {
                    peers.insert(key, peer.nodeId);
                }
            }
        }
    }

    if (links == lan_ && account == account_ && accountAddress.toString() == accountAddress_.toString() &&
        peers == tailnetPeers_ && accountGeneration == generation_)
        return;

    lan_ = std::move(links);
    account_ = std::move(account);
    accountAddress_ = accountAddress;
    tailnetPeers_ = std::move(peers);
    generation_ = accountGeneration;
    ++revision_;
    const auto active = scans_.values();
    for (auto *scan : active)
        finish(scan, ScanStatus::AccessChanged);
}

bool UdpPresenceTransport::allows(const QHostAddress &source) const
{
    return tailnetPeers_.contains(source.toString()) ||
        std::any_of(lan_.cbegin(), lan_.cend(), [&source](const LanSubnet &link) { return link.contains(source); });
}

void UdpPresenceTransport::drainRequests(QUdpSocket *socket)
{
    for (int i = 0; i < ReceiveBatchSize && socket->hasPendingDatagrams(); ++i) {
        const auto datagram = socket->receiveDatagram(PacketSize + 1);
        if (!datagram.isValid() || datagram.senderPort() <= 0)
            continue;

        const auto packet = datagram.data();
        if (!aurora_presence_matches(reinterpret_cast<const uint8_t *>(packet.constData()), packet.size(), 1))
            continue;
        bool allowed = false;
        const auto reply = answerDatagram(packet, local_, datagram.senderAddress(),
            [this, &allowed](const QHostAddress &source) { return allowed = allows(source); });
        const bool sent = !reply.isEmpty() &&
            socket->writeDatagram(reply, datagram.senderAddress(), static_cast<quint16>(datagram.senderPort())) == reply.size();
        const auto peer = tailnetPeers_.value(normalizeMappedAddress(datagram.senderAddress()).toString());
        if (!reply.isEmpty() && !peer.isEmpty())
            emit peerInquiry(peer);
        const auto trace = QCryptographicHash::hash(packet, QCryptographicHash::Sha256).left(6).toHex();
        emit probeHandled(trace, allowed, !reply.isEmpty(), sent,
                          !reply.isEmpty() && !sent ? int(socket->error()) : 0, local_.hosting);
    }

    if (socket->hasPendingDatagrams())
        QTimer::singleShot(0, socket, [this, socket] { drainRequests(socket); });
}

quint64 UdpPresenceTransport::probeLan()
{
    QList<Plan> plans;
    if (canBind(bindings_.ipv4, QAbstractSocket::IPv4Protocol)) {
        for (const auto &link : std::as_const(lan_)) {
            if (bindings_.ipv4 == QHostAddress::AnyIPv4 || bindings_.ipv4 == link.address)
                plans.append(Plan{link.address, {link.broadcastAddress()}, link});
        }
    }
    return queueScan(std::move(plans));
}

quint64 UdpPresenceTransport::probePeers(const QList<QHostAddress> &targets, bool retry)
{
    Plan ipv4{bindings_.ipv4, {}, std::nullopt, retry};
    Plan ipv6{bindings_.ipv6, {}, std::nullopt, retry};
    QSet<QString> seen;
    for (const auto &target : targets) {
        const auto address = normalizeMappedAddress(target);
        const auto key = address.toString();
        if (!isEndpointAddress(address) || !allows(address) || seen.contains(key))
            continue;
        const bool v4 = address.protocol() == QAbstractSocket::IPv4Protocol;
        auto &plan = v4 ? ipv4 : ipv6;
        if (!canBind(plan.source, address.protocol()))
            continue;
        seen.insert(key);
        plan.destinations.append(address);
    }

    QList<Plan> plans;
    if (!ipv4.destinations.isEmpty())
        plans.append(std::move(ipv4));
    if (!ipv6.destinations.isEmpty())
        plans.append(std::move(ipv6));
    return queueScan(std::move(plans));
}

quint64 UdpPresenceTransport::queueScan(QList<Plan> plans)
{
    auto *scan = new Scan(++nextRequest_, revision_, this);
    scans_.insert(scan->id, scan);
    QTimer::singleShot(0, scan, [this, scan, plans = std::move(plans)] {
        if (scans_.contains(scan->id))
            beginScan(scan, plans);
    });
    return scan->id;
}

void UdpPresenceTransport::beginScan(Scan *scan, const QList<Plan> &plans)
{
    QDeadlineTimer launchWindow(ProbeTimeoutMs, Qt::PreciseTimer);
    connect(&scan->deadline, &QTimer::timeout, scan, [this, scan] {
        finish(scan, scan->socketError ? ScanStatus::SocketError : ScanStatus::Complete);
    });
    scan->deadline.start(ProbeTimeoutMs);

    for (const auto &plan : plans) {
        const auto remaining = static_cast<int>(launchWindow.remainingTime());
        if (!remaining)
            break;

        auto probe = plan.subnet
            ? DatagramProbe::lan(local_.id, [subnet = *plan.subnet](const QHostAddress &source) {
                return subnet.contains(source) && DirectNetwork::routeAvailable(source);
            }, remaining)
            : DatagramProbe::unicast(local_.id, plan.destinations, remaining);
        if (!probe.remainingMilliseconds())
            continue;

        auto *group = new ProbeSocket(std::move(probe), scan);
        if (!group->socket.bind(plan.source, 0, QUdpSocket::DontShareAddress) ||
            (plan.subnet && !DirectNetwork::bindLanProbe(group->socket.socketDescriptor(), plan.subnet->interfaceIndex))) {
            scan->socketError = true;
            delete group;
            continue;
        }

        scan->groups.append(group);
        connect(&group->socket, &QUdpSocket::readyRead, scan,
                [this, scan, group] { drainReplies(scan, group); });
        const auto &targets = plan.destinations;
        bool sent = false;
        for (const auto &destination : targets) {
            if (!group->probe.remainingMilliseconds())
                break;
            const auto bytes = group->socket.writeDatagram(group->probe.request(), destination, Port);
            if (bytes == PacketSize)
                sent = true;
            else
                scan->socketError = true;
        }
        // A cold tailnet path may miss the first UDP datagram. Never repeat
        // broadcasts or extend the scan deadline, and skip peers already seen.
        if (sent && plan.retry) {
            QTimer::singleShot(240, scan, [this, scan, group, targets] {
                if (scan->revision != revision_ || !scans_.contains(scan->id) || group->done)
                    return;
                QSet<QString> replied;
                for (const auto &reply : group->probe.replies())
                    replied.insert(reply.address.toString());
                for (const auto &target : targets) {
                    if (!group->probe.remainingMilliseconds()) break;
                    if (!replied.contains(target.toString()))
                        group->socket.writeDatagram(group->probe.request(), target, Port);
                }
            });
        }
        if (!sent) {
            group->done = true;
            group->socket.close();
        }
    }
    finishIfComplete(scan);
}

void UdpPresenceTransport::drainReplies(Scan *scan, ProbeSocket *group)
{
    if (!scans_.contains(scan->id) || group->done)
        return;

    auto &socket = group->socket;
    auto &probe = group->probe;
    for (int i = 0; i < ReceiveBatchSize && probe.remainingMilliseconds() && socket.hasPendingDatagrams(); ++i) {
        const auto datagram = socket.receiveDatagram(PacketSize + 1);
        if (datagram.isValid() && datagram.senderPort() > 0 &&
            probe.addReply(datagram.data(), datagram.senderAddress(), static_cast<quint16>(datagram.senderPort())) &&
            !scan->announced) {
            scan->announced = true;
            QTimer::singleShot(0, scan, [this, scan, first = probe.replies().first()] {
                if (scan->revision == revision_ && scans_.contains(scan->id))
                    emit firstReply(scan->id, first);
            });
        }
    }
    if (!probe.remainingMilliseconds()) {
        group->done = true;
        socket.close();
        finishIfComplete(scan);
    } else if (socket.hasPendingDatagrams()) {
        QTimer::singleShot(0, scan, [this, scan, group] { drainReplies(scan, group); });
    }
}

void UdpPresenceTransport::finishIfComplete(Scan *scan)
{
    if (std::all_of(scan->groups.cbegin(), scan->groups.cend(), [](const ProbeSocket *group) { return group->done; }))
        finish(scan, scan->socketError ? ScanStatus::SocketError : ScanStatus::Complete);
}

void UdpPresenceTransport::cancelScan(quint64 requestId)
{
    if (auto *scan = scans_.value(requestId))
        finish(scan, ScanStatus::Cancelled);
}

void UdpPresenceTransport::finish(Scan *scan, ScanStatus status)
{
    if (!scans_.remove(scan->id))
        return;
    scan->deadline.stop();

    ScanResult result{status, {}};
    QSet<QString> seen;
    for (auto *group : std::as_const(scan->groups)) {
        group->socket.close();
        if (status == ScanStatus::AccessChanged)
            continue;
        for (const auto &reply : group->probe.replies()) {
            const auto key = reply.address.toString();
            if (!seen.contains(key)) {
                seen.insert(key);
                result.replies.append(reply);
            }
        }
    }

    QTimer::singleShot(0, this, [this, id = scan->id, revision = scan->revision, result = std::move(result)] {
        if (revision != revision_)
            emit scanFinished(id, {ScanStatus::AccessChanged, {}});
        else
            emit scanFinished(id, result);
    });
    scan->deleteLater();
}

} // namespace Aurora::Presence
