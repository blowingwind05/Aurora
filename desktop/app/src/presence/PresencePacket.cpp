// SPDX-License-Identifier: GPL-3.0-only
#include "PresencePacket.h"

#include <QRandomGenerator>


namespace Aurora::Presence {
namespace {

constexpr int NameOffset = PRESENCE_NAME_OFFSET;
static_assert(NameOffset + NameSize == PacketSize);

const uint8_t *bytes(const QByteArray &data)
{
    return reinterpret_cast<const uint8_t *>(data.constData());
}

void encodeName(const QString &name, char *field)
{
    // Bound conversion and use the same replacement for unpaired surrogates as .NET.
    QString text = name.left(NameSize + 1);
    for (decltype(text.size()) i = 0; i < text.size(); ++i) {
        if (text.at(i).isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate())
            ++i;
        else if (text.at(i).isSurrogate())
            text[i] = QChar(0xfffd);
    }

    const auto utf8 = text.toUtf8();
    aurora_presence_name_encode(utf8.constData(), utf8.size(), field, NameSize);
}

QString decodeName(const QByteArray &packet, const QHostAddress &source)
{
    char name[AURORA_PRESENCE_DECODED_MAX + 1];
    const auto *decoded = aurora_presence_name_decode(bytes(packet) + NameOffset, name);
    // A BOM inside this field is data. Prevent Qt from stripping it.
    return decoded ? QString::fromUtf8(QByteArray(" ") + decoded).mid(1) : source.toString();
}

Platform decodePlatform(char value)
{
    switch (value) {
    case 1: return Platform::Windows;
    case 2: return Platform::MacOS;
    default: return Platform::Unknown;
    }
}

QByteArray encodeAnnouncement(const QByteArray &nonce, const Announcement &local, bool withRevision)
{
    QByteArray packet(PacketSize, '\0');
    if (nonce.size() != NonceSize || !aurora_wire_presence_reply(bytes(nonce), bytes(local.id.toRfc4122()),
            static_cast<uint8_t>(local.platform), local.hosting, reinterpret_cast<uint8_t *>(packet.data())))
        return {};
    encodeName(local.name, packet.data() + NameOffset);
    if (withRevision)
        aurora_presence_write_revision(reinterpret_cast<uint8_t *>(packet.data()), local.wallpaperRevision.constData());
    return packet;
}

} // namespace

QString platformName(Platform platform)
{
    switch (platform) {
    case Platform::Windows: return QStringLiteral("windows");
    case Platform::MacOS: return QStringLiteral("macOS");
    default: return {};
    }
}

QByteArray encodeRequest(const QByteArray &nonce)
{
    if (nonce.size() != NonceSize)
        return {};
    QByteArray packet(PacketSize, '\0');
    aurora_wire_presence_request(bytes(nonce), reinterpret_cast<uint8_t *>(packet.data()));
    return packet;
}

QByteArray createRequest()
{
    quint32 words[NonceSize / sizeof(quint32)];
    QRandomGenerator::system()->fillRange(words);
    return encodeRequest(QByteArray(reinterpret_cast<const char *>(words), NonceSize));
}

QByteArray encodeReply(const QByteArray &request, const Announcement &local)
{
    if (!aurora_presence_matches(bytes(request), request.size(), 1)) return {};
    return encodeAnnouncement(request.mid(PRESENCE_NONCE_OFFSET, NonceSize), local, request.mid(PRESENCE_ID_OFFSET, 4) == "AWP1");
}

QByteArray announcementTemplate(const Announcement &local)
{
    return encodeAnnouncement(QByteArray(NonceSize, '\0'), local, true);
}

std::optional<Response> decodeReply(const QByteArray &packet, const QByteArray &request,
                                     const QHostAddress &source, const QUuid &localId)
{
    uint8_t guid[AURORA_PRESENCE_GUID_SIZE];
    if (source.isNull() || localId.isNull() || !aurora_wire_presence_decode(bytes(packet), packet.size(),
            bytes(request), request.size(), bytes(localId.toRfc4122()), guid))
        return std::nullopt;
    const auto id = QUuid::fromRfc4122(QByteArray(reinterpret_cast<const char *>(guid), sizeof(guid)));
    char revision[17];
    aurora_presence_read_revision(bytes(packet), revision);
    return Response{source, {id, decodeName(packet, source), decodePlatform(packet.at(PRESENCE_PLATFORM_OFFSET)),
                              packet.at(PRESENCE_HOSTING_OFFSET) == 1, QByteArray(revision)}};
}

} // namespace Aurora::Presence
