// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopPreferences.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>

#include "aurora_preferences.h"
#include <optional>

namespace Aurora::Preferences {
namespace {

const auto ExitOnClose = QStringLiteral("exit-on-close");
const auto DisableFullScreenTopBarReveal = QStringLiteral("disable-fullscreen-top-bar-reveal");
const auto DisableAdaptiveBitrate = QStringLiteral("disable-adaptive-bitrate");
const auto DisableFullScreenFloatingBall = QStringLiteral("disable-fullscreen-floating-ball");
const auto HostSleepMode = QStringLiteral("host-sleep-mode");
const auto AllowManagedHost = QStringLiteral("allow-managed-host");
const auto StartupInitialized = QStringLiteral("startup-initialized");
const auto PortableHostProvisioning = QStringLiteral("portable-host-setup-asked");
const auto PortableHostProvisioningFailure = QStringLiteral("portable-host-setup-failed");
const auto StreamFile = QStringLiteral("stream-preferences.json");
const auto Bitrate = QStringLiteral("bitrate");
const auto ClipboardSync = QStringLiteral("clipboard-sync");
const auto AutoUnlock = QStringLiteral("auto-unlock");
const auto LockOnEnd = QStringLiteral("lock-on-end");

constexpr int MaxStreamBytes = 16 * 1024;

QString preferencePath(const QString &directory, const QString &name)
{
    return directory.isEmpty() ? QString() : QDir(directory).filePath(name);
}

bool makeParentDirectory(const QString &path)
{
    return !path.isEmpty() && QDir().mkpath(QFileInfo(path).absolutePath());
}

bool saveAtomically(const QString &path, const QByteArray &data)
{
    if (!makeParentDirectory(path))
        return false;

    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

StartupClaim createMarker(const QString &path)
{
    if (QFileInfo(path).isFile())
        return StartupClaim::AlreadyInitialized;
    if (!makeParentDirectory(path))
        return StartupClaim::Failed;

    // The legacy app also uses exclusive creation for startup-initialized.
    QFile marker(path);
    if (marker.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return StartupClaim::Claimed;
    return QFileInfo(path).isFile() ? StartupClaim::AlreadyInitialized : StartupClaim::Failed;
}

bool setMarker(const QString &path, bool present)
{
    if (path.isEmpty())
        return false;
    if (present)
        return createMarker(path) != StartupClaim::Failed;
    if (QFile::remove(path))
        return true;
    const QFileInfo entry(path);
    return !entry.exists() && !entry.isSymLink();
}

const aurora_preference_spec_t *streamSpec(const QString &option)
{
    if (option.contains(QChar::Null))
        return nullptr;
    return aurora_preference_find(option.toLatin1().constData());
}

bool validStreamValue(const QString &option, const QString &value)
{
    if (option == AutoUnlock || option == LockOnEnd)
        return value == QLatin1String("on") || value == QLatin1String("off");

    return !option.contains(QChar::Null) && !value.contains(QChar::Null)
        && aurora_preference_valid(option.toLatin1().constData(), value.toLatin1().constData());
}

const QStringList &sessionControlOptions()
{
    static const auto options = [] {
        QStringList result{LockOnEnd};
        for (size_t i = 0; const auto *spec = aurora_preference_at(i); ++i) {
            const auto key = QString::fromLatin1(spec->key);
            if (spec->scope != AURORA_PREF_STARTUP && key != ClipboardSync)
                result.append(key);
        }
        return result;
    }();
    return options;
}

std::optional<QJsonObject> readStreamFile(const QString &path)
{
    if (path.isEmpty())
        return std::nullopt;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        const QFileInfo entry(path);
        if (!entry.exists() && !entry.isSymLink())
            return QJsonObject{};
        return std::nullopt;
    }

    const QByteArray data = file.read(MaxStreamBytes + 1);
    if (file.error() != QFileDevice::NoError || data.size() > MaxStreamBytes)
        return std::nullopt;

    const auto document = QJsonDocument::fromJson(data);
    if (!document.isObject())
        return std::nullopt;
    return document.object();
}

} // namespace

QString defaultDirectory()
{
    // Both legacy application-data folders on macOS resolve to Application Support.
    // GenericDataLocation is LocalAppData for a normal Windows desktop process.
    const auto data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    return preferencePath(data, QStringLiteral("Aurora"));
}

GeneralPreferences::GeneralPreferences(const QString &directory)
    : directory_(QDir::isAbsolutePath(directory) ? directory : QString())
{
}

bool GeneralPreferences::closeToTray() const
{
    return !directory_.isEmpty() && !QFileInfo(preferencePath(directory_, ExitOnClose)).isFile();
}

bool GeneralPreferences::setCloseToTray(bool enabled) const
{
    return setMarker(preferencePath(directory_, ExitOnClose), !enabled);
}

bool GeneralPreferences::adaptiveBitrateEnabled() const
{
    return directory_.isEmpty() || !QFileInfo(preferencePath(directory_, DisableAdaptiveBitrate)).isFile();
}

bool GeneralPreferences::setAdaptiveBitrateEnabled(bool enabled) const
{
    return setMarker(preferencePath(directory_, DisableAdaptiveBitrate), !enabled);
}

bool GeneralPreferences::fullScreenTopBarReveal() const
{
    return directory_.isEmpty() || !QFileInfo(preferencePath(directory_, DisableFullScreenTopBarReveal)).isFile();
}

bool GeneralPreferences::setFullScreenTopBarReveal(bool enabled) const
{
    return setMarker(preferencePath(directory_, DisableFullScreenTopBarReveal), !enabled);
}
bool GeneralPreferences::fullScreenFloatingBall() const
{
    return directory_.isEmpty() || !QFileInfo(preferencePath(directory_, DisableFullScreenFloatingBall)).isFile();
}

bool GeneralPreferences::setFullScreenFloatingBall(bool enabled) const
{
    return setMarker(preferencePath(directory_, DisableFullScreenFloatingBall), !enabled);
}

SleepMode GeneralPreferences::sleepMode() const
{
    if (directory_.isEmpty())
        return SleepMode::System;
    QFile file(preferencePath(directory_, HostSleepMode));
    if (!file.open(QIODevice::ReadOnly))
        return SleepMode::System;

    QTextStream text(&file);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    text.setCodec("UTF-8");
#endif
    const QString mode = text.readAll().trimmed();
    if (file.error() != QFileDevice::NoError)
        return SleepMode::System;
    if (mode == QLatin1String("OnAc"))
        return SleepMode::OnAc;
    if (mode == QLatin1String("Always"))
        return SleepMode::Always;
    return SleepMode::System;
}

bool GeneralPreferences::setSleepMode(SleepMode mode) const
{
    const auto path = preferencePath(directory_, HostSleepMode);
    switch (mode) {
    case SleepMode::System:
        return saveAtomically(path, "System");
    case SleepMode::OnAc:
        return saveAtomically(path, "OnAc");
    case SleepMode::Always:
        return saveAtomically(path, "Always");
    }
    return false;
}

bool GeneralPreferences::managedHostAllowed() const
{
    return QFileInfo(preferencePath(directory_, AllowManagedHost)).isFile();
}

bool GeneralPreferences::setManagedHostAllowed(bool allowed) const
{
    return setMarker(preferencePath(directory_, AllowManagedHost), allowed);
}

bool GeneralPreferences::startupInitialized() const
{
    return QFileInfo(preferencePath(directory_, StartupInitialized)).isFile();
}

StartupClaim GeneralPreferences::claimStartupInitialization() const
{
    return createMarker(preferencePath(directory_, StartupInitialized));
}

StartupClaim GeneralPreferences::claimPortableHostProvisioning() const
{
    return createMarker(preferencePath(directory_, PortableHostProvisioning));
}

bool GeneralPreferences::portableHostProvisioningFailed() const
{
    return QFileInfo(preferencePath(directory_, PortableHostProvisioningFailure)).isFile();
}

bool GeneralPreferences::setPortableHostProvisioningFailed(bool failed) const
{
    return setMarker(preferencePath(directory_, PortableHostProvisioningFailure), failed);
}

QString StreamPreferenceSnapshot::value(const QString &option) const
{
    const auto entry = overrides.constFind(option);
    if (entry != overrides.cend() && validStreamValue(option, entry.value()))
        return entry.value();

    if (option == AutoUnlock)
        return QStringLiteral("off");
    if (option == Bitrate) {
        return QString::number(aurora_preference_default_kbps(
            value(QStringLiteral("resolution")).toLatin1().constData(),
            value(QStringLiteral("fps")).toLatin1().constData()));
    }

    const auto *spec = streamSpec(option);
    return spec && spec->default_value ? QString::fromLatin1(spec->default_value) : QString();
}

StreamPreferenceSnapshot StreamPreferenceSnapshot::withHostOverrides(const QMap<QString, QString> &hostOverrides) const
{
    auto snapshot = *this;
    for (auto entry = hostOverrides.cbegin(); entry != hostOverrides.cend(); ++entry) {
        if (validStreamValue(entry.key(), entry.value()))
            snapshot.overrides.insert(entry.key(), entry.value());
    }
    return snapshot;
}

QStringList StreamPreferenceSnapshot::arguments(bool useViewerDefault, bool useBundledDefaults) const
{
    QMap<QString, QString> effective;
    for (auto entry = overrides.cbegin(); entry != overrides.cend(); ++entry) {
        const auto *spec = streamSpec(entry.key());
        if (spec && spec->launch_option && validStreamValue(entry.key(), entry.value()))
            effective.insert(entry.key(), entry.value());
    }
    if (effective.value(QStringLiteral("resolution")) == QLatin1String("host"))
        effective.remove(QStringLiteral("resolution"));

    const auto addDefault = [&effective](const QString &option) {
        const auto *spec = streamSpec(option);
        if (spec && spec->default_value && !effective.contains(option))
            effective.insert(option, QString::fromLatin1(spec->default_value));
    };
    if (useViewerDefault)
        addDefault(QStringLiteral("display-mode"));
    addDefault(QStringLiteral("absolute-mouse"));
    if (useBundledDefaults) {
        addDefault(QStringLiteral("vsync"));
        addDefault(QStringLiteral("frame-pacing"));
        addDefault(QStringLiteral("keep-awake"));
    }
    if (effective.value(QStringLiteral("vsync")) == QLatin1String("off"))
        effective.insert(QStringLiteral("frame-pacing"), QStringLiteral("off"));
    if (effective.value(QStringLiteral("hdr")) == QLatin1String("on"))
        effective.insert(QStringLiteral("video-decoder"), QStringLiteral("auto"));

    QStringList arguments;
    for (auto entry = effective.cbegin(); entry != effective.cend(); ++entry) {
        const bool off = entry.value() == QLatin1String("off");
        arguments.append((off ? QStringLiteral("--no-") : QStringLiteral("--")) + entry.key());
        if (!off && entry.value() != QLatin1String("on"))
            arguments.append(entry.value());
    }
    return arguments;
}

QJsonObject StreamPreferenceSnapshot::sessionControlSnapshot() const
{
    const auto toggle = [this](const QString &option) {
        return QJsonObject{{"value", value(option) == QLatin1String("on")}, {"writable", true}};
    };
    QJsonObject snapshot{{"clipboardSync", toggle(ClipboardSync)}, {"autoUnlock", toggle(AutoUnlock)}};
    for (const auto &option : sessionControlOptions()) {
        const auto selected = value(option);
        if (!selected.isEmpty())
            snapshot.insert(option, selected);
    }
    return snapshot;
}

namespace {

std::optional<SessionControlChange> parseSessionControlLine(const QString &line, const QString &prefix)
{
    if (line.size() > AURORA_SETTING_LINE_MAX || !line.startsWith(prefix))
        return std::nullopt;
    const auto fields = line.mid(prefix.size()).split(QLatin1Char('\t'));
    if (fields.size() != 2)
        return std::nullopt;
    SessionControlChange change{fields.at(0), fields.at(1)};
    return change.isValid() ? std::optional<SessionControlChange>(change) : std::nullopt;
}

} // namespace

std::optional<SessionControlChange> SessionControlChange::fromLine(const QString &line)
{
    return parseSessionControlLine(line, QStringLiteral("aurora-stream-setting/1\t"));
}

std::optional<SessionControlChange> SessionControlChange::fromReconfigureLine(const QString &line)
{
    const auto bytes = line.toUtf8();
    aurora_preference_record_t record{};
    if (!aurora_reconfigure_parse(bytes.constData(), bytes.size(), &record)) return std::nullopt;
    return SessionControlChange{QString::fromLatin1(record.key), QString::fromLatin1(record.value)};
}

bool SessionControlChange::isValid() const
{
    return (sessionControlOptions().contains(option) || option == ClipboardSync || option == AutoUnlock)
        && validStreamValue(option, value);
}

bool SessionControlChange::isVideoSetting() const
{
    const auto *spec = streamSpec(option);
    return spec && spec->scope == AURORA_PREF_VIDEO && validStreamValue(option, value);
}

bool SessionControlChange::isPlaybackSetting() const
{
    return validStreamValue(option, value) && aurora_preference_playback(option.toLatin1().constData());
}

StreamPreferences::StreamPreferences(const QString &directory)
    : path_(QDir::isAbsolutePath(directory) ? preferencePath(directory, StreamFile) : QString())
{
}

StreamPreferences StreamPreferences::forDevice(const QString &directory, const QString &tailnetId, qint64 ownerId,
                                                const QString &hostId)
{
    if (!QDir::isAbsolutePath(directory) || tailnetId.isEmpty() || ownerId <= 0 || hostId.isEmpty())
        return StreamPreferences(QString{});
    const QJsonArray identity{tailnetId, QString::number(ownerId), hostId.toCaseFolded()};
    const auto key = QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
    return StreamPreferences(QDir(directory).filePath(QStringLiteral("Devices/") + QString::fromLatin1(key.toHex())));
}

StreamPreferenceSnapshot StreamPreferences::read() const
{
    StreamPreferenceSnapshot snapshot;
    const auto document = readStreamFile(path_);
    if (!document)
        return snapshot;
    for (auto entry = document->constBegin(); entry != document->constEnd(); ++entry) {
        if (entry.value().isString() && validStreamValue(entry.key(), entry.value().toString()))
            snapshot.overrides.insert(entry.key(), entry.value().toString());
    }
    return snapshot;
}

bool StreamPreferences::set(const QString &option, const QString &value) const
{
    if (!validStreamValue(option, value) || !makeParentDirectory(path_))
        return false;

    QLockFile lock(path_ + QStringLiteral(".lock"));
    if (!lock.tryLock(0))
        return false;
    auto document = readStreamFile(path_);
    if (!document)
        return false;

    document->insert(option, value);
    const auto data = QJsonDocument(*document).toJson(QJsonDocument::Compact);
    return data.size() <= MaxStreamBytes && saveAtomically(path_, data);
}

bool StreamPreferences::reset() const
{
    if (!makeParentDirectory(path_))
        return false;
    QLockFile lock(path_ + QStringLiteral(".lock"));
    return lock.tryLock(0) && saveAtomically(path_, "{}");
}

SessionControlSaveResult StreamPreferences::applySessionControlChange(const SessionControlChange &change) const
{
    if (!change.isValid())
        return SessionControlSaveResult::Ignored;
    return set(change.option, change.value) ? SessionControlSaveResult::Saved : SessionControlSaveResult::SaveFailed;
}

} // namespace Aurora::Preferences
