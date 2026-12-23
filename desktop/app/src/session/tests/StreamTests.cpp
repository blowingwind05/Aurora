// SPDX-License-Identifier: GPL-3.0-only
#include "StreamProcess.h"
#include "aurora_video.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include "../../../../runtime/stream/AuroraStreamWindow.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

using namespace Aurora::Stream;

#define CHECK(condition) do { \
    if (!(condition)) qFatal("%s:%d: %s", __FILE__, __LINE__, #condition); \
} while (false)

namespace {

constexpr auto windows = RuntimePlatform::Windows;
constexpr auto mac = RuntimePlatform::MacOS;
const auto uuid = QStringLiteral("01234567-89ab-cdef-0123-456789abcdef");
const auto pairId = QStringLiteral("0123456789abcdef0123456789abcdef");
const auto invitation = QStringLiteral("12345:123:") + pairId;
const auto pairedHostKey = QStringLiteral("AURORA_GAMESTREAM_PAIRED_HOST_UUID");
const auto safetySessionKey = QStringLiteral("AURORA_STREAM_SAFETY_SESSION");
const auto inheritedKeys = {QStringLiteral("AURORA_EMBEDDED_SESSION"), QStringLiteral("AURORA_CONNECTION_DETAILS"),
    QStringLiteral("AURORA_STREAM_DEVICE_NAME"), QStringLiteral("AURORA_STREAM_PREFERENCES"),
    QStringLiteral("AURORA_GAMESTREAM_RELAY_BASE"), QStringLiteral("AURORA_GAMESTREAM_HOST_UUID"), pairedHostKey, safetySessionKey};

Route localRoute()
{
    return {QHostAddress(QStringLiteral("192.0.2.4")), 48989, uuid, false};
}

QProcessEnvironment testEnvironment()
{
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto &key : inheritedKeys)
        environment.insert(key, QStringLiteral("stale"));
    environment.insert(QStringLiteral("AURORA_STREAM_TEST_SENTINEL"), QStringLiteral("preserved"));
    return environment;
}

QString fixtureFile(const QDir &root, const QString &relative)
{
    const auto path = root.filePath(relative);
    CHECK(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    return path;
}

void checkDiscovery(const QDir &root)
{
    const auto desktop = root.filePath(QStringLiteral("Windows install"));
    const QDir install(desktop);
    const auto current = fixtureFile(install, QStringLiteral("Components/Stream/AuroraStream.exe"));
    const auto previous = fixtureFile(install, QStringLiteral("Components/Moonlight/AuroraStream.exe"));
    const auto old = fixtureFile(install, QStringLiteral("Streamer/AuroraStream.exe"));
    const auto separate = fixtureFile(install, QStringLiteral("Moonlight/Moonlight.exe"));
    const auto registered = fixtureFile(root, QStringLiteral("Programs/Moonlight Game Streaming/Moonlight.exe"));
    const auto inPath = fixtureFile(root, QStringLiteral("Path folder/Moonlight.exe"));

    RuntimeSearch search;
    search.platform = windows;
    search.environment = QProcessEnvironment();
    search.environment.insert(QStringLiteral("ProgramW6432"), root.filePath(QStringLiteral("Programs")));
    search.environment.insert(QStringLiteral("PATH"), QStringLiteral("relative;\"%1\"").arg(QFileInfo(inPath).absolutePath()));
    CHECK(findStreamRuntime(desktop, search) == current);
    CHECK(findStreamRuntime(QFileInfo(current).absolutePath(), search) == current);
    CHECK(findStreamRuntime(QFileInfo(previous).absolutePath(), search) == current);
    CHECK(QFile::remove(current));
    CHECK(findStreamRuntime(desktop, search) == previous);
    CHECK(QFile::remove(previous));
    CHECK(findStreamRuntime(QFileInfo(current).absolutePath(), search) == old);
    CHECK(findStreamRuntime(desktop, search) == old);
    CHECK(QFile::remove(old));
    CHECK(findStreamRuntime(desktop, search) == separate);
    CHECK(QFile::remove(separate));
    CHECK(findStreamRuntime(desktop, search) == registered);
    CHECK(QFile::remove(registered));
    CHECK(findStreamRuntime(desktop, search) == inPath);
    CHECK(QFile::remove(inPath));
    CHECK(findStreamRuntime(desktop, search).isEmpty());

    const auto macOS = root.filePath(QStringLiteral("Aurora Renamed.app/Contents/MacOS"));
    const auto macIntegrated = fixtureFile(QDir(macOS), QStringLiteral("AuroraStream"));
    const auto macFallback = fixtureFile(root, QStringLiteral("User Applications/Moonlight.app/Contents/MacOS/Moonlight"));
    search.platform = mac;
    search.macApplicationDirectories = QStringList{root.filePath(QStringLiteral("System Applications")),
                                                    root.filePath(QStringLiteral("User Applications"))};
    CHECK(findStreamRuntime(macOS, search) == macIntegrated);
    CHECK(QFile::remove(macIntegrated));
    CHECK(findStreamRuntime(macOS, search) == macFallback);
}

void checkCommands(const QDir &root)
{
    const auto program = root.filePath(QStringLiteral("AuroraStream.exe"));
    const auto fallback = root.filePath(QStringLiteral("Moonlight.exe"));
    const auto environment = testEnvironment();
    Request request;
    request.route = localRoute();
    const auto defaults = makeCommand(program, request, windows, environment);
    CHECK(defaults.command && defaults.command->arguments.join('|') ==
          "--aurora-runtime|stream|192.0.2.4:48989|Desktop");
    CHECK(defaults.command->environment.value("AURORA_STREAM_OPTIONS") == "{}");
    request.launchOptions = QJsonObject{{"fps", "144"}};

    auto result = makeCommand(program, request, windows, environment);
    CHECK(result.error == CommandError::None && result.command);
    CHECK(result.command->arguments.join('|') == "--aurora-runtime|stream|192.0.2.4:48989|Desktop");
    CHECK(result.command->environment.value("AURORA_STREAM_OPTIONS") == R"({"fps":"144"})");
    CHECK(!result.command->captureOutput);
    for (const auto &key : inheritedKeys)
        CHECK(!result.command->environment.contains(key) || key == pairedHostKey);
    CHECK(result.command->environment.value(pairedHostKey) == uuid);
    CHECK(result.command->environment.value(QStringLiteral("AURORA_STREAM_TEST_SENTINEL")) == "preserved");

    result = makeCommand(fallback, request, windows, environment);
    CHECK(result.command && result.command->arguments.join('|') == "stream|192.0.2.4:48989|Desktop|--absolute-mouse|--fps|144|--no-quit-after");
    CHECK(!result.command->environment.contains("AURORA_STREAM_OPTIONS"));
    CHECK(!result.command->environment.contains(pairedHostKey));
    request.embeddedInvitation = invitation;
    request.readConnectionDetails = true;
    result = makeCommand(program, request, windows, environment);
    CHECK(result.command && result.command->captureOutput);
    CHECK(result.command->arguments.join('|') == "--aurora-runtime|stream|192.0.2.4:48989|Desktop");
    CHECK(result.command->environment.value(QStringLiteral("AURORA_EMBEDDED_SESSION")) == invitation);
    CHECK(result.command->environment.value(QStringLiteral("AURORA_CONNECTION_DETAILS")) == "1");
    CHECK(makeCommand(fallback, request, windows).error == CommandError::InvalidArguments);
    request.embeddedInvitation = QStringLiteral("invalid");
    CHECK(makeCommand(program, request, windows).error == CommandError::InvalidArguments);

    request.embeddedInvitation.clear();
    request.readConnectionDetails = false;
    request.deviceName = QStringLiteral("Device Name");
    request.sessionPreferences.insert(QStringLiteral("hdr"), QStringLiteral("off"));
    result = makeCommand(program, request, mac, environment);
    CHECK(result.command && result.command->captureOutput);
    CHECK(result.command->environment.value("AURORA_STREAM_OPTIONS") == R"({"fps":"144"})");
    CHECK(result.command->environment.value(QStringLiteral("AURORA_STREAM_DEVICE_NAME")) == "Device Name");
    CHECK(result.command->environment.value(QStringLiteral("AURORA_STREAM_PREFERENCES")) == "{\"hdr\":\"off\"}");
    request.sessionPreferences.insert(QStringLiteral("resolution"), QStringLiteral("1920x1080"));
    result = makeCommand(program, request, windows, environment);
    CHECK(result.command && result.command->environment.value(QStringLiteral("AURORA_STREAM_PREFERENCES"))
          == "{\"hdr\":\"off\",\"resolution\":\"1920x1080\"}");
    result = makeCommand(fallback, request, windows, environment);
    CHECK(result.command && !result.command->environment.contains(QStringLiteral("AURORA_STREAM_PREFERENCES")));

    request = Request{};
    request.route = {QHostAddress(QStringLiteral("fd7a:115c:a1e0::123")), 48989, uuid, false};
    request.operation = Operation::Pair;
    result = makeCommand(program, request, mac, environment);
    CHECK(result.command && !result.command->captureOutput);
    CHECK(result.command->arguments.join('|') == "--aurora-runtime|pair|[fd7a:115c:a1e0::123]:48989");
    request.operation = Operation::BackgroundPair;
    request.pairingId = pairId;
    request.pin = QStringLiteral("0042");
    result = makeCommand(program, request, windows, environment);
    CHECK(result.command && result.command->captureOutput);
    CHECK(!result.command->environment.contains(pairedHostKey));
    CHECK(result.command->arguments.join('|') == "--aurora-runtime|pair|--aurora-background|--aurora-pair-id|"
          + pairId + "|--pin|0042|[fd7a:115c:a1e0::123]:48989");
    request.pin = QStringLiteral("12345");
    CHECK(makeCommand(program, request, windows).error == CommandError::InvalidArguments);

    request.operation = Operation::Wallpaper;
    result = makeCommand(program, request, windows);
    CHECK(result.command && result.command->arguments.join('|') ==
          "--aurora-runtime|wallpaper|[fd7a:115c:a1e0::123]:48989|" + uuid + "|-");
    request.wallpaperRevision = QStringLiteral("--wrong");
    CHECK(makeCommand(program, request, windows).error == CommandError::InvalidArguments);
    for (auto operation : {Operation::Restart, Operation::Shutdown, Operation::PrivacyStatus,
                           Operation::PrivacyOn, Operation::PrivacyDisplayOff, Operation::PrivacyOff}) {
        request.operation = operation;
        result = makeCommand(program, request, windows);
        CHECK(result.command && result.command->arguments.at(3) == uuid);
        CHECK(makeCommand(fallback, request, windows).error == CommandError::BundledRuntimeRequired);
    }
    CHECK(result.command && result.command->arguments.join('|') ==
          "--aurora-runtime|privacy|[fd7a:115c:a1e0::123]:48989|" + uuid + "|off");

    Request display;
    display.route = localRoute();
    display.operation = Operation::DisplayControl;
    display.display = {QStringLiteral("create"), 0, 73};
    result = makeCommand(program, display, windows);
    CHECK(result.command && result.command->arguments.join('|') ==
        QStringLiteral("--aurora-runtime|display-control|192.0.2.4:48989|") + uuid + QStringLiteral("|create|73"));
    display.display = {QStringLiteral("select"), 4, 73};
    CHECK(makeCommand(program, display, windows).error == CommandError::InvalidArguments);
    for (const auto platform : {windows, mac}) {
        for (const auto &operation : {QStringLiteral("configure"), QStringLiteral("cadence")}) {
            for (int fps : {30, 60, 120, 144, 240}) {
                display.display = {operation, 4, 0, 2560, 1440, fps};
                result = makeCommand(program, display, platform);
                CHECK(result.command && result.command->arguments.join('|') ==
                    QStringLiteral("--aurora-runtime|display-control|192.0.2.4:48989|") + uuid +
                    QStringLiteral("|") + operation + QStringLiteral("|4|2560|1440|") + QString::number(fps));
            }
            display.display.id = 0;
            CHECK(makeCommand(program, display, platform).error == CommandError::InvalidArguments);
            display.display = {operation, 4, 73, 2560, 1440, 60};
            CHECK(makeCommand(program, display, platform).error == CommandError::InvalidArguments);
            display.display = {operation, 4, 0, 2560, 1440, 241};
            CHECK(makeCommand(program, display, platform).error == CommandError::InvalidArguments);
            display.display = {operation, 4, 0, 0, 1440, 60};
            CHECK(makeCommand(program, display, platform).error == CommandError::InvalidArguments);
        }
    }
    display.display = {QStringLiteral("configure"), 4, 0, 1728, 1080, 60};
    result = makeCommand(program, display, windows);
    CHECK(result.command && result.command->arguments.join('|') ==
        QStringLiteral("--aurora-runtime|display-control|192.0.2.4:48989|") + uuid +
        QStringLiteral("|configure|4|1728|1080|60"));
    for (const auto platform : {windows, mac}) {
        for (const int chroma : {420, 444}) {
            display.display.chroma = chroma;
            result = makeCommand(program, display, platform);
            CHECK(result.command && result.command->arguments.join('|').endsWith(
                QStringLiteral("|configure|4|1728|1080|60|") + QString::number(chroma)));
        }
        display.display.format = AURORA_VF_H265_REXT10_444;
        result = makeCommand(program, display, platform);
        CHECK(result.command && result.command->arguments.join('|').endsWith("|configure|4|1728|1080|60|444|2048"));
        display.display.chroma = 420;
        CHECK(makeCommand(program, display, platform).error == CommandError::InvalidArguments);
        display.display.format = AURORA_VF_H265_MAIN | AURORA_VF_H264_MAIN;
        CHECK(makeCommand(program, display, platform).error == CommandError::InvalidArguments);
        display.display.format = 0;
        display.display.chroma = 422;
        CHECK(makeCommand(program, display, platform).error == CommandError::InvalidArguments);
        display.display.chroma = 444;
        display.display.operation = QStringLiteral("cadence");
        CHECK(makeCommand(program, display, platform).error == CommandError::InvalidArguments);
        display.display.operation = QStringLiteral("configure");
    }
    display.display.chroma = 0;
    display.display.fps = 241;
    CHECK(makeCommand(program, display, windows).error == CommandError::InvalidArguments);

    Request safety;
    safety.route = {QHostAddress(QStringLiteral("2001:db8::5")), 48989, uuid, false, QByteArray(32, 's')};
    safety.safetySessionId = pairId;
    for (const auto platform : {windows, mac}) {
        result = makeCommand(program, safety, platform, environment);
        CHECK(result.command && result.command->environment.value(safetySessionKey) == pairId);
    }
    auto inherited = environment;
    inherited.insert("AURORA_STREAM_SAS_ALLOWED", "1");
    for (const auto platform : {windows, mac}) {
        auto interactive = safety;
        CHECK(!makeCommand(program, interactive, platform, inherited).command->environment.contains("AURORA_STREAM_SAS_ALLOWED"));
        interactive.allowSas = true;
        CHECK(makeCommand(program, interactive, platform, inherited).command->environment.value("AURORA_STREAM_SAS_ALLOWED") == "1");
        interactive.operation = Operation::SessionSafety;
        interactive.safetyAction = SessionSafetyAction::Sas;
        CHECK(makeCommand(program, interactive, platform, inherited).error == CommandError::InvalidArguments);
        CHECK(pairedSasArguments(interactive).join('|') == "session-safety|[2001:db8::5]:48989|" + uuid + "|" + pairId + "|sas");
        interactive.safetySessionId.clear();
        CHECK(pairedSasArguments(interactive).isEmpty());
        interactive.safetySessionId = pairId;
        interactive.route.certificateSha256.clear();
        CHECK(pairedSasArguments(interactive).isEmpty());
    }
    safety.operation = Operation::SessionSafety;
    safety.safetyAction = SessionSafetyAction::RestoreOff;
    result = makeCommand(program, safety, windows, environment);
    CHECK(result.command && result.command->arguments.join('|') ==
          "--aurora-runtime|session-safety|[2001:db8::5]:48989|" + uuid + "|" + pairId + "|restore-off");
    CHECK(!result.command->environment.contains(safetySessionKey));
    CHECK(result.command->environment.value("AURORA_GAMESTREAM_HOST_CERTIFICATE_SHA256") ==
          QString::fromLatin1(safety.route.certificateSha256.toHex()));
    CHECK(makeCommand(fallback, safety, windows, environment).error == CommandError::BundledRuntimeRequired);
    safety.safetyAction = SessionSafetyAction::GainStatus;
    result = makeCommand(program, safety, windows, environment);
    CHECK(result.command && result.command->arguments.last() == "gain-status");
    safety.safetyAction = SessionSafetyAction::GainSet;
    CHECK(makeCommand(program, safety, windows, environment).error == CommandError::InvalidArguments);
    for (const auto gain : {0, 37, 100}) {
        safety.audioGain = gain;
        result = makeCommand(program, safety, windows, environment);
        CHECK(result.command && result.command->arguments.join('|') ==
              "--aurora-runtime|session-safety|[2001:db8::5]:48989|" + uuid + "|" + pairId +
                  "|gain-" + QString::number(gain));
    }
    for (const auto gain : {-1, 101}) {
        safety.audioGain = gain;
        CHECK(makeCommand(program, safety, windows, environment).error == CommandError::InvalidArguments);
    }
    safety.audioGain.reset();
    safety.safetyAction = SessionSafetyAction::RestoreOff;
    safety.safetySessionId = pairId.toUpper();
    CHECK(makeCommand(program, safety, windows, environment).error == CommandError::InvalidArguments);
    safety.safetySessionId = pairId;
    safety.route.certificateSha256.clear();
    CHECK(makeCommand(program, safety, windows, environment).error == CommandError::InvalidArguments);

    Request quality;
    quality.operation = Operation::RouteProbe;
    quality.route = request.route;
    CHECK(!makeCommand(program, quality, windows).command);
    quality.route.certificateSha256 = QByteArray(32, 'p');
    const auto probe = makeCommand(program, quality, windows);
    CHECK(probe.command && probe.command->arguments.join('|') ==
          "--aurora-runtime|route-probe|[fd7a:115c:a1e0::123]:48989|" + uuid + "|sample");
    CHECK(probe.command->environment.value("AURORA_GAMESTREAM_HOST_CERTIFICATE_SHA256") ==
          QString::fromLatin1(quality.route.certificateSha256.toHex()));
    CHECK(!makeCommand(fallback, quality, windows).command);
    quality.operation = Operation::Stream;
    quality.resumeOnly = true;
    const auto resume = makeCommand(program, quality, windows);
    CHECK(resume.command && resume.command->environment.value("AURORA_STREAM_RESUME_ONLY") == "1");
    quality.route.certificateSha256.clear();
    CHECK(!makeCommand(program, quality, windows).command);

    request.operation = Operation::List;
    for (const auto *literal : {"example.invalid", "fe80::1%4", "0.0.0.0", "::", "239.0.0.1", "255.255.255.255"}) {
        request.route.address = QHostAddress(QString::fromLatin1(literal));
        CHECK(makeCommand(program, request, windows).error == CommandError::InvalidEndpoint);
    }
    request.route = {QHostAddress::LocalHost, 55001, uuid, true};
    result = makeCommand(program, request, windows, environment);
    CHECK(result.command && result.command->arguments.join('|') == "--aurora-runtime|list|127.0.0.1:55001");
    CHECK(result.command->environment.value(QStringLiteral("AURORA_GAMESTREAM_RELAY_BASE")) == "55001");
    CHECK(result.command->environment.value(QStringLiteral("AURORA_GAMESTREAM_HOST_UUID")) == uuid);
    CHECK(result.command->environment.value(pairedHostKey) == uuid);
    CHECK(makeCommand(fallback, request, windows).error == CommandError::BundledRuntimeRequired);
    for (const auto *literal : {"127.0.0.2", "::1", "::ffff:127.0.0.1", "192.0.2.1"}) {
        request.route.address = QHostAddress(QString::fromLatin1(literal));
        CHECK(makeCommand(program, request, windows).error == CommandError::InvalidRelay);
    }
    request.route.address = QHostAddress::LocalHost;
    for (int port : {5, 65515}) {
        request.route.port = port;
        CHECK(makeCommand(program, request, windows).error == CommandError::InvalidRelay);
    }
    request.route.port = 6;
    CHECK(makeCommand(program, request, windows).command);
    request.route.port = 65514;
    CHECK(makeCommand(program, request, windows).command);
    request.route.hostId.clear();
    CHECK(makeCommand(program, request, windows).error == CommandError::InvalidRelay);
    CHECK(makeCommand(QStringLiteral("AuroraStream.exe"), request, windows).error == CommandError::InvalidProgram);

    CHECK(makeProbeCommand(program, Probe::EmbeddedWindow, mac).error == CommandError::UnsupportedPlatform);
    CHECK(!probeSucceeded(Probe::Runtime, 0, "aurora-stream/2"));
    CHECK(!probeSucceeded(Probe::GameStreamRelay, 3, "aurora-gamestream-relay/1"));
    CHECK(!probeSucceeded(Probe::BackgroundPair, 0, "--aurora-background"));
}

Command fakeCommand(const QString &program, QProcessEnvironment environment)
{
    Request request;
    request.route = {QHostAddress::LocalHost, 55001, uuid, true};
    request.readConnectionDetails = true;
    auto result = makeCommand(program, request, windows, environment);
    CHECK(result.command);
    result.command->arguments.append(QStringList{QStringLiteral("--profile"), QStringLiteral("spaces \"quote\" and a trailing \\"), QString()});
    return *result.command;
}

void waitForReport(QProcess &child)
{
    CHECK(child.bytesAvailable() != 0 || child.waitForReadyRead(5000));
}

void checkFake(const QString &program)
{
    const auto environment = testEnvironment();
    for (const auto probe : {Probe::Runtime, Probe::GameStreamRelay, Probe::BackgroundPair,
#ifdef Q_OS_WIN
                             Probe::EmbeddedWindow
#endif
         }) {
        const auto result = makeProbeCommand(program, probe, windows, environment);
        CHECK(result.command);
        StreamProcess child;
        CHECK(child.launch(*result.command));
        CHECK(child.waitForFinished(5000));
        CHECK(child.exitStatus() == QProcess::NormalExit);
        CHECK(probeSucceeded(probe, child.exitCode(), child.readAllStandardOutput()));
    }

    auto test = environment;
    test.insert(QStringLiteral("AURORA_STREAM_TEST_EXIT"), QStringLiteral("7"));
    const auto command = fakeCommand(program, test);
    StreamProcess child;
    CHECK(child.launch(command));
    CHECK(child.waitForFinished(5000));
    CHECK(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 7);
    CHECK(!child.launch(command));
    CHECK(child.readAllStandardError().isEmpty());
    const auto diagnostics = child.diagnosticTail();
    CHECK(diagnostics.size() == StreamProcess::DiagnosticTailLimit);
    CHECK(!diagnostics.contains("old stderr record"));
    CHECK(diagnostics.endsWith("final stderr record\n") || diagnostics.endsWith("final stderr record\r\n"));
    CHECK(diagnostics.contains("session [redacted]"));
    CHECK(diagnostics.contains("password: [redacted]"));
    CHECK(diagnostics.contains("https://host/launch?[redacted]"));
    CHECK(diagnostics.contains("[private key redacted]"));
    CHECK(!diagnostics.contains("0123456789abcdef0123456789ABCDEF"));
    CHECK(!diagnostics.contains("hunter two"));
    CHECK(!diagnostics.contains("query-secret"));
    CHECK(!diagnostics.contains("private-body"));
    const auto report = QJsonDocument::fromJson(child.readAllStandardOutput()).object();
    CHECK(report.value(QStringLiteral("argv")).toArray() == QJsonArray::fromStringList(command.arguments));
    CHECK(report.value(QStringLiteral("verb")).toString() == "stream");
    CHECK(report.value(QStringLiteral("cwd")).toString() == QFileInfo(program).absolutePath());
    const auto reportedEnvironment = report.value(QStringLiteral("env")).toObject();
    CHECK(reportedEnvironment.value(QStringLiteral("AURORA_GAMESTREAM_RELAY_BASE")).toString() == "55001");
    CHECK(reportedEnvironment.value(QStringLiteral("AURORA_GAMESTREAM_HOST_UUID")).toString() == uuid);
    CHECK(reportedEnvironment.value(QStringLiteral("AURORA_CONNECTION_DETAILS")).toString() == "1");
    CHECK(!reportedEnvironment.contains(QStringLiteral("AURORA_EMBEDDED_SESSION")));
    CHECK(!reportedEnvironment.contains(QStringLiteral("AURORA_STREAM_DEVICE_NAME")));

    test.insert(QStringLiteral("AURORA_STREAM_TEST_HOLD"), QStringLiteral("1"));
    StreamProcess cancelled;
    CHECK(cancelled.launch(fakeCommand(program, test)));
    waitForReport(cancelled);
    cancelled.cancel();
    CHECK(cancelled.state() == QProcess::NotRunning || cancelled.waitForFinished(5000));

    auto missing = command;
    missing.program = QFileInfo(program).absoluteDir().filePath(QStringLiteral("Missing.exe"));
    StreamProcess failed;
    CHECK(failed.launch(missing));
    CHECK(!failed.waitForStarted(5000));
    CHECK(failed.error() == QProcess::FailedToStart);
}

#ifdef Q_OS_WIN
int superviseFake(const QString &program)
{
    StreamProcess child;
    auto environment = testEnvironment();
    environment.insert(QStringLiteral("AURORA_STREAM_TEST_HOLD"), QStringLiteral("1"));
    CHECK(child.launch(fakeCommand(program, environment)));
    waitForReport(child);
    const auto line = QByteArray::number(child.processId());
    std::puts(line.constData());
    std::fflush(stdout);
    return QCoreApplication::exec();
}

void checkWindowsJob(const QString &program)
{
    QProcess supervisor;
    supervisor.setProgram(QCoreApplication::applicationFilePath());
    supervisor.setArguments({QStringLiteral("--supervisor"), program});
    supervisor.start();
    waitForReport(supervisor);
    bool validPid = false;
    const DWORD pid = supervisor.readAllStandardOutput().trimmed().toULong(&validPid);
    CHECK(validPid && pid != 0);
    const HANDLE child = OpenProcess(SYNCHRONIZE, FALSE, pid);
    CHECK(child && WaitForSingleObject(child, 0) == WAIT_TIMEOUT);
    supervisor.kill();
    CHECK(supervisor.waitForFinished(5000));
    const DWORD result = WaitForSingleObject(child, 5000);
    CloseHandle(child);
    CHECK(result == WAIT_OBJECT_0);
}
#endif

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QRect frame(440, 200, 1040, 640);
    const QSize viewport(1040, 596);
    const QSize minimum(400, 280);
    const QRect work(0, 0, 1920, 1040);
    for (const QSize video : {QSize(1920, 1080), QSize(2940, 1912), QSize(1920, 1200),
                              QSize(1080, 1920), QSize(3440, 1440)}) {
        const auto fitted = initialVideoFrame(frame, viewport, video, work, minimum);
        const auto content = fitted.size() - (frame.size() - viewport);
        CHECK(work.contains(fitted));
        CHECK(fitted.center() == frame.center());
        CHECK(fitted.height() <= 936);
        CHECK(qAbs(content.height() - double(content.width()) * video.height() / video.width()) <= 1);
    }
    CHECK(initialVideoFrame(frame, viewport, {}, work, minimum) == frame);
    const QRect secondary(-1280, -80, 1280, 720);
    CHECK(secondary.contains(initialVideoFrame(QRect(-490, 100, 1040, 640), viewport,
                                              QSize(1600, 1200), secondary, minimum)));
    const auto arguments = app.arguments();
#ifdef Q_OS_WIN
    if (arguments.size() == 3 && arguments.at(1) == "--supervisor")
        return superviseFake(arguments.at(2));
#endif
    CHECK(arguments.size() == 2);
    QTemporaryDir temp;
    CHECK(temp.isValid());
    const QDir base(temp.path());
    checkDiscovery(base);
    checkCommands(base);

    const auto current = parseRouteQuality("aurora-route/1,3,90\n");
    const auto better = parseRouteQuality("aurora-route/1,3,65");
    const auto withinThreshold = parseRouteQuality("aurora-route/1,3,79");
    const auto unreliable = parseRouteQuality("aurora-route/1,2,15");
    CHECK(current && better && withinThreshold && unreliable);
    CHECK(betterRouteQuality(*current, *better));
    CHECK(!betterRouteQuality(*current, *withinThreshold));
    CHECK(!betterRouteQuality(*current, *unreliable));
    CHECK(betterRouteQuality({1, 30}, {3, 30}));
    CHECK(betterRouteQuality({0, 0}, {2, 90}));
    CHECK(!betterRouteQuality({0, 0}, {1, 90}));
    CHECK(!parseRouteQuality("aurora-route/1,4,20"));
    CHECK(!parseRouteQuality("aurora-route/1,0,20"));
    CHECK(!parseRouteQuality("aurora-route/1,1,5001"));
    CHECK(!parseRouteQuality("aurora-route/1,1,-1"));
    const auto fakeDir = base.filePath(QStringLiteral("Aurora Stream test with spaces"));
    CHECK(QDir().mkpath(fakeDir));
#ifdef Q_OS_WIN
    const auto program = QDir(fakeDir).filePath(QStringLiteral("AuroraStream.exe"));
#else
    const auto program = QDir(fakeDir).filePath(QStringLiteral("AuroraStream"));
#endif
    CHECK(QFile::copy(arguments.at(1), program));
    checkFake(program);
#ifdef Q_OS_WIN
    checkWindowsJob(program);
#endif
}
