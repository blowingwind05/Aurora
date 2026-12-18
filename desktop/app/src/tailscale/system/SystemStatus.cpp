// SPDX-License-Identifier: GPL-3.0-only
#include "SystemStatus.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTextStream>

#include <utility>

namespace aurora::tailscale::system {
namespace {

QByteArray withoutBom(const QByteArray &bytes)
{
    return bytes.startsWith("\xef\xbb\xbf") ? bytes.mid(3) : bytes;
}

bool asciiLetterOrDigit(QChar ch)
{
    const auto code = ch.unicode();
    return (code >= '0' && code <= '9') || (code >= 'A' && code <= 'Z') || (code >= 'a' && code <= 'z');
}

bool validProfileId(const QString &id)
{
    if (id.isEmpty() || id.size() > 128 || !asciiLetterOrDigit(id.at(0)))
        return false;
    for (const auto ch : id) {
        if (!asciiLetterOrDigit(ch) && ch != QLatin1Char('-') && ch != QLatin1Char('_') && ch != QLatin1Char('.'))
            return false;
    }
    return true;
}

void appendProfile(ProfilesResult &result, QSet<QString> &seen, Profile profile)
{
    if (!validProfileId(profile.id) || profile.loginName.trimmed().isEmpty() || seen.contains(profile.id))
        return;
    seen.insert(profile.id);
    result.profiles.append(std::move(profile));
}

} // namespace

StatusResult decodeSystemStatus(const QByteArray &bytes)
{
    if (bytes.size() > maxSystemStatusBytes)
        return {StatusError::ResponseTooLarge, {}};
    const auto raw = withoutBom(bytes);
    return detail::readStatus(detail::exactIntegerObject(raw, QJsonDocument::fromJson(raw).object()));
}

ProfilesResult decodeProfileList(const QByteArray &bytes)
{
    if (bytes.size() > maxProfilesBytes)
        return {StatusError::ResponseTooLarge, {}};
    const auto document = QJsonDocument::fromJson(withoutBom(bytes));
    if (!document.isArray())
        return {StatusError::InvalidResponse, {}};
    ProfilesResult result{StatusError::None, {}};
    QSet<QString> seen;
    for (const auto &item : document.array()) {
        const auto profile = item.toObject();
        appendProfile(result, seen, {profile.value("id").toString(), profile.value("nickname").toString(),
            profile.value("account").toString(), profile.value("tailnet").toString(), profile.value("selected").toBool()});
    }
    return result;
}

ProfilesResult decodeLegacyProfileList(const QByteArray &bytes)
{
    if (bytes.size() > maxProfilesBytes)
        return {StatusError::ResponseTooLarge, {}};
    auto text = QString::fromUtf8(withoutBom(bytes));
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    QTextStream lines(&text, QIODevice::ReadOnly);
    const auto header = lines.readLine();
    const auto tailnetColumn = header.indexOf(QLatin1String("Tailnet"));
    const auto accountColumn = header.indexOf(QLatin1String("Account"));
    if (!header.startsWith(QLatin1String("ID")) || tailnetColumn < 2 || accountColumn <= tailnetColumn)
        return {StatusError::InvalidResponse, {}};

    ProfilesResult result{StatusError::None, {}};
    QSet<QString> seen;
    while (!lines.atEnd()) {
        const auto line = lines.readLine();
        if (line.size() <= accountColumn)
            continue;
        const auto id = line.left(tailnetColumn).trimmed();
        auto login = line.mid(accountColumn).trimmed();
        const bool current = login.endsWith(QLatin1Char('*'));
        if (current) {
            login.chop(1);
            login = login.trimmed();
        }
        const auto tailnet = line.mid(tailnetColumn, accountColumn - tailnetColumn).trimmed();
        appendProfile(result, seen, {id, {}, login, tailnet, current, false});
    }
    return result;
}

bool cliLacksJsonProfileList(const QByteArray &standardOutput, const QByteArray &standardError)
{
    auto message = QString::fromUtf8(withoutBom(standardError)).trimmed();
    if (message.isEmpty())
        message = QString::fromUtf8(withoutBom(standardOutput)).trimmed();
    const auto detail = message.left(1000);
    return detail.contains(QLatin1String("flag provided but not defined")) && detail.contains(QLatin1String("json"));
}

} // namespace aurora::tailscale::system
