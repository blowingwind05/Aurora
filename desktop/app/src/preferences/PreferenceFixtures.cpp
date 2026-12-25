// SPDX-License-Identifier: GPL-3.0-only
#include "DesktopPreferences.h"
#include "../../../runtime/stream/AuroraStreamOptions.h"
#include "ProviderSelection.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <cstdio>
#include <future>
#include <stdexcept>

using namespace Aurora::Preferences;

namespace {

#define CHECK(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (false)

void writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    CHECK(file.write(bytes) == bytes.size());
    CHECK(file.flush());
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    CHECK(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

void fresh(const QString &directory)
{
    const GeneralPreferences general(directory);
    const StreamPreferences stream(directory);
    CHECK(general.closeToTray());
    CHECK(general.fullScreenTopBarReveal());
    CHECK(general.adaptiveBitrateEnabled());
    CHECK(general.fullScreenFloatingBall());
    CHECK(general.sleepMode() == SleepMode::System);
    CHECK(!general.managedHostAllowed());
    CHECK(!general.startupInitialized());
    const auto values = stream.read();
    CHECK(values.overrides.isEmpty());
    CHECK(values.value("resolution") == "host");
    CHECK(values.value("display-mode") == "windowed");
    CHECK(values.value("fps") == "60");
    CHECK(values.value("bitrate") == "10000");
    CHECK(values.value("vsync") == "on");
    CHECK(values.value("frame-pacing") == "off");
    CHECK(values.value("absolute-mouse") == "on");
    CHECK(values.value("video-codec") == "auto");
    CHECK(values.value("device-address").isEmpty());
    CHECK(!QFileInfo::exists(directory));

    CHECK(general.setCloseToTray(true));
    CHECK(general.setFullScreenTopBarReveal(true));
    CHECK(general.setFullScreenFloatingBall(true));
    CHECK(general.setManagedHostAllowed(false));
    CHECK(!QFileInfo::exists(directory));

    CHECK(general.claimStartupInitialization() == StartupClaim::Claimed);
    CHECK(general.claimStartupInitialization() == StartupClaim::AlreadyInitialized);
    CHECK(readFile(QDir(directory).filePath("startup-initialized")).isEmpty());
    CHECK(general.claimPortableHostProvisioning() == StartupClaim::Claimed);
    CHECK(GeneralPreferences(directory).claimPortableHostProvisioning() == StartupClaim::AlreadyInitialized);
    CHECK(!general.portableHostProvisioningFailed());
    CHECK(general.setPortableHostProvisioningFailed(true));
    CHECK(GeneralPreferences(directory).portableHostProvisioningFailed());
    CHECK(general.setPortableHostProvisioningFailed(false));
    CHECK(!GeneralPreferences(directory).portableHostProvisioningFailed());
    CHECK(!general.managedHostAllowed());
    CHECK(general.setCloseToTray(false));
    CHECK(general.setFullScreenTopBarReveal(false));
    CHECK(general.setAdaptiveBitrateEnabled(false));
    CHECK(!GeneralPreferences(directory).adaptiveBitrateEnabled());
    CHECK(general.setAdaptiveBitrateEnabled(true));
    CHECK(general.setFullScreenFloatingBall(false));
    CHECK(general.setSleepMode(SleepMode::OnAc));
    CHECK(general.setManagedHostAllowed(true));
    CHECK(stream.set("resolution", "3840x2160"));
    CHECK(stream.set("fps", "30"));
    CHECK(stream.read().value("bitrate") == "40000");
    CHECK(stream.set("bitrate", "42500"));
    CHECK(stream.set("vsync", "on"));

    const GeneralPreferences reopened(directory);
    CHECK(!reopened.fullScreenTopBarReveal());
    CHECK(!reopened.fullScreenFloatingBall());
    CHECK(readFile(QDir(directory).filePath("disable-fullscreen-floating-ball")).isEmpty());
    CHECK(reopened.setFullScreenTopBarReveal(true));
    CHECK(!reopened.fullScreenFloatingBall());
    CHECK(reopened.setFullScreenFloatingBall(true));
    CHECK(GeneralPreferences(directory).fullScreenTopBarReveal());
    CHECK(GeneralPreferences(directory).fullScreenFloatingBall());
    CHECK(!reopened.closeToTray() && reopened.managedHostAllowed() && reopened.startupInitialized());
    CHECK(reopened.sleepMode() == SleepMode::OnAc);
    CHECK(readFile(QDir(directory).filePath("host-sleep-mode")) == "OnAc");
    CHECK(readFile(QDir(directory).filePath("exit-on-close")).isEmpty());
    CHECK(readFile(QDir(directory).filePath("allow-managed-host")).isEmpty());

    const auto saved = StreamPreferences(directory).read();
    CHECK(saved.value("bitrate") == "42500");
    CHECK(saved.overrides.value("vsync") == "on");
    CHECK(stream.reset());
    CHECK(StreamPreferences(directory).read().value("bitrate") == "10000");

    QStandardPaths::setTestModeEnabled(true);
    const auto data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    CHECK(defaultDirectory() == QDir(data).filePath("Aurora"));
    QStandardPaths::setTestModeEnabled(false);
}

void migrated(const QString &directory)
{
    CHECK(QDir().mkpath(directory));
    const QDir profile(directory);
    writeFile(profile.filePath("exit-on-close"), "marker");
    writeFile(profile.filePath("allow-managed-host"), "");
    writeFile(profile.filePath("startup-initialized"), "old");
    writeFile(profile.filePath("host-sleep-mode"), "\xef\xbb\xbf  Always\r\n");
    const QByteArray legacyStream = R"({"resolution":"2560x1440","fps":"30","bitrate":"0500",
        "display-mode":"borderless","audio-on-host":true,"video-codec":"AV1","unknown":{"value":1}})";
    writeFile(profile.filePath("stream-preferences.json"), legacyStream);

    const GeneralPreferences general(directory);
    const StreamPreferences stream(directory);
    CHECK(!general.closeToTray());
    CHECK(general.managedHostAllowed());
    CHECK(general.sleepMode() == SleepMode::Always);
    CHECK(general.startupInitialized());
    CHECK(general.claimStartupInitialization() == StartupClaim::AlreadyInitialized);
    CHECK(readFile(profile.filePath("startup-initialized")) == "old");

    const auto saved = stream.read();
    CHECK(saved.value("resolution") == "2560x1440");
    CHECK(saved.value("fps") == "30");
    CHECK(saved.value("bitrate") == "20000");
    CHECK(saved.value("display-mode") == "borderless");
    CHECK(saved.value("video-codec") == "auto");
    CHECK(saved.value("audio-on-host") == "off");
    CHECK(!saved.overrides.contains("unknown") && !saved.overrides.contains("bitrate"));
    CHECK(readFile(profile.filePath("stream-preferences.json")) == legacyStream);

    CHECK(general.setCloseToTray(false));
    CHECK(readFile(profile.filePath("exit-on-close")) == "marker");
    CHECK(general.setCloseToTray(true));
    CHECK(!QFileInfo::exists(profile.filePath("exit-on-close")));
    CHECK(general.setManagedHostAllowed(false));
    CHECK(!QFileInfo::exists(profile.filePath("allow-managed-host")));
    CHECK(general.setSleepMode(SleepMode::System));
    CHECK(readFile(profile.filePath("host-sleep-mode")) == "System");
}

void coexistence(const QString &directory)
{
    const GeneralPreferences general(directory);
    auto first = std::async(std::launch::async, [&] { return general.claimStartupInitialization(); });
    auto second = std::async(std::launch::async, [&] { return general.claimStartupInitialization(); });
    const auto a = first.get();
    const auto b = second.get();
    CHECK((a == StartupClaim::Claimed && b == StartupClaim::AlreadyInitialized) ||
          (b == StartupClaim::Claimed && a == StartupClaim::AlreadyInitialized));

    const QDir profile(directory);
    const QString streamPath = profile.filePath("stream-preferences.json");
    const StreamPreferences stream(directory);
    CHECK(stream.set("resolution", "1920x1080"));

    // Simulate updates from the already-installed app after construction.
    writeFile(profile.filePath("exit-on-close"), "");
    writeFile(profile.filePath("allow-managed-host"), "");
    writeFile(profile.filePath("host-sleep-mode"), "OnAc");
    writeFile(streamPath, R"({"resolution":"1280x720","future-option":"keep"})");
    CHECK(!general.closeToTray() && general.managedHostAllowed());
    CHECK(general.sleepMode() == SleepMode::OnAc);
    CHECK(stream.read().value("resolution") == "1280x720");

    QLockFile otherWriter(streamPath + ".lock");
    CHECK(otherWriter.tryLock(0));
    CHECK(!stream.set("fps", "30") && !stream.reset());
    CHECK(stream.read().value("fps") == "60");
    otherWriter.unlock();
    CHECK(stream.set("fps", "30"));
    const auto updated = QJsonDocument::fromJson(readFile(streamPath)).object();
    CHECK(updated.value("resolution").toString() == "1280x720");
    CHECK(updated.value("fps").toString() == "30");
    CHECK(updated.value("future-option").toString() == "keep");
    CHECK(!QFileInfo::exists(streamPath + ".lock"));
}

void failures(const QString &directory)
{
    const GeneralPreferences unavailable(QString{});
    const StreamPreferences unavailableStream(QString{});
    CHECK(!unavailable.closeToTray());
    CHECK(unavailable.fullScreenTopBarReveal());
    CHECK(unavailable.fullScreenFloatingBall());
    CHECK(!unavailable.setFullScreenTopBarReveal(false));
    CHECK(!unavailable.setFullScreenFloatingBall(false));
    CHECK(!unavailable.managedHostAllowed());
    CHECK(unavailable.sleepMode() == SleepMode::System);
    CHECK(unavailable.claimStartupInitialization() == StartupClaim::Failed);
    CHECK(!unavailable.setCloseToTray(false));
    CHECK(!unavailable.setManagedHostAllowed(true));
    CHECK(!unavailable.setSleepMode(SleepMode::OnAc));
    CHECK(unavailableStream.read().value("fps") == "60");
    CHECK(!unavailableStream.set("fps", "30") && !unavailableStream.reset());

    const GeneralPreferences general(directory);
    const StreamPreferences stream(directory);
    CHECK(!stream.set("fps", " 30") && !stream.set("unknown", "on"));
    CHECK(!stream.set("bitrate", "+500") && !stream.set("bitrate", "150001"));
    CHECK(!stream.set(QStringLiteral("fps\0suffix"), "60"));
    CHECK(!stream.set("bitrate", QStringLiteral("500\0suffix")));
    CHECK(!stream.set("fps", QStringLiteral("６０")));
    CHECK(!general.setSleepMode(static_cast<SleepMode>(99)));
    CHECK(!QFileInfo::exists(directory));
    CHECK(QDir().mkpath(directory));

    const QDir profile(directory);
    const QString streamPath = profile.filePath("stream-preferences.json");
    for (const QByteArray &invalid : {QByteArray("{oops"), QByteArray("[]"), QByteArray(16385, 'x')}) {
        writeFile(streamPath, invalid);
        CHECK(stream.read().overrides.isEmpty());
        CHECK(stream.read().value("bitrate") == "10000");
        CHECK(!stream.set("fps", "30"));
        CHECK(readFile(streamPath) == invalid);
        CHECK(stream.reset());
        CHECK(readFile(streamPath) == "{}");
    }
    CHECK(QFile::remove(streamPath));
    CHECK(profile.mkdir("stream-preferences.json"));
    CHECK(!stream.set("fps", "30") && !stream.reset());
    CHECK(profile.mkdir("exit-on-close"));
    CHECK(profile.mkdir("allow-managed-host"));
    CHECK(profile.mkdir("startup-initialized"));
    CHECK(profile.mkdir("host-sleep-mode"));
    CHECK(general.closeToTray() && !general.managedHostAllowed() && !general.startupInitialized());
    CHECK(!general.setCloseToTray(false));
    CHECK(!general.setCloseToTray(true));
    CHECK(!general.setManagedHostAllowed(true));
    CHECK(!general.setManagedHostAllowed(false));
    CHECK(general.claimStartupInitialization() == StartupClaim::Failed);
    CHECK(!general.setSleepMode(SleepMode::Always));
    CHECK(general.sleepMode() == SleepMode::System);
    CHECK(profile.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size() == 5);
}

void arguments(const QString &directory)
{
    const auto args = [](const StreamPreferenceSnapshot &snapshot, bool viewer = false, bool bundled = false) {
        return Aurora::Stream::engineArguments(snapshot.launchOptions(), viewer, bundled);
    };
    const StreamPreferences stream(directory);
    const auto fresh = stream.read();
    CHECK(args(fresh).join('|') == "--absolute-mouse|--no-quit-after");
    CHECK(args(fresh, true, false).join('|') == "--absolute-mouse|--display-mode|windowed|--no-quit-after");
    CHECK(Aurora::Stream::engineArguments({{"capture-system-keys", "never"}}, false, true)
              .join('|').contains("--capture-system-keys|never|"));
    CHECK(args(fresh, false, true).join('|') == "--absolute-mouse|--capture-system-keys|always|--no-frame-pacing|--keep-awake|--no-quit-after|--video-codec|auto|--video-decoder|auto|--vsync");
    CHECK(args(fresh, true, true).join('|') ==
          "--absolute-mouse|--capture-system-keys|always|--display-mode|windowed|--no-frame-pacing|--keep-awake|--no-quit-after|--video-codec|auto|--video-decoder|auto|--vsync");
    CHECK(!QFileInfo::exists(directory));

    CHECK(QDir().mkpath(directory));
    const auto path = QDir(directory).filePath("stream-preferences.json");
    const QByteArray saved = R"({"resolution":"3840x2160","fps":"30","display-mode":"borderless",
        "video-decoder":"software","hdr":"on","vsync":"off","frame-pacing":"on","absolute-mouse":"off",
        "bitrate":"040000","unknown":"on","audio-on-host":true,"video-codec":"HEVC","keep-awake":"off"})";
    writeFile(path, saved);
    const auto base = stream.read();
    const auto baseArgs = args(base, true, true).join('|');
    CHECK(baseArgs == "--absolute-mouse|--capture-system-keys|always|--display-mode|borderless|--fps|30|--no-frame-pacing|--hdr|"
                       "--no-keep-awake|--no-quit-after|--resolution|3840x2160|--video-codec|auto|--video-decoder|auto|--no-vsync");
    CHECK(base.value("bitrate") == "40000");
    CHECK(base.value("video-decoder") == "auto" && base.value("frame-pacing") == "on");
    CHECK(args(base).contains("--no-frame-pacing"));

    const auto host = base.withHostOverrides({{"resolution", "host"}, {"vsync", "on"}, {"hdr", "off"},
        {"fps", "060"}, {"bitrate", "+500"}, {"video-codec", "--untrusted"}, {"unknown", "off"}});
    const auto hostArgs = args(host, true, false).join('|');
    CHECK(hostArgs == "--absolute-mouse|--display-mode|borderless|--fps|30|--frame-pacing|--no-hdr|"
                      "--no-keep-awake|--no-quit-after|--vsync");
    CHECK(host.value("bitrate") == "5000");
    CHECK(base.value("resolution") == "3840x2160" && base.value("vsync") == "off");
    CHECK(args(base, true, true).join('|') == baseArgs);

    const auto negotiated = host.withHostOverrides({{"resolution", "2560x1440"}, {"fps", "60"}, {"bitrate", "150000"}});
    const auto negotiatedArgs = args(negotiated).join('|');
    CHECK(negotiatedArgs.contains("--resolution|2560x1440"));
    CHECK(negotiatedArgs.contains("--bitrate|150000"));
    CHECK(negotiatedArgs.contains("--fps|60"));
    CHECK(negotiated.value("bitrate") == "150000");
    CHECK(readFile(path) == saved);

    const StreamPreferenceSnapshot unvalidated{{{"--aurora-runtime", "on"}, {"fps", " 30"}}};
    CHECK(unvalidated.value("--aurora-runtime").isEmpty());
    CHECK(unvalidated.value("fps") == "60");
    CHECK(args(unvalidated).join('|') == "--absolute-mouse|--no-quit-after");
}

void sessionControl(const QString &directory)
{
    const StreamPreferences stream(directory);
    const auto fresh = stream.read();
    const QJsonObject defaults{
        {"clipboardSync", QJsonObject{{"value", true}, {"writable", true}}},
        {"autoUnlock", QJsonObject{{"value", false}, {"writable", true}}},
        {"resolution", "host"}, {"fps", "60"}, {"chroma", "420"}, {"bitrate", "10000"}, {"video-codec", "auto"},
        {"hdr", "off"}, {"performance-overlay", "off"}, {"audio-config", "stereo"},
        {"audio-on-host", "off"}, {"mute-on-focus-loss", "off"}, {"absolute-mouse", "on"},
        {"mouse-buttons-swap", "off"}, {"reverse-scroll-direction", "off"}, {"display-mode", "windowed"}
    };
    CHECK(fresh.sessionControlSnapshot() == defaults);
    CHECK(!fresh.launchOptions().contains("chroma"));
    CHECK((SessionControlChange{"chroma", "444"}.isVideoSetting()));
    CHECK(!(SessionControlChange{"chroma", "422"}.isVideoSetting()));
    CHECK(!QFileInfo::exists(directory));

    for (const auto &line : {QString(), QStringLiteral("aurora-stream-setting/2\tfps\t30"),
            QStringLiteral("aurora-stream-setting/1\tfps\t 30"), QStringLiteral("aurora-stream-setting/1\tfps\t"),
            QStringLiteral("aurora-stream-setting/1\tfps\t30\tz"), QStringLiteral("aurora-stream-setting/1\tfps\t30\r\n"),
            QStringLiteral("aurora-stream-setting/1\tvsync\tOff"), QStringLiteral("aurora-stream-setting/1\tvsync\toff"),
            QStringLiteral("aurora-stream-setting/1\tvideo-decoder\tauto"), QStringLiteral("aurora-stream-setting/1\tfps"),
            QStringLiteral("aurora-stream-setting/1\tbitrate\t") + QString(128, QLatin1Char('0'))}) {
        CHECK(!SessionControlChange::fromLine(line));
    }
    CHECK(stream.applySessionControlChange({"fps", "--pin"}) == SessionControlSaveResult::Ignored);
    CHECK(stream.applySessionControlChange({"vsync", "on"}) == SessionControlSaveResult::Ignored);
    CHECK(stream.applySessionControlChange({"bitrate", "0500"}) == SessionControlSaveResult::Ignored);
    CHECK(!QFileInfo::exists(directory));

    CHECK(QDir().mkpath(directory));
    const auto path = QDir(directory).filePath("stream-preferences.json");
    writeFile(path, R"({"resolution":"1920x1080","hdr":"on","audio-on-host":"off","unrelated":{"value":4}})");
    const auto base = stream.read();
    auto expected = defaults;
    expected.insert("resolution", "1920x1080");
    expected.insert("hdr", "on");
    expected.insert("bitrate", "20000");
    CHECK(base.sessionControlSnapshot() == expected);

    const auto host = base.withHostOverrides({{"fps", "30"}, {"audio-on-host", "on"}, {"resolution", "3840x2160"}});
    auto hostExpected = expected;
    hostExpected.insert("fps", "30");
    hostExpected.insert("resolution", "3840x2160");
    hostExpected.insert("bitrate", "40000");
    hostExpected.insert("audio-on-host", "on");
    CHECK(host.sessionControlSnapshot() == hostExpected);

    const auto change = SessionControlChange::fromLine(QStringLiteral("aurora-stream-setting/1\tfps\t30"));
    CHECK(change && change->option == "fps" && change->value == "30");
    CHECK(stream.applySessionControlChange(*change) == SessionControlSaveResult::Saved);
    CHECK(base.sessionControlSnapshot() == expected);
    expected.insert("fps", "30");
    expected.insert("bitrate", "10000");
    CHECK(stream.read().sessionControlSnapshot() == expected);
    const auto saved = QJsonDocument::fromJson(readFile(path)).object();
    CHECK(saved.value("unrelated").toObject().value("value").toInt() == 4);
    CHECK(saved.value("fps").toString() == "30" && saved.value("resolution").toString() == "1920x1080");

    int lastDefaultBitrate = 20000;
    const QStringList highFrameRates{QStringLiteral("120"), QStringLiteral("144")};
    for (const auto &fps : highFrameRates) {
        CHECK(stream.applySessionControlChange({"fps", fps}) == SessionControlSaveResult::Saved);
        const auto snapshot = stream.read();
        CHECK(snapshot.sessionControlSnapshot().value("fps").toString() == fps);
        CHECK(snapshot.launchOptions().value("fps").toString() == fps);
        const int defaultBitrate = snapshot.value("bitrate").toInt();
        CHECK(defaultBitrate > lastDefaultBitrate && defaultBitrate <= 150000 && defaultBitrate % 500 == 0);
        lastDefaultBitrate = defaultBitrate;
    }

    QLockFile otherWriter(path + ".lock");
    CHECK(otherWriter.tryLock(0));
    const auto before = readFile(path);
    const SessionControlChange blocked{"bitrate", "500"};
    CHECK(blocked.isValid());
    CHECK(stream.applySessionControlChange(blocked) == SessionControlSaveResult::SaveFailed);
    CHECK(readFile(path) == before);
}

void deviceVideoSettings(const QString &directory)
{
    const StreamPreferences global(directory);
    const auto first = StreamPreferences::forDevice(directory, "tailnet", 25, "HOST-A");
    const auto second = StreamPreferences::forDevice(directory, "tailnet", 25, "host-b");
    const auto sameDevice = StreamPreferences::forDevice(directory, "tailnet", 25, "host-a");
    const auto anotherOwner = StreamPreferences::forDevice(directory, "tailnet", 26, "host-a");
    const auto anotherTailnet = StreamPreferences::forDevice(directory, "other-tailnet", 25, "host-a");
    CHECK(global.read().value("capture-system-keys") == "always");
    for (const auto *mode : {"never", "fullscreen", "always"}) {
        CHECK(global.set("capture-system-keys", mode));
        const auto restored = StreamPreferences(directory).read().withHostOverrides({{"capture-system-keys", "fullscreen"}});
        CHECK(restored.launchOptions().value("capture-system-keys").toString() == mode);
    }
    CHECK(!global.set("capture-system-keys", "sometimes"));
    CHECK(global.read().value("capture-system-keys") == "always");
    CHECK(global.set("bitrate", "25000"));
    CHECK(first.applySessionControlChange({"bitrate", "16000"}) == SessionControlSaveResult::Saved);
    CHECK(first.applySessionControlChange({"hdr", "on"}) == SessionControlSaveResult::Saved);
    CHECK(first.applySessionControlChange({"chroma", "444"}) == SessionControlSaveResult::Saved);
    CHECK(sameDevice.read().sessionControlSnapshot().value("hdr") == "on");
    CHECK(sameDevice.read().value("chroma") == "444");
    CHECK(second.read().value("hdr") == "off" && anotherOwner.read().value("hdr") == "off");
    CHECK(first.applySessionControlChange({"hdr", "off"}) == SessionControlSaveResult::Saved);
    CHECK(sameDevice.read().value("chroma") == "444");
    CHECK(first.applySessionControlChange({"absolute-mouse", "off"}) == SessionControlSaveResult::Ignored);
    CHECK(global.read().withHostOverrides({{"absolute-mouse", "off"}}).sessionControlSnapshot().value("absolute-mouse") == "on");
    for (const auto &setting : {SessionControlChange{"audio-config", "5.1-surround"},
                               {"display-mode", "fullscreen"}, {"lock-on-end", "on"}, {"mute", "off"},
                               {"restore-audio", "off"}, {"capture-audio-gain", "75"}, {"privacy-mode", "display-off"}}) {
        const auto line = QStringLiteral("aurora-stream-setting/1\t") + setting.option + '\t' + setting.value;
        CHECK(SessionControlChange::fromLine(line).has_value());
        CHECK(first.applySessionControlChange(setting) == SessionControlSaveResult::Saved);
        CHECK(sameDevice.read().sessionControlSnapshot().value(setting.option).toString() == setting.value);
    }
    CHECK(first.applySessionControlChange({"capture-audio-gain", "075"}) == SessionControlSaveResult::Ignored);
    CHECK(first.applySessionControlChange({"capture-audio-gain", "101"}) == SessionControlSaveResult::Ignored);
    CHECK(first.applySessionControlChange({"privacy-mode", "disabled"}) == SessionControlSaveResult::Ignored);
    const auto args = sameDevice.read().launchOptions();
    for (const auto &flag : {"lock-on-end", "mute", "restore-audio", "capture-audio-gain", "privacy-mode"})
        CHECK(!args.contains(QString::fromLatin1(flag)));
    CHECK(sameDevice.read().value("bitrate") == "16000");
    CHECK(second.read().overrides.isEmpty() && anotherOwner.read().overrides.isEmpty());
    CHECK(anotherTailnet.read().overrides.isEmpty());
    CHECK(global.read().withHostOverrides(first.read().overrides).value("bitrate") == "16000");
    CHECK(global.read().withHostOverrides(second.read().overrides).value("bitrate") == "25000");
    CHECK((SessionControlChange{"resolution", "host"}.isVideoSetting()));
    CHECK(!(SessionControlChange{"fps", "not-a-number"}.isVideoSetting()));
    CHECK(!(SessionControlChange{"audio-on-host", "on"}.isVideoSetting()));
    for (const auto &field : {"resolution\t1920x1080", "fps\t30", "bitrate\t15000", "video-codec\tauto",
                              "hdr\ton", "audio-config\t5.1-surround", "audio-on-host\toff", "absolute-mouse\ton"}) {
        const auto line = QStringLiteral("aurora-stream-reconfigure/1\t") + QString::fromLatin1(field);
        const auto reconfigure = SessionControlChange::fromReconfigureLine(line);
        CHECK(reconfigure && reconfigure->isPlaybackSetting());
        CHECK(!SessionControlChange::fromLine(line));
    }
    for (const auto &line : {"aurora-stream-setting/1\tfps\t30", "aurora-stream-reconfigure/0\tfps\t30",
                             "aurora-stream-reconfigure/1\tfps\t030", "aurora-stream-reconfigure/1\tbitrate\t0500",
                             "aurora-stream-reconfigure/1\taudio-config\tmono", "aurora-stream-reconfigure/1\taudio-on-host\t1",
                             "aurora-stream-reconfigure/1\tmouse-buttons-swap\ton", "aurora-stream-reconfigure/1\tfps\t30\textra"}) {
        CHECK(!SessionControlChange::fromReconfigureLine(QString::fromLatin1(line)));
    }
}

void deviceToggles(const QString &directory)
{
    const auto device = StreamPreferences::forDevice(directory, "tailnet", 25, "a");
    const auto other = StreamPreferences::forDevice(directory, "tailnet", 25, "b");
    CHECK(device.read().value("clipboard-sync") == "on");
    CHECK(device.read().value("auto-unlock") == "off");
    for (const auto &value : {QStringLiteral("on"), QStringLiteral("off")}) {
        for (const auto &option : {QStringLiteral("clipboard-sync"), QStringLiteral("auto-unlock")}) {
            const auto line = QStringLiteral("aurora-stream-setting/1\t") + option + '\t' + value;
            const auto change = SessionControlChange::fromLine(line);
            CHECK(change && change->isValid() && !change->isVideoSetting() && !change->isPlaybackSetting());
            CHECK(device.applySessionControlChange(*change) == SessionControlSaveResult::Saved);
            CHECK(device.applySessionControlChange({option, "invalid"}) == SessionControlSaveResult::Ignored);
            const auto saved = StreamPreferences::forDevice(directory, "tailnet", 25, "A").read();
            CHECK(saved.overrides.value(option) == value);
            const auto key = option == "clipboard-sync" ? "clipboardSync" : "autoUnlock";
            const QJsonObject expected{{"value", value == "on"}, {"writable", true}};
            CHECK(saved.sessionControlSnapshot().value(key).toObject() == expected);
            CHECK(saved.launchOptions() == other.read().launchOptions());
        }
    }
    CHECK(other.read().overrides.isEmpty());
    CHECK(!device.set("unlock-password", "invalid"));
}

void windowsProvider(const QString &)
{
    CHECK(selectWindowsProvider({}, true, true) == ProviderMode::System);
    CHECK(selectWindowsProvider({}, false, true) == ProviderMode::Embedded);
    CHECK(selectWindowsProvider({}, true, false) == ProviderMode::System);
    CHECK(selectWindowsProvider({}, false, false) == ProviderMode::System);
    CHECK(selectWindowsProvider(" \tEmbedded\r\n", true, true) == ProviderMode::Embedded);
    CHECK(selectWindowsProvider("System", true, true) == ProviderMode::System);
    CHECK(selectWindowsProvider("System", false, true) == ProviderMode::Embedded);
    CHECK(selectWindowsProvider("Embedded", true, false) == ProviderMode::System);
    CHECK(selectWindowsProvider("embedded", true, true) == ProviderMode::System);
    CHECK(selectWindowsProvider(QChar(0xfeff) + QStringLiteral("Embedded\n"), true, true) == ProviderMode::Embedded);
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QMap<QString, void (*)(const QString &)> fixtures{
        {"fresh", fresh}, {"migrated", migrated}, {"coexistence", coexistence}, {"failures", failures},
        {"arguments", arguments}, {"session-control", sessionControl}, {"device-video", deviceVideoSettings},
        {"device-toggles", deviceToggles}, {"windows-provider", windowsProvider}
    };

    try {
        CHECK(app.arguments().size() == 2);
        const auto run = fixtures.value(app.arguments().at(1));
        CHECK(run);
        const QTemporaryDir fixture(QDir::current().filePath("aurora-preferences-XXXXXX"));
        CHECK(fixture.isValid());
        run(QDir(fixture.path()).filePath(QStringLiteral("Aurora profile \u6d4b\u8bd5")));
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "Preference fixture failed: %s\n", error.what());
        return 1;
    }
}
