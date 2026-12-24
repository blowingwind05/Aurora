// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "AuroraStreamOptions.h"
#include "AuroraStreamSessionProtocol.h"
#include <QProcessEnvironment>

namespace Aurora::Stream {

// Before playback the Mac player reads one JSON object per line on its existing
// stdin pipe. Only the final record carries the authorized endpoint and settings.
inline constexpr char AwaitLaunch[] = "--await-launch";
inline constexpr const char *StartupFields[] = {
    "AURORA_GAMESTREAM_RELAY_BASE", "AURORA_GAMESTREAM_HOST_UUID",
    "AURORA_GAMESTREAM_PAIRED_HOST_UUID", "AURORA_GAMESTREAM_HOST_CERTIFICATE_SHA256",
    "AURORA_STREAM_RESUME_ONLY", "AURORA_STREAM_SAFETY_SESSION",
    "AURORA_STREAM_PREFERENCES", OptionsKey, StreamSession::SwitchChannel, StreamSession::SasAllowed
};

inline QByteArray startupLaunch(const QString &endpoint, const QProcessEnvironment &environment)
{
    QJsonObject fields;
    for (const auto *name : StartupFields)
        if (environment.contains(name)) fields.insert(name, environment.value(name));
    return QJsonDocument(QJsonObject{{"endpoint", endpoint}, {"fields", fields}}).toJson(QJsonDocument::Compact) + '\n';
}

inline bool applyStartupLaunch(const QJsonObject &record, QStringList &arguments)
{
    const auto endpoint = record.value("endpoint").toString();
    const auto fields = record.value("fields").toObject();
    if (endpoint.isEmpty() || endpoint.startsWith('-') || endpoint.contains(QChar::Null)) return false;
    for (const auto *name : StartupFields) {
        if (!fields.contains(name)) continue;
        const auto value = fields.value(name);
        if (!value.isString() || value.toString().contains(QChar::Null)) return false;
    }
    const auto options = QJsonDocument::fromJson(fields.value(OptionsKey).toString().toUtf8());
    if (!options.isObject() || !validLaunchOptions(options.object())) return false;
    for (const auto *name : StartupFields) {
        if (fields.contains(name)) qputenv(name, fields.value(name).toString().toUtf8());
        else qunsetenv(name);
    }
    arguments = QStringList{arguments.first(), QStringLiteral("stream"), endpoint, QStringLiteral("Desktop")};
    arguments.append(engineArguments(options.object(), true, true));
    return true;
}

} // namespace Aurora::Stream
