// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include "aurora_preferences.h"

namespace Aurora::Stream {

inline constexpr char OptionsKey[] = "AURORA_STREAM_OPTIONS";

inline bool validLaunchOptions(const QJsonObject &options)
{
    for (auto it = options.begin(); it != options.end(); ++it) {
        const auto key = it.key().toUtf8();
        const auto value = it.value().toString().toUtf8();
        const auto *spec = aurora_preference_find(key.constData());
        if (!spec || !spec->launch_option || key.contains('\0') || value.contains('\0') ||
            !aurora_preference_valid(key.constData(), value.constData()))
            return false;
    }
    return true;
}

// Called inside AuroraStream. External players still need the same translation at launch.
inline QStringList engineArguments(QJsonObject effective, bool useViewerDefault, bool useBundledDefaults)
{
    if (effective.value(QStringLiteral("resolution")).toString() == QLatin1String("host"))
        effective.remove(QStringLiteral("resolution"));

    const auto addDefault = [&effective](const QString &option) {
        const auto *spec = aurora_preference_find(option.toLatin1().constData());
        if (spec && spec->default_value && !effective.contains(option))
            effective.insert(option, QString::fromLatin1(spec->default_value));
    };
    addDefault(QStringLiteral("quit-after"));
    if (useViewerDefault)
        addDefault(QStringLiteral("display-mode"));
    addDefault(QStringLiteral("absolute-mouse"));
    if (useBundledDefaults) {
        addDefault(QStringLiteral("vsync"));
        addDefault(QStringLiteral("frame-pacing"));
        addDefault(QStringLiteral("keep-awake"));
        addDefault(QStringLiteral("capture-system-keys"));
        // Aurora's displayed defaults own these choices, including when an
        // older player has saved a manual codec or decoder selection.
        addDefault(QStringLiteral("video-codec"));
        addDefault(QStringLiteral("video-decoder"));
    }
    if (effective.value(QStringLiteral("vsync")).toString() == QLatin1String("off"))
        effective.insert(QStringLiteral("frame-pacing"), QStringLiteral("off"));
    if (effective.value(QStringLiteral("hdr")).toString() == QLatin1String("on"))
        effective.insert(QStringLiteral("video-decoder"), QStringLiteral("auto"));

    QStringList arguments;
    for (auto entry = effective.constBegin(); entry != effective.constEnd(); ++entry) {
        const auto value = entry.value().toString();
        const bool off = value == QLatin1String("off");
        arguments.append((off ? QStringLiteral("--no-") : QStringLiteral("--")) + entry.key());
        if (!off && value != QLatin1String("on"))
            arguments.append(value);
    }
    return arguments;
}

} // namespace Aurora::Stream
