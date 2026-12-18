// SPDX-License-Identifier: GPL-3.0-only
#include "Status.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QVariant>

#include <algorithm>
#include <utility>

namespace aurora::tailscale {

// Qt stores decimal int64 tokens exactly, but it can also round a fractional
// or exponential token to an integer. Discard those tokens before reading IDs.
// The original document is parsed first so this cannot repair malformed JSON.
QJsonObject detail::exactIntegerObject(const QByteArray &line, const QJsonObject &original)
{
    if (original.isEmpty())
        return {};

    const auto digit = [](char ch) { return ch >= '0' && ch <= '9'; };
    QByteArray normalized;
    const auto size = line.size();
    decltype(line.size()) copied = 0;
    for (decltype(line.size()) pos = 0; pos < size;) {
        const char ch = line.at(pos++);
        if (ch == '"') {
            while (pos < size) {
                const char next = line.at(pos++);
                if (next == '"')
                    break;
                if (next == '\\' && pos < size)
                    ++pos;
            }
        } else if (digit(ch) || ch == '-') {
            const auto start = pos - 1;
            while (pos < size && digit(line.at(pos)))
                ++pos;
            if (pos == size || (line.at(pos) != '.' && line.at(pos) != 'e' && line.at(pos) != 'E'))
                continue;
            while (pos < size && (digit(line.at(pos)) || QByteArrayLiteral(".eE+-").contains(line.at(pos))))
                ++pos;
            normalized.append(line.constData() + copied, start - copied);
            normalized.append("null");
            copied = pos;
        }
    }
    if (!copied)
        return original;
    normalized.append(line.constData() + copied, size - copied);
    return QJsonDocument::fromJson(normalized).object();
}

namespace {

std::optional<qint64> integer(const QJsonValue &value)
{
    if (!value.isDouble())
        return std::nullopt;
    const auto variant = value.toVariant();
    if (variant.userType() != QMetaType::LongLong)
        return std::nullopt;
    return variant.toLongLong();
}

QString label(const QJsonObject &object, const char *key)
{
    return object.value(QLatin1String(key)).toString().trimmed();
}

QString stableId(const QJsonObject &object, const char *key)
{
    const auto value = object.value(QLatin1String(key)).toString();
    if (value.isEmpty() || value != value.trimmed())
        return {};
    for (const auto ch : value) {
        if (ch.isSpace() || !ch.isPrint())
            return {};
    }
    return value;
}

bool isPersonalNode(const QJsonObject &node)
{
    const auto tags = node.value(QLatin1String("Tags"));
    const auto shared = node.value(QLatin1String("ShareeNode"));
    const auto sharer = node.value(QLatin1String("AltSharerUserID"));
    return (tags.isUndefined() || tags.isNull() || (tags.isArray() && tags.toArray().isEmpty())) &&
        (shared.isUndefined() || (shared.isBool() && !shared.toBool())) &&
        (sharer.isUndefined() || integer(sharer) == 0);
}

BackendState backendState(const QString &state)
{
    const auto name = state.toUtf8();
    return static_cast<BackendState>(aurora_tailnet_state(name.constData(), name.size()));
}

QUrl officialLoginUrl(const QString &raw)
{
    const QUrl url(raw, QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QLatin1String("https") || url.host() != QLatin1String("login.tailscale.com") ||
            url.port(443) != 443 || url.authority(QUrl::FullyEncoded).contains(QLatin1Char('@')) ||
            !url.path(QUrl::FullyEncoded).startsWith(QLatin1String("/a/"))) {
        return {};
    }
    return url;
}

bool isNodeAddress(const QString &literal, const QHostAddress &address)
{
    if (literal.contains(QLatin1Char('%'))) return false;
    if (address.protocol() == QAbstractSocket::IPv4Protocol)
        return literal == address.toString() && aurora_ipv4_kind(address.toIPv4Address()) == AURORA_ADDRESS_TAILNET_NODE;
    if (address.protocol() != QAbstractSocket::IPv6Protocol) return false;
    const auto bytes = address.toIPv6Address();
    return aurora_address_kind(bytes.c, sizeof(bytes.c)) == AURORA_ADDRESS_TAILNET_NODE;
}

struct Addresses
{
    QHostAddress ipv4;
    QHostAddress ipv6;

    QHostAddress preferred() const { return ipv4.isNull() ? ipv6 : ipv4; }
};

Addresses nodeAddresses(const QJsonValue &list, const Addresses &local = {})
{
    Addresses result;
    for (const auto &value : list.toArray()) {
        const auto literal = value.toString();
        const QHostAddress address(literal);
        if (!isNodeAddress(literal, address) || address == local.ipv4 || address == local.ipv6)
            continue;
        auto &first = address.protocol() == QAbstractSocket::IPv4Protocol ? result.ipv4 : result.ipv6;
        if (first.isNull())
            first = address;
    }
    return result;
}

QVector<Peer> readPeers(const QJsonObject &peers, const AccountIdentity &account, const Addresses &local)
{
    QHash<QString, int> appearances;
    QVector<Peer> devices;
    for (auto entry = peers.constBegin(); entry != peers.constEnd(); ++entry) {
        const auto peer = entry.value().toObject();
        const auto id = stableId(peer, "ID");
        if (id.isEmpty() || id == account.nodeId || integer(peer.value(QLatin1String("UserID"))) != account.ownerId ||
                !isPersonalNode(peer))
            continue;
        ++appearances[id];
        const auto addresses = nodeAddresses(peer.value(QLatin1String("TailscaleIPs")), local);
        if (addresses.preferred().isNull())
            continue;

        auto name = label(peer, "HostName");
        if (name.isEmpty()) {
            name = label(peer, "DNSName");
            while (name.endsWith(QLatin1Char('.')))
                name.chop(1);
        }
        devices.append(Peer{id, name.isEmpty() ? id : name, label(peer, "OS"), addresses.preferred(),
            addresses.ipv4.isNull() ? QHostAddress() : addresses.ipv6, peer.value(QLatin1String("Online")).toBool()});
    }
    devices.erase(std::remove_if(devices.begin(), devices.end(), [&appearances](const Peer &peer) {
        return appearances.value(peer.nodeId) != 1;
    }), devices.end());
    std::sort(devices.begin(), devices.end(), [](const Peer &a, const Peer &b) {
        if (a.online != b.online)
            return a.online;
        const int order = QString::compare(a.name, b.name, Qt::CaseInsensitive);
        return order ? order < 0 : a.nodeId < b.nodeId;
    });
    return devices;
}

} // namespace

StatusResult detail::readStatus(const QJsonObject &data)
{
    const auto state = label(data, "BackendState");
    if (state.isEmpty())
        return {};
    Status status;
    status.state = backendState(state);
    if (status.state == BackendState::NeedsLogin)
        status.loginUrl = officialLoginUrl(label(data, "AuthURL"));
    if (status.state != BackendState::Connected)
        return {StatusError::None, std::move(status)};

    const auto self = data.value(QLatin1String("Self")).toObject();
    const auto tailnet = data.value(QLatin1String("CurrentTailnet")).toObject();
    const auto owner = integer(self.value(QLatin1String("UserID")));
    const auto localId = stableId(self, "ID");
    const auto tailnetId = stableId(tailnet, "StableID");
    if (!owner || *owner <= 0 || localId.isEmpty() || tailnetId.isEmpty() || !isPersonalNode(self))
        return {StatusError::None, std::move(status)};

    status.account = AccountIdentity{*owner, localId, tailnetId};
    status.tailnetName = label(tailnet, "Name");
    const auto user = data.value(QLatin1String("User")).toObject().value(QString::number(*owner)).toObject();
    const auto userId = user.value(QLatin1String("ID"));
    if (userId.isUndefined() || integer(userId) == *owner) {
        status.displayName = label(user, "DisplayName");
        status.loginName = label(user, "LoginName");
        status.avatarUrl = vettedAvatarUrl(label(user, "ProfilePicURL"));
    }

    auto local = nodeAddresses(data.value(QLatin1String("TailscaleIPs")));
    const auto selfAddresses = nodeAddresses(self.value(QLatin1String("TailscaleIPs")));
    status.localAddress = local.preferred().isNull() ? selfAddresses.preferred() : local.preferred();
    if (local.ipv4.isNull())
        local.ipv4 = selfAddresses.ipv4;
    if (local.ipv6.isNull())
        local.ipv6 = selfAddresses.ipv6;
    if (!status.localAddress.isNull())
        status.peers = readPeers(data.value(QLatin1String("Peer")).toObject(), *status.account, local);
    return {StatusError::None, std::move(status)};
}

StatusError detail::validateEnvelope(const QJsonObject &frame, const QString &requestId, bool status)
{
    const auto ok = frame.value("ok");
    if ((!status && frame.size() != 4) || requestId.isEmpty() || frame.value("id").toString() != requestId || !ok.isBool())
        return StatusError::InvalidResponse;
    const auto error = frame.value("error");
    if (!ok.toBool())
        return frame.value("result").isNull() && error.isString() ? StatusError::HelperRejected : StatusError::InvalidResponse;
    return error.isNull() ? StatusError::None : StatusError::InvalidResponse;
}

QUrl vettedAvatarUrl(const QString &text)
{
    auto url = QUrl(text.trimmed(), QUrl::StrictMode).adjusted(QUrl::NormalizePathSegments);
    if (!url.isValid() || url.scheme() != QLatin1String("https") || url.port(443) != 443
        || !url.userInfo().isEmpty() || url.hasFragment()) {
        return {};
    }
    url.setPort(-1);
    if (url.toEncoded().size() > 2048)
        return {};

    const auto host = url.host(QUrl::FullyEncoded);
    const auto path = url.path(QUrl::FullyEncoded);
    if (host == QLatin1String("lh3.googleusercontent.com") || host == QLatin1String("lh4.googleusercontent.com")) {
        if (path.size() <= 1 || url.hasQuery())
            return {};
    } else if (host == QLatin1String("avatars.githubusercontent.com")) {
        if (!path.startsWith(QLatin1String("/u/")) || path.size() <= 3
            || (url.hasQuery() && url.query(QUrl::FullyEncoded) != QLatin1String("v=4"))
            || !std::all_of(path.cbegin() + 3, path.cend(), [](QChar ch) {
                return ch >= QLatin1Char('0') && ch <= QLatin1Char('9');
            })) {
            return {};
        }
    } else {
        return {};
    }
    return url.adjusted(QUrl::RemoveUserInfo);
}

StatusResult decodeStatusReply(const QByteArray &line, const QString &requestId)
{
    if (line.size() > maxStatusReplyBytes)
        return {StatusError::ResponseTooLarge, std::nullopt};

    const auto frame = QJsonDocument::fromJson(line).object();
    const auto error = detail::validateEnvelope(frame, requestId, true);
    if (error != StatusError::None)
        return {error, {}};
    return detail::readStatus(detail::exactIntegerObject(line, frame).value("result").toObject());
}

LoginResult detail::readLogin(const QJsonValue &result)
{
    const auto object = result.toObject();
    const auto pending = object.value("pending");
    if (object.size() != 1 || !pending.isBool())
        return {};
    return {StatusError::None, pending.toBool()};
}

LoginResult decodeLoginReply(const QByteArray &line, const QString &requestId)
{
    if (line.size() > maxActionReplyBytes)
        return {StatusError::ResponseTooLarge, {}};
    const auto frame = QJsonDocument::fromJson(line).object();
    const auto error = detail::validateEnvelope(frame, requestId, false);
    if (error != StatusError::None)
        return {error, {}};
    return detail::readLogin(frame.value("result"));
}

StatusError decodeLogoutReply(const QByteArray &line, const QString &requestId)
{
    if (line.size() > maxActionReplyBytes)
        return StatusError::ResponseTooLarge;
    const auto frame = QJsonDocument::fromJson(line).object();
    const auto error = detail::validateEnvelope(frame, requestId, false);
    if (error != StatusError::None)
        return error;
    return frame.value("result") == QJsonObject{} ? StatusError::None : StatusError::InvalidResponse;
}

std::optional<quint16> detail::decodePairLocalPort(const QJsonObject &lease)
{
    const auto port = integer(lease.value("localPort"));
    if (!port || *port <= 0 || *port > 65535)
        return std::nullopt;
    return quint16(*port);
}

} // namespace aurora::tailscale
