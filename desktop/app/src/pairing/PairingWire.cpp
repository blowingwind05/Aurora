// SPDX-License-Identifier: GPL-3.0-only
#include "PairingWire.h"

#include <QMessageAuthenticationCode>
#include <QDeadlineTimer>
#include <QtEndian>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QTcpSocket>

#include <cstring>

namespace Aurora::Pairing {
namespace {
const auto proxyMagic = QByteArrayLiteral("\r\n\r\n\0\r\nQUIT\n");
const auto grantCapability = QByteArrayLiteral("AURORA-GRANT/1\0\0");
const auto grantInstanceTag = QByteArrayLiteral("ACG1");
constexpr int grantInstanceSize = 12;

QByteArray proof(const QByteArray &purpose, const QByteArray &key, const QByteArray &challenge,
                 const QByteArray &payload = {})
{
    if (key.size() != BridgeKeySize || challenge.size() != BridgeKeySize)
        return {};
    return QMessageAuthenticationCode::hash(purpose + challenge + payload, key, QCryptographicHash::Sha256);
}

bool matchesProof(const QByteArray &first, const QByteArray &second)
{
    if (first.size() != BridgeKeySize || second.size() != BridgeKeySize)
        return false;
    unsigned char difference = 0;
    for (int i = 0; i < BridgeKeySize; ++i)
        difference |= static_cast<unsigned char>(first.at(i) ^ second.at(i));
    return difference == 0;
}

QHostAddress addressFromBytes(const char *bytes, int length)
{
    if (length == 4)
        return QHostAddress(qFromBigEndian<quint32>(bytes));
    static const unsigned char mappedPrefix[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255};
    if (std::memcmp(bytes, mappedPrefix, sizeof mappedPrefix) == 0)
        return QHostAddress(qFromBigEndian<quint32>(bytes + sizeof mappedPrefix));
    Q_IPV6ADDR address{};
    std::memcpy(address.c, bytes, sizeof address.c);
    return QHostAddress(address);
}

}

bool globalIpv6(const QHostAddress &address)
{
    return address.protocol() == QAbstractSocket::IPv6Protocol && address.scopeId().isEmpty() &&
        (address.toIPv6Address().c[0] & 0xe0) == 0x20;
}

QList<QHostAddress> listeningPublicIpv6()
{
    QList<QHostAddress> addresses;
    for (const auto &link : QNetworkInterface::allInterfaces()) {
        const auto flags = link.flags();
        if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning) ||
            (flags & QNetworkInterface::IsLoopBack)) continue;
        for (const auto &entry : link.addressEntries()) {
            const auto ip = entry.ip();
            if (globalIpv6(ip) && !addresses.contains(ip) &&
                (!entry.isLifetimeKnown() || !entry.validityLifetime().hasExpired()))
                addresses.append(ip);
        }
    }
    if (addresses.isEmpty()) return {};
    // Do not advertise an old IPv4-only host. Check only local listeners;
    // a public route still requires the controller's pinned HTTPS probes.
    for (quint16 port : {48984, 49010}) {
        QTcpSocket check;
        check.setProxy(QNetworkProxy::NoProxy);
        check.connectToHost(QHostAddress::LocalHostIPv6, port);
        if (!check.waitForConnected(40)) return {};
        check.abort();
    }
    return addresses;
}

QByteArray requestFrame(RequestKind kind)
{
    uint8_t frame[AURORA_PAIR_REQUEST_SIZE];
    const auto size = aurora_pairing_request_frame(static_cast<aurora_pair_request_kind_t>(kind), frame, sizeof frame);
    return QByteArray(reinterpret_cast<const char *>(frame), int(size));
}

std::optional<RequestKind> parseRequestFrame(const QByteArray &frame)
{
    aurora_pair_request_kind_t kind;
    if (!aurora_pairing_parse_request(reinterpret_cast<const uint8_t *>(frame.constData()), frame.size(), &kind))
        return std::nullopt;
    return static_cast<RequestKind>(kind);
}

QByteArray hostIdentityFrame(const QByteArray &certificateSha256)
{
    uint8_t frame[AURORA_HOST_IDENTITY_FRAME_SIZE];
    if (!aurora_pairing_encode_host_identity(reinterpret_cast<const uint8_t *>(certificateSha256.constData()),
                                              certificateSha256.size(), frame))
        return {};
    return QByteArray(reinterpret_cast<const char *>(frame), sizeof frame);
}

QByteArray parseHostIdentityFrame(const QByteArray &frame)
{
    uint8_t digest[AURORA_SHA256_SIZE];
    if (!aurora_pairing_parse_host_identity(reinterpret_cast<const uint8_t *>(frame.constData()), frame.size(), digest))
        return {};
    return QByteArray(reinterpret_cast<const char *>(digest), sizeof digest);
}

QByteArray hostRoutesFrame(const QByteArray &certificateSha256, const QList<QHostAddress> &addresses,
    bool supportsClientGrant, const QByteArray &grantInstance)
{
    if (certificateSha256.size() != HostCertificateSha256Size)
        return {};

    QByteArray frame(HostRoutesFrameSize, '\0');
    frame[0] = '\3';
    std::memcpy(frame.data() + 1, certificateSha256.constData(), HostCertificateSha256Size);
    // Legacy readers only read the advertised address count and ignore unused slots.
    const int maxRoutes = supportsClientGrant ? HostRouteLimit - 1 : HostRouteLimit;
    QList<QHostAddress> added;
    for (const auto &address : addresses) {
        if (added.size() == maxRoutes)
            break;
        if (!globalIpv6(address) || added.contains(address))
            continue;
        const auto bytes = address.toIPv6Address();
        std::memcpy(frame.data() + HostIdentityFrameSize + 1 + added.size() * 16, bytes.c, 16);
        added.append(address);
    }
    frame[HostIdentityFrameSize] = char(added.size());
    if (supportsClientGrant)
        std::memcpy(frame.data() + frame.size() - grantCapability.size(), grantCapability.constData(), grantCapability.size());
    if (supportsClientGrant && added.size() <= HostRouteLimit - 2 && grantInstance.size() == grantInstanceSize) {
        // An unused address slot can carry a launch identity without consuming any advertised route.
        const auto extension = grantInstanceTag + grantInstance;
        std::memcpy(frame.data() + frame.size() - 32, extension.constData(), extension.size());
    }
    return frame;
}

static HostRoutes toHostRoutes(const aurora_host_routes_t &wire)
{
    HostRoutes result{QByteArray(reinterpret_cast<const char *>(wire.cert_sha256), AURORA_SHA256_SIZE), {}};
    result.supportsClientGrant = wire.supports_client_grant;
    if (wire.has_grant_instance)
        result.grantInstance = QByteArray(reinterpret_cast<const char *>(wire.grant_instance), AURORA_GRANT_INSTANCE_SIZE);
    for (int i = 0; i < wire.ipv6_count; ++i) {
        Q_IPV6ADDR bytes{};
        std::memcpy(bytes.c, wire.public_ipv6[i], sizeof(bytes.c));
        result.publicIpv6.append(QHostAddress(bytes));
    }
    return result;
}

std::optional<HostRoutes> parseHostRoutesFrame(const QByteArray &frame)
{
    aurora_host_routes_t wire{};
    if (!aurora_pairing_parse_host_routes(reinterpret_cast<const uint8_t *>(frame.constData()), frame.size(), &wire))
        return {};
    return toHostRoutes(wire);
}

QByteArray clientGrantInstance(const QString &sunshineSession)
{
    if (sunshineSession.isEmpty())
        return {};
    return QCryptographicHash::hash(QByteArrayLiteral("aurora-grant-instance/1\0") + sunshineSession.toUtf8(),
                                    QCryptographicHash::Sha256).left(grantInstanceSize);
}

QByteArray grantChallenge(const QByteArray &nonce, const QByteArray &hostFingerprint,
    qint64 owner, const QString &tailnet, const QString &hostNode, const QString &clientNode,
    const QList<QHostAddress> &addresses, const QByteArray &grantInstance)
{
    if (nonce.size() != ClientProof::DigestSize || nonce == QByteArray(nonce.size(), '\0') ||
        hostFingerprint.size() != HostCertificateSha256Size || owner <= 0 || hostNode == clientNode)
        return {};
    const auto network = tailnet.toUtf8(), host = hostNode.toUtf8(), client = clientNode.toUtf8();
    QByteArray scope(AURORA_GRANT_SCOPE_MAX, '\0');
    const auto size = aurora_grant_scope(owner, network.constData(), network.size(),
        host.constData(), host.size(), client.constData(), client.size(),
        reinterpret_cast<uint8_t *>(scope.data()), scope.size());
    if (!size) return {};
    scope.resize(int(size));
    return QByteArray(1, '\4') + nonce + hostFingerprint +
        QCryptographicHash::hash(scope, QCryptographicHash::Sha256) +
        hostRoutesFrame(hostFingerprint, addresses, !grantInstance.isEmpty(), grantInstance);
}

std::optional<ClientGrantOffer> parseGrantChallenge(const QByteArray &frame)
{
    aurora_grant_challenge_t wire{};
    if (!aurora_pairing_parse_grant_challenge(reinterpret_cast<const uint8_t *>(frame.constData()), frame.size(), &wire))
        return {};
    return ClientGrantOffer{QByteArray(reinterpret_cast<const char *>(wire.challenge), AURORA_CHALLENGE_SIZE),
                            toHostRoutes(wire.routes)};
}

QByteArray grantProofFrame(const GrantProof &proof)
{
    if (proof.certificate.isEmpty() || proof.certificate.size() > ClientProof::MaxCertificateBytes ||
        proof.signature.isEmpty() || proof.signature.size() > ClientProof::MaxSignatureBytes)
        return {};
    QByteArray frame(GrantProofHeaderSize + proof.certificate.size() + proof.signature.size(), '\0');
    const auto size = aurora_pairing_encode_grant_proof(
        reinterpret_cast<const uint8_t *>(proof.certificate.constData()), proof.certificate.size(),
        reinterpret_cast<const uint8_t *>(proof.signature.constData()), proof.signature.size(),
        reinterpret_cast<uint8_t *>(frame.data()), frame.size());
    return size ? frame : QByteArray{};
}

int grantProofFrameSize(const QByteArray &header)
{
    if (header.size() != GrantProofHeaderSize)
        return 0;
    const auto certificate = qFromBigEndian<quint16>(header.constData());
    const auto signature = qFromBigEndian<quint16>(header.constData() + 2);
    if (!certificate || certificate > ClientProof::MaxCertificateBytes ||
        !signature || signature > ClientProof::MaxSignatureBytes)
        return 0;
    return GrantProofHeaderSize + certificate + signature;
}

std::optional<GrantProof> parseGrantProof(const QByteArray &frame)
{
    if (frame.size() < GrantProofHeaderSize || grantProofFrameSize(frame.left(GrantProofHeaderSize)) != frame.size())
        return {};
    const auto certificate = qFromBigEndian<quint16>(frame.constData());
    return GrantProof{frame.mid(GrantProofHeaderSize, certificate), frame.mid(GrantProofHeaderSize + certificate)};
}

QByteArray grantReplyFrame(GrantReply reply)
{
    uint8_t byte;
    if (!aurora_pairing_encode_grant_reply(static_cast<aurora_grant_reply_t>(reply), &byte))
        return {};
    return QByteArray(1, char(byte));
}

std::optional<GrantReply> parseGrantReply(const QByteArray &frame)
{
    const auto reply = aurora_pairing_parse_grant_reply(reinterpret_cast<const uint8_t *>(frame.constData()), frame.size());
    if (reply == AURORA_GRANT_REPLY_INVALID)
        return std::nullopt;
    return static_cast<GrantReply>(reply);
}

QByteArray dialProof(const QByteArray &key, const QByteArray &challenge)
{
    return proof(QByteArrayLiteral(AURORA_PAIR_DIAL_DOMAIN), key, challenge);
}

Offer parseOffer(const QByteArray &frame)
{
    aurora_pair_offer_t offer;
    if (!aurora_pairing_parse_offer(reinterpret_cast<const uint8_t *>(frame.constData()), frame.size(), &offer))
        return {};
    if (offer.rejected)
        return {Offer::State::Rejected, {}, {}};
    return {Offer::State::Ready, QByteArray(offer.marker), QByteArray(offer.pin)};
}

std::optional<EmbeddedSources> verifyEmbeddedSources(const QByteArray &frame, const QByteArray &key,
                                                      const QByteArray &challenge)
{
    const auto family = frame.isEmpty() ? 0 : frame[0];
    const int peerLength = family == 4 ? 4 : family == 6 ? 16 : 0;
    const int payloadSize = 1 + peerLength + 4;
    if (peerLength == 0 || frame.size() != payloadSize + BridgeKeySize ||
        !matchesProof(frame.right(BridgeKeySize),
                      proof(QByteArrayLiteral("AURORA/PAIR/HOST/1"), key, challenge, frame.left(payloadSize))))
        return std::nullopt;

    const auto peer = addressFromBytes(frame.constData() + 1, peerLength);
    const auto sunshine = addressFromBytes(frame.constData() + 1 + peerLength, 4);
    if (!sunshine.isLoopback() || peer.isLoopback())
        return std::nullopt;
    return EmbeddedSources{peer, sunshine};
}

std::optional<ProxySource> parseProxySource(const QByteArray &frame)
{
    if (frame.size() < 16 || !frame.startsWith(proxyMagic) || frame[12] != 0x21)
        return std::nullopt;
    const int addressLength = frame[13] == 0x11 ? 4 : frame[13] == 0x21 ? 16 : 0;
    const auto size = qFromBigEndian<quint16>(frame.constData() + 14);
    if (!addressLength || size < addressLength * 2 + 4 || size > 512 || frame.size() != size + 16)
        return std::nullopt;
    const auto *addresses = frame.constData() + 16;
    return ProxySource{addressFromBytes(addresses, addressLength),
                       qFromBigEndian<quint16>(addresses + addressLength * 2)};
}

}
