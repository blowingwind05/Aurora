// SPDX-License-Identifier: GPL-3.0-only
#include "ServerInfo.h"

#include <vector>
#include <QXmlStreamReader>

namespace Aurora::Discovery::ServerInfo {

std::optional<StreamHost> parse(const QByteArray &xml, const Endpoint &remote, bool viaEmbeddedTailnet)
{
    if (xml.size() > MaxDocumentSize)
        return std::nullopt;

    QXmlStreamReader reader(xml);
    while (!reader.atEnd()) {
        const auto token = reader.readNext();
        if (token == QXmlStreamReader::DTD)
            return std::nullopt;
        if (token == QXmlStreamReader::StartElement)
            break;
    }
    if (!reader.isStartElement() || !reader.namespaceUri().isEmpty() ||
        reader.name() != QLatin1String("root") ||
        reader.attributes().value(QLatin1String("status_code")) != QLatin1String("200"))
        return std::nullopt;

    const auto count = aurora_serverinfo_count();
    std::vector<QByteArray> storage(count);
    std::vector<char *> values(count);
    while (reader.readNextStartElement()) {
        size_t i = 0;
        while (i < count && reader.name() != QLatin1String(aurora_serverinfo_name(i)))
            ++i;
        if (reader.namespaceUri().isEmpty() && i < count && !values[i]) {
            storage[i] = reader.readElementText(QXmlStreamReader::IncludeChildElements).toUtf8();
            values[i] = storage[i].data();
        } else {
            reader.skipCurrentElement();
        }
    }
    while (!reader.atEnd())
        reader.readNext();
    aurora_serverinfo info{};
    if (reader.hasError() || reader.characterOffset() > MaxDocumentSize ||
        !aurora_serverinfo_normalize(values.data(), count, remote.port, 0, &info))
        return std::nullopt;

    StreamHost host{{remote.address, remote.port}, QString::fromUtf8(info.id), QString::fromUtf8(info.hostname)};
    host.viaEmbeddedTailnet = viaEmbeddedTailnet;
    host.encoderProbePending = info.probing;
    host.supportsPower = info.power;
    host.supportsSessionPrivacy = info.privacy;
    host.supportsSessionPrivacyDisplayOff = info.display_off;
    return host;
}

} // namespace Aurora::Discovery::ServerInfo
