// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "aurora_presence.h"
#include <QString>
#include <QXmlStreamReader>
#include <vector>

namespace AuroraStartup {

enum class Result { Ready, Expired, Failed };

struct Hints {
    int desktopAppId = 0;
    bool rtspBatch = false;
};

// Only call with XML returned over the exact fingerprint-checked HTTPS route.
// Sunshine's certificate rejection has no uniqueid. In that case require an
// existing UUID-to-certificate binding or an earlier verified probe in this run.
template<class Fetch, class Wait>
Result check(QString& info, const QString& expected, const QString& relay,
             bool bound, Fetch fetch, Wait wait, Hints* hints = nullptr)
{
    if (hints) *hints = {};
    if (expected.isEmpty() || (!relay.isEmpty() && expected.compare(relay, Qt::CaseInsensitive)))
        return Result::Failed;

    for (int attempt = 0; ; ++attempt) {
        info = fetch();
        QXmlStreamReader xml(info);
        while (!xml.atEnd() && !xml.isStartElement())
            if (xml.readNext() == QXmlStreamReader::DTD) return Result::Failed;
        if (!xml.isStartElement() || !xml.namespaceUri().isEmpty() || xml.name() != QLatin1String("root"))
            return Result::Failed;
        const auto attrs = xml.attributes();
        const auto status = attrs.value("status_code").toString();
        const auto count = aurora_serverinfo_count();
        std::vector<QByteArray> storage(count);
        std::vector<char*> values(count);
        QString uuid, pair, encoder;
        bool hasUuid = false;
        int depth = 1;
        while (!xml.atEnd()) {
            const auto token = xml.readNext();
            if (token == QXmlStreamReader::EndElement) --depth;
            if (token != QXmlStreamReader::StartElement) continue;
            size_t i = 0;
            while (i < count && xml.name() != QLatin1String(aurora_serverinfo_name(i))) ++i;
            if (i == count) {
                ++depth;
                continue;
            }
            if (depth != 1 || values[i] || !xml.namespaceUri().isEmpty()) return Result::Failed;
            const auto name = xml.name().toString();
            const auto text = xml.readElementText();
            storage[i] = text.toUtf8();
            values[i] = storage[i].data();
            if (name == QLatin1String("uniqueid")) {
                hasUuid = true;
                uuid = text;
            } else if (name == QLatin1String("PairStatus")) {
                pair = text;
            } else if (name == QLatin1String("AuroraEncoderStatus")) {
                encoder = text;
            }
        }
        if (xml.hasError() || (hasUuid && (uuid.compare(expected, Qt::CaseInsensitive) ||
                                          (!relay.isEmpty() && uuid != relay))))
            return Result::Failed;

        if (status == QLatin1String("401") && (hasUuid || bound) &&
            attrs.value("query") == QLatin1String("/serverinfo") &&
            attrs.value("status_message") == QLatin1String("The client is not authorized. Certificate verification failed."))
            return Result::Expired;

        if (status != QLatin1String("200") || !hasUuid)
            return Result::Failed;
        if (pair == QLatin1String("0"))
            return Result::Expired;
        if (pair != QLatin1String("1"))
            return Result::Failed;
        if (encoder != QLatin1String("probing")) {
            aurora_serverinfo normalized{};
            if (hints && aurora_serverinfo_normalize(values.data(), count, 0, 0, &normalized) && normalized.paired)
                *hints = {normalized.desktop_app_id, normalized.rtsp_batch};
            return Result::Ready;
        }
        bound = true;
        if (attempt >= 4 || !wait())
            return Result::Failed;
    }
}

} // namespace AuroraStartup
