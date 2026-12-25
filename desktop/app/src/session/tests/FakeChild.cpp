// SPDX-License-Identifier: GPL-3.0-only
#include "AuroraStreamEntry.h"
#include "AuroraStreamStartup.h"
#include "AuroraStreamSessionProtocol.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSize>
#include <QTimer>

#include <cstdio>
#include <cstring>
#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <QSocketNotifier>
#include <poll.h>
#include <unistd.h>
#endif

namespace {

void report(const char *line)
{
    std::puts(line);
    std::fflush(stdout);
}

#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
int fakeMacFloatingBall()
{
    using namespace Aurora::StreamSession;
    report(SwitchReady);
    report(CompanionUiReady);
    QFile log(qEnvironmentVariable("AURORA_TEST_VIDEO_LOG"));
    if (!log.open(QIODevice::WriteOnly))
        return 70;
    for (int i = 0; i < 2; ++i) {
        char frame[PairedControlRequestLimit + 2];
        if (!std::fgets(frame, sizeof frame, stdin))
            return 71;
        const QByteArray line(frame);
        if (i == 1 && line.startsWith(SystemKeys)) {
            if (log.write(line) != line.size() || !log.flush()) return 73;
            --i;
            continue;
        }
        if (!line.startsWith(CompanionUiState) || !line.endsWith('\n'))
            return 72;
        const auto json = line.mid(sizeof CompanionUiState - 1);
        if (log.write(json) != json.size() || !log.flush())
            return 73;
        if (i == 0) {
            report("aurora-stream-setting/1\tfullscreen-floating-ball\toff");
            report("aurora-stream-setting/1\tfullscreen-top-bar-reveal\toff");
        }
    }
    return 0;
}

int fakeMacReconfigure(QCoreApplication &app, const QByteArray &mode)
{
    using namespace Aurora::StreamSession;
    auto args = app.arguments();
    const auto options = QJsonDocument::fromJson(qgetenv(Aurora::Stream::OptionsKey));
    if (!options.isObject() || !Aurora::Stream::validLaunchOptions(options.object())) return 72;
    args.append(Aurora::Stream::engineArguments(options.object(), true, true));
    const auto value = [&](const QString &name) {
        const auto index = args.indexOf(name);
        return index >= 0 ? args.value(index + 1) : QString();
    };
    const bool resumed = qEnvironmentVariableIsSet("AURORA_STREAM_RESUME_ONLY");
    const auto audio = value("--audio-config");
    const auto entry = QStringList{QStringLiteral("start"), resumed ? "resume" : "initial", args.value(2), args.value(3),
        qEnvironmentVariable("AURORA_GAMESTREAM_HOST_CERTIFICATE_SHA256"), qEnvironmentVariable("AURORA_STREAM_SAFETY_SESSION"),
        audio, value("--bitrate"), args.contains("--mouse-buttons-swap") ? "swap" : "normal",
        args.contains("--audio-on-host") ? "local-audio" : "quiet-host"}.join('|').toUtf8() + '\n';
    QFile log(qEnvironmentVariable("AURORA_TEST_VIDEO_LOG"));
    if (!log.open(QIODevice::WriteOnly | QIODevice::Append) || log.write(entry) != entry.size() || !log.flush())
        return 70;
    log.close();

    if (resumed && mode == "mac-reconfigure-rollback" && audio == "5.1-surround")
        return 4;

    const bool legacy = mode == "mac-reconfigure-legacy";
    char inputFrame[sizeof(SwitchRequest) - 1];
    std::size_t filled = 0;
    QTimer commands;
    if (qEnvironmentVariableIntValue(SwitchChannel) == 1) {
        QObject::connect(&commands, &QTimer::timeout, &app, [&] {
#ifdef Q_OS_WIN
            const auto pipe = GetStdHandle(STD_INPUT_HANDLE);
            DWORD available = 0;
            const auto remaining = static_cast<DWORD>(sizeof(inputFrame) - filled);
            if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) || !available)
                return;
            DWORD count = 0;
            if (!ReadFile(pipe, inputFrame + filled, available < remaining ? available : remaining, &count, nullptr))
                return;
#else
            pollfd descriptor {STDIN_FILENO, POLLIN, 0};
            if (poll(&descriptor, 1, 0) <= 0 || !(descriptor.revents & POLLIN))
                return;
            const auto count = read(STDIN_FILENO, inputFrame + filled, sizeof(inputFrame) - filled);
            if (count <= 0)
                return;
#endif
            filled += static_cast<std::size_t>(count);
            if (filled != sizeof(inputFrame))
                return;
            filled = 0;
            const QByteArray frame(inputFrame, sizeof(inputFrame));
            if (frame == ReconfigureDenied) {
                QFile denied(qEnvironmentVariable("AURORA_TEST_VIDEO_LOG") + ".denied");
                if (!denied.open(QIODevice::WriteOnly | QIODevice::Append) || denied.write("deny\n") != 5 || !denied.flush())
                    app.exit(72);
                return;
            }
            if (frame != SwitchRequest) {
                app.exit(72);
                return;
            }
            if (mode == "mac-reconfigure-denied") {
                report("aurora-playback/1,switch-denied-extra");
                report(SwitchDenied);
            } else {
                app.exit(mode == "mac-reconfigure-loss" ? TransportLost : RouteSwitched);
            }
        });
        commands.start(10);
    }

    QTimer exitGate;
    QObject::connect(&exitGate, &QTimer::timeout, &app, [&] {
        if (QFile::exists(qEnvironmentVariable("AURORA_TEST_PLAYBACK_EXIT")))
            app.quit();
    });
    exitGate.start(15);

    QTimer::singleShot(0, &app, [&] {
        report(legacy ? PlaybackReady : SwitchReady);
        if (resumed)
            return;
        report("aurora-stream-setting/1\tdisplay-mode\tfullscreen");
        report("aurora-stream-setting/1\tmouse-buttons-swap\ton");
        report("aurora-stream-setting/1\tbitrate\t18000");
        report("aurora-stream-reconfigure/0\tfps\t30");
        report("aurora-stream-reconfigure/1\tfps\t030");
        if (mode == "mac-reconfigure-bitrate")
            report("aurora-stream-reconfigure/1\tbitrate\t16000");
        else if (mode == "mac-reconfigure-host-audio")
            report("aurora-stream-reconfigure/1\taudio-on-host\ton");
        else
            report("aurora-stream-reconfigure/1\taudio-config\t5.1-surround");
    });
    return app.exec();
}
#endif

#ifdef Q_OS_WIN
bool matchesControlRoute(char **argv)
{
    const auto endpoint = QByteArray(argv[2]);
    const auto host = QByteArray(argv[3]);
    const auto relay = qgetenv("AURORA_TEST_STREAM_RELAY");
    const auto expectedPin = qgetenv("AURORA_TEST_STREAM_PIN");
    return (expectedPin.isEmpty() || expectedPin == qgetenv("AURORA_GAMESTREAM_HOST_CERTIFICATE_SHA256")) &&
        endpoint == qgetenv("AURORA_TEST_STREAM_ENDPOINT") && host == qgetenv("AURORA_TEST_STREAM_HOST") &&
        qgetenv("AURORA_GAMESTREAM_RELAY_BASE") == relay && !qEnvironmentVariableIsSet("AURORA_EMBEDDED_SESSION") &&
        qgetenv("AURORA_GAMESTREAM_HOST_UUID") == (relay.isEmpty() ? QByteArray() : host);
}

bool recordSafety(const QByteArray &action, const QByteArray &session)
{
    QFile log(qEnvironmentVariable("AURORA_TEST_SAFETY_LOG"));
    const auto entry = action + ' ' + session + '\n';
    return log.open(QIODevice::Append) && log.write(entry) == entry.size() && log.flush();
}

int fakeSafety(int argc, char **argv)
{
    const auto session = QByteArray(argv[5]);
    const auto action = QByteArray(argv[6]);
    if (!matchesControlRoute(argv + 1) || session.size() != 32 ||
        qEnvironmentVariableIsSet("AURORA_STREAM_SAFETY_SESSION") || !recordSafety(action, session))
        return 26;

    if (action.startsWith("gain-")) {
        const auto gainMode = qgetenv("AURORA_TEST_AUDIO_GAIN_MODE");
        if (gainMode.isEmpty()) {
            report("unsupported");
            return 0;
        }
        QFile gainFile(qEnvironmentVariable("AURORA_TEST_SAFETY_LOG") + '.' + QString::fromLatin1(session) + ".gain");
        QByteArray gain = "100";
        if (action == "gain-status") {
            if (gainFile.open(QIODevice::ReadOnly))
                gain = gainFile.readAll();
        } else {
            if (gainMode == "hold-write") {
                QCoreApplication app(argc, argv);
                return app.exec();
            }
            gain = action.mid(5);
            Sleep(120);
            if (!gainFile.open(QIODevice::WriteOnly) || gainFile.write(gain) != gain.size() || !gainFile.flush())
                return 27;
            if (gainMode == "lose-reply")
                return 4;
        }
        report(("gain " + gain).constData());
        return 0;
    }

    const auto mode = qgetenv("AURORA_TEST_SAFETY_MODE");
    QFile stateFile(qEnvironmentVariable("AURORA_TEST_SAFETY_LOG") + ".state");
    auto state = QByteArray("0 1 0");
    if (stateFile.open(QIODevice::ReadOnly)) {
        state = stateFile.readAll();
        stateFile.close();
    }
    if (action == "finish" && mode == "hold-finish") {
        QCoreApplication app(argc, argv);
        return app.exec();
    }
    if (action == "status" && mode == "pending-status") {
        report("pending");
        return 0;
    }
    if (action == "status" && mode == "malformed") {
        report("ok 0 1 0 1 2 1");
        return 0;
    }
    if (action == "mute-on") {
        state[0] = '1';
        if (!stateFile.open(QIODevice::WriteOnly) || stateFile.write(state) != state.size())
            return 27;
        report("pending");
        return 0;
    }
    if (action == "lock-on") {
        if (mode == "retry-lock") {
            QFile requests(qEnvironmentVariable("AURORA_TEST_SAFETY_LOG"));
            if (requests.open(QIODevice::ReadOnly) && requests.readAll().count("lock-on ") == 1) {
                report("failed");
                return 0;
            }
        }
        state[4] = '1';
        if (!stateFile.open(QIODevice::WriteOnly) || stateFile.write(state) != state.size())
            return 27;
    } else if (action != "status" && action != "finish") {
        return 28;
    }
    report(("ok " + state + " 1 1 1").constData());
    return 0;
}

int fakeBitrate(int argc, char **argv)
{
    if (argc < 5 || !matchesControlRoute(argv))
        return 23;
    const QByteArray session(32, 'a');
    const bool pending = qEnvironmentVariableIsSet("AURORA_TEST_BITRATE_PENDING");
    QFile settled(qEnvironmentVariable("AURORA_TEST_PRIVACY_LOG") + QStringLiteral(".bitrate"));
    if (argc == 5 && QByteArray(argv[4]) == "status") {
        QFile reads(settled.fileName() + QStringLiteral("-reads"));
        if (!reads.open(QIODevice::WriteOnly | QIODevice::Append) || reads.write("status\n") != 7)
            return 25;
        reads.close();
        QFile resumed(qEnvironmentVariable("AURORA_TEST_VIDEO_LOG") + ".resumed-bitrate");
        if (resumed.open(QIODevice::ReadOnly)) {
            const int kbps = resumed.readAll().toInt();
            report(("status " + QByteArray(32, 'b') + ' ' + QByteArray::number(kbps) + ' ' +
                    QByteArray::number(kbps * 4 / 5) + ' ' + QByteArray::number(qMax(kbps, 25000)) + " 1").constData());
            return 0;
        }
        const auto mode = qgetenv("AURORA_TEST_BITRATE_STATUS");
        if (!mode.isEmpty()) {
            report(mode.constData());
            return 0;
        }
        report(("status " + session + (pending && settled.exists() ? " 15000 12000 25000 8" : " 20000 16000 25000 7")).constData());
        return 0;
    }
    if (argc == 8 && QByteArray(argv[4]) == "set" && QByteArray(argv[5]) == session &&
        QByteArray(argv[6]) == "15000" && QByteArray(argv[7]) == "7") {
        if (qgetenv("AURORA_TEST_STREAM_MODE") == "video-format") {
            QFile log(qEnvironmentVariable("AURORA_TEST_VIDEO_LOG"));
            const QByteArray event = "bitrate 15000\n";
            if (!log.open(QIODevice::Append) || log.write(event) != event.size())
                return 25;
            if (qEnvironmentVariableIsSet("AURORA_TEST_BITRATE_REJECT")) {
                report("rejected");
                return 0;
            }
        }
        if (pending) {
            if (!settled.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                return 24;
            report("pending");
        } else {
            report(("applied " + session + " 15000 12000 25000 8").constData());
        }
        return 0;
    }
    return 24;
}

int fakePrivacy(int argc, char **argv)
{
    if (!matchesControlRoute(argv))
        return 23;
    const auto operation = QByteArray(argv[4]);
    if (operation != "status" && operation != "on" && operation != "off" && operation != "display-off")
        return 24;

    QCoreApplication app(argc, argv);
    QFile log(qEnvironmentVariable("AURORA_TEST_PRIVACY_LOG"));
    const auto record = operation + ' ' + QByteArray::number(app.applicationPid()) + '\n';
    if (!log.open(QIODevice::WriteOnly | QIODevice::Append) || log.write(record) != record.size() || !log.flush())
        return 25;
    log.close();

    const auto mode = qgetenv("AURORA_TEST_PRIVACY_MODE");
    if (mode == "hold")
        return app.exec();
    if (mode == "failed")
        return 4;
    const auto reply = mode == "unavailable" || mode == "unsupported" ? mode :
        operation == "status" || (mode == "no-virtual-display" && operation == "display-off")
            ? QByteArray("off") : operation;
    QTimer::singleShot(120, &app, [&app, reply] {
        report(reply.constData());
        app.quit();
    });
    return app.exec();
}

struct FakePlaybackReply
{
    int exitCode;
    QByteArray body;
};

FakePlaybackReply videoFormatReply(const QList<QByteArray> &args)
{
    if (args.size() < 4 || args[0] != "display-control")
        return {24, {}};
    const auto gate = qEnvironmentVariable("AURORA_TEST_VIDEO_READY");
    QFile configured(gate + QStringLiteral(".configured"));
    const auto operation = args[3];
    const QByteArray inventory = R"("activeDisplayId":10,"canCreate":false,"canConfigure":true,"canSetFps":true,"displays":[
        {"id":10,"kind":"physical","name":"Fixture","ready":true,"removable":false,"width":1920,"height":1080}])";
    const QByteArray current = R"("status":"ok","videoWidth":2560,"videoHeight":1440,"videoFps":144)";
    QFile commit(gate);
    const auto replyMode = commit.open(QIODevice::ReadOnly) ? commit.readAll() : QByteArray();
    const auto reportState = [&](const QByteArray &state) {
        auto response = '{' + state + ',' + inventory + '}';
        response.replace('\n', ' ');
        return FakePlaybackReply{0, response};
    };
    if (operation == "cadence") {
        if (args.mid(4) != QList<QByteArray>{"10", "1920", "1080", "120"}) return {25, {}};
        return reportState(R"("status":"ok","videoWidth":1920,"videoHeight":1080,"videoFps":120)");
    }
    if (operation == "configure" && args.mid(4) == QList<QByteArray>{"10", "1920", "1080", "30", "420", "512"}) {
        if (!configured.open(QIODevice::WriteOnly | QIODevice::NewOnly) || configured.write("hdr") != 3)
            return {25, {}};
        return reportState(R"("status":"pending","pendingDisplayId":10,"switchGeneration":7,"firstFrame":49)");
    }
    if (operation == "configure" && args.mid(4) == QList<QByteArray>{"10", "1920", "1080", "30", "444"}) {
        if (!configured.open(QIODevice::WriteOnly | QIODevice::NewOnly) || configured.write("444") != 3)
            return {25, {}};
        return reportState(R"("status":"pending","pendingDisplayId":10,"switchGeneration":7,"firstFrame":49)");
    }
    if (operation == "configure") {
        if (args.size() != 8 || args[4] != "10" || args[5] != "2560" || args[6] != "1440" || args[7] != "144" ||
            !configured.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return {25, {}};
        if (replyMode == "already-current")
            return reportState(current + R"(,"displayId":10)");
        // An actual format change is pending, but the configure reply was lost.
        return {4, {}};
    }
    if (args.size() != 4 || operation != "list")
        return {24, {}};
    if (qEnvironmentVariableIsSet("AURORA_TEST_FORMATS") && !configured.exists())
        return reportState(R"("status":"ok","videoWidth":1920,"videoHeight":1080,"videoFps":30,"videoFormat":1,"videoFormats":8705)");
    if (!configured.exists())
        return reportState(R"("status":"ok","videoWidth":1920,"videoHeight":1080,"videoFps":30,"videoChroma":420,"canConfigureChroma":true)");
    if (replyMode == "already-current")
        return reportState(current);
    if (!commit.isOpen() || !QFile::exists(gate + QStringLiteral(".presented")))
        return reportState(R"("status":"pending","pendingDisplayId":10,"switchGeneration":7,"firstFrame":49)");
    if (qEnvironmentVariableIsSet("AURORA_TEST_FORMATS"))
        return reportState(R"("status":"ok","videoWidth":1920,"videoHeight":1080,"videoFps":30,"switchGeneration":7,"videoFormat":512,"videoFormats":8705)");
    if (configured.open(QIODevice::ReadOnly) && configured.readAll() == "444")
        return reportState(R"("status":"ok","videoWidth":1920,"videoHeight":1080,"videoFps":30,"videoChroma":444,"canConfigureChroma":true)");
    return reportState(replyMode == "wrong-fps" ?
        QByteArray(R"("status":"ok","videoWidth":2560,"videoHeight":1440,"videoFps":120)") : current);
}

FakePlaybackReply inPlaybackReply(const QList<QByteArray> &args)
{
    if (args.size() == 4 && args[0] == "privacy" && args[3] == "status")
        return {0, "off"};
    if (args.size() == 4 && args[0] == "bitrate" && args[3] == "status") {
        QFile reads(qEnvironmentVariable("AURORA_TEST_PRIVACY_LOG") + QStringLiteral(".bitrate-reads"));
        if (!reads.open(QIODevice::Append) || reads.write("status\n") != 7)
            return {4, {}};
        return {0, "status " + QByteArray(32, 'a') + " 20000 16000 25000 7"};
    }
    if (args.size() == 5 && args[0] == "session-safety") {
        if (args[4] == "sas") {
            // Fixture only. No system calls, network requests or input injection.
            QFile records(qEnvironmentVariable("AURORA_TEST_SAFETY_LOG") + ".manual");
            if (qgetenv(Aurora::StreamSession::SasAllowed) != "1" ||
                args[3] != qgetenv("AURORA_STREAM_SAFETY_SESSION") ||
                !records.open(QIODevice::Append) || records.write("manual\n") != 7)
                return {4, {}};
            return {0, "policy-disabled"};
        }
        if (args[4] == "gain-status")
            return {0, "gain 100"};
        if (args[4] == "status" || args[4] == "finish")
            return {0, "ok 0 1 0 1 1 1"};
    }
    return videoFormatReply(args);
}

int fakeVideoFormat(int argc, char **argv)
{
    if (qgetenv("AURORA_TEST_STREAM_MODE") != "video-format" || !matchesControlRoute(argv) ||
        qEnvironmentVariableIsSet("AURORA_TEST_PAIRED_PLAYBACK_CONTROL"))
        return 24;
    QList<QByteArray> args;
    for (int index = 1; index < argc; ++index)
        args.append(argv[index]);
    const auto reply = videoFormatReply(args);
    if (!reply.body.isEmpty())
        report(reply.body.constData());
    return reply.exitCode;
}

LPCWSTR wide(const QString &text)
{
    return reinterpret_cast<LPCWSTR>(text.utf16());
}

bool recordVideo(const QByteArray &event, const QByteArray &fps)
{
    QFile log(qEnvironmentVariable("AURORA_TEST_VIDEO_LOG"));
    const auto line = event + ' ' + fps + '\n';
    return log.open(QIODevice::Append) && log.write(line) == line.size() && log.flush();
}

bool hasHost(HWND hwnd, DWORD expectedPid, const QString &property)
{
    DWORD pid = 0;
    return GetWindowThreadProcessId(hwnd, &pid) && pid == expectedPid
        && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD)
        && GetPropW(hwnd, wide(property)) == reinterpret_cast<HANDLE>(1);
}

HWND makeChild(HWND host, const wchar_t *windowClass)
{
    RECT bounds{};
    if (!GetClientRect(host, &bounds))
        return nullptr;
    const auto child = CreateWindowExW(0, windowClass, L"", WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                       0, 0, qMax(1L, bounds.right), qMax(1L, bounds.bottom),
                                       host, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (child)
        ShowWindow(child, SW_SHOWNOACTIVATE);
    return child;
}

LRESULT CALLBACK paintVideo(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        const auto dc = BeginPaint(window, &paint);
        const auto brush = CreateSolidBrush(RGB(19, 71, 103));
        FillRect(dc, &paint.rcPaint, brush);
        DeleteObject(brush);
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}
#endif

} // namespace

int main(int argc, char **argv)
{
    const bool supervisor = argc > 1;
    if (supervisor) {
#ifdef Q_OS_WIN
        if (argc == 7 && !std::strcmp(argv[1], "--aurora-runtime") && !std::strcmp(argv[2], "session-safety"))
            return fakeSafety(argc, argv);
#endif
        const auto invocation = prepareAuroraStreamInvocation(argc, argv);
        if (invocation.operation == AuroraStreamOperation::Exit)
            return invocation.exitCode;
#ifdef Q_OS_WIN
        if (argc == 5 && std::strcmp(argv[1], "privacy") == 0)
            return fakePrivacy(argc, argv);
        if (std::strcmp(argv[1], "bitrate") == 0)
            return fakeBitrate(argc, argv);
        if (argc >= 5 && std::strcmp(argv[1], "display-control") == 0)
            return fakeVideoFormat(argc, argv);
#endif
        if (argc == 3 && !std::strcmp(argv[2], Aurora::Stream::AwaitLaunch)) {
            if (qEnvironmentVariableIsSet("AURORA_GAMESTREAM_HOST_CERTIFICATE_SHA256")) return 81;
            if (qgetenv("AURORA_TEST_STREAM_MODE") == "mac-early-close") return 0;
            QFile trace(qEnvironmentVariable("AURORA_TEST_VIDEO_LOG"));
            if (!trace.open(QIODevice::WriteOnly)) return 82;
            auto record = [&](const QByteArray &value) {
                trace.write(value + '\n');
                trace.flush();
            };
            record("window");
            char line[65536];
            while (std::fgets(line, sizeof line, stdin)) {
                const auto data = QJsonDocument::fromJson(line).object();
                if (data.contains("progress")) {
                    record(data.value("progress").toString().toUtf8());
                    continue;
                }
                QStringList args{QStringLiteral("AuroraStream")};
                if (!Aurora::Stream::applyStartupLaunch(data, args) ||
                    args.value(2).toUtf8() != qgetenv("AURORA_TEST_STREAM_ENDPOINT") ||
                    args.value(3) != "Desktop" ||
                    qgetenv("AURORA_GAMESTREAM_HOST_CERTIFICATE_SHA256") != QByteArray(32, 'f').toHex() ||
                    qgetenv("AURORA_STREAM_ROUTE_SWITCH") != "1") return 83;
                report(Aurora::StreamSession::LaunchAccepted);
                record("play");
                report(Aurora::StreamSession::SwitchReady);
                return 0;
            }
            return 84;
        }
        if (argc < 4 || std::strcmp(argv[1], "stream") || std::strcmp(argv[3], "Desktop")
            || QByteArray(argv[2]) != qgetenv("AURORA_TEST_STREAM_ENDPOINT")) {
            return 17;
        }
        const auto relay = qgetenv("AURORA_TEST_STREAM_RELAY");
        if ((!relay.isEmpty() && qgetenv("AURORA_GAMESTREAM_HOST_UUID") != qgetenv("AURORA_TEST_STREAM_HOST"))
            || qgetenv("AURORA_GAMESTREAM_RELAY_BASE") != relay) {
            return 18;
        }
#ifdef Q_OS_WIN
        const auto safetySession = qgetenv("AURORA_STREAM_SAFETY_SESSION");
        if (!safetySession.isEmpty() && !recordSafety("start", safetySession))
            return 29;
#endif
        QFile launched(qEnvironmentVariable("AURORA_TEST_STREAM_LAUNCHED"));
        if (!launched.open(QIODevice::WriteOnly))
            return 19;
    }
    QCoreApplication app(argc, argv);
    const auto mode = qgetenv("AURORA_TEST_STREAM_MODE");
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    if (mode == "mac-floating-ball")
        return fakeMacFloatingBall();
    if (mode.startsWith("mac-reconfigure-"))
        return fakeMacReconfigure(app, mode);
#endif
#ifdef Q_OS_WIN
    const bool formatPlayback = mode == "video-format";
    const bool usePairedPlaybackControl = formatPlayback && qEnvironmentVariableIsSet("AURORA_TEST_PAIRED_PLAYBACK_CONTROL");
    const bool recordPlayback = mode == "video" || mode == "video-ignore-stop" || formatPlayback;
    QByteArray fps;
    if (recordPlayback) {
        const auto options = QJsonDocument::fromJson(qgetenv("AURORA_STREAM_OPTIONS")).object();
        fps = options.value("fps").toString().toLatin1();
        // Playback lifecycle cases use audio changes. FPS changes cannot restart playback.
        if (!formatPlayback && options.contains("audio-config"))
            fps = options.value("audio-config").toString().toLatin1();
        if (formatPlayback && fps == "144" && options.contains("bitrate")) {
            QFile resumed(qEnvironmentVariable("AURORA_TEST_VIDEO_LOG") + ".resumed-bitrate");
            const auto kbps = options.value("bitrate").toString().toLatin1();
            if (!resumed.open(QIODevice::WriteOnly) || resumed.write(kbps) != kbps.size())
                return 76;
        }
        // Keep the exclusive handle open until process exit. A successor that
        // starts before this process has exited cannot acquire it.
        const auto lock = CreateFileW(wide(qEnvironmentVariable("AURORA_TEST_VIDEO_LOCK")),
                                      GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (lock == INVALID_HANDLE_VALUE) {
            recordVideo("overlap", fps);
            return 75;
        }
        if (!recordVideo("start", fps))
            return 76;
        if (!formatPlayback && fps == "7.1-surround") {
            recordVideo("failed", fps);
            return 74;
        }
    }
    const auto fields = qEnvironmentVariable("AURORA_EMBEDDED_SESSION").split(QLatin1Char(':'));
    if (fields.size() != 3 || fields[2].size() != 32)
        return 74;
    const auto host = reinterpret_cast<HWND>(static_cast<quintptr>(fields[0].toLongLong()));
    const DWORD pid = fields[1].toUInt();
    const auto tag = QStringLiteral("Aurora.Embedded.") + fields[2];
    if (!hasHost(host, pid, tag))
        return 74;

    const auto prefix = QStringLiteral("Local\\") + tag;
    const auto ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, wide(prefix + QStringLiteral(".ready")));
    const auto stop = OpenEventW(SYNCHRONIZE, FALSE, wide(prefix + QStringLiteral(".stop")));
    const auto fullscreen = OpenEventW(EVENT_MODIFY_STATE, FALSE, wide(prefix + QStringLiteral(".fullscreen")));
    if (!ready || !stop || !fullscreen)
        return 74;
    if (mode == "attach-fail")
        return 74;

    WNDCLASSW wc{};
    wc.lpfnWndProc = paintVideo;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"AuroraEmbeddedStreamSurface";
    if (!RegisterClassW(&wc))
        return 74;

    const HWND stage = makeChild(host, L"STATIC");
    if (!stage || GetParent(stage) != host)
        return 74;
    report("aurora-connection-stage/1,qt");
    if (formatPlayback && qEnvironmentVariableIsSet("AURORA_TEST_FORMATS"))
        report((QByteArray(Aurora::StreamSession::VideoFormatsAvailable) + "1,513").constData());
    else if (formatPlayback && usePairedPlaybackControl)
        report(Aurora::StreamSession::VideoChromaAvailable);
    if (qEnvironmentVariableIsSet("AURORA_TEST_PINNED_CONTROL"))
        report(Aurora::StreamSession::PinnedControlAvailable);
    if (usePairedPlaybackControl)
        report(Aurora::StreamSession::PairedControlAvailable);

    HWND video = nullptr;
    QSize lastSize;
    QByteArray pending;
    bool receivedStop = false;
    bool fixtureWeak = true;
    const auto showVideo = [&] {
        video = makeChild(host, wc.lpszClassName);
        if (!video || GetParent(video) != host) {
            app.exit(74);
            return;
        }
        ShowWindow(stage, SW_HIDE);
        if (recordPlayback)
            recordVideo("ready", fps);
        SetEvent(ready);
    };
    const bool deferReady = recordPlayback && !formatPlayback && (fps == "120" || fps == "5.1-surround");
    if (supervisor) {
        if (!deferReady)
            QTimer::singleShot(40, &app, showVideo);
        // Command acknowledgments must share stdout with complete telemetry records.
        if (mode == "fullscreen")
            report("aurora-connection/1,1920,1080,0,0,0,-1,-1,0,0");
        const bool splitTelemetry = !usePairedPlaybackControl && mode != "companion";
        QTimer::singleShot(75, &app, [splitTelemetry] {
            const QByteArray noise(800, 'x');
            report(noise.constData());
            if (splitTelemetry) {
                std::fputs("aurora-connection/1,1920,1080,2,", stdout);
                std::fflush(stdout);
            }
        });
        QTimer::singleShot(105, &app, [splitTelemetry] {
            report(splitTelemetry ? "5994,18000,100,4200,30,1"
                                  : "aurora-connection/1,1920,1080,2,5994,18000,100,4200,30,1");
        });
        if (mode == "fullscreen")
            QTimer::singleShot(220, &app, [fullscreen] {
                SetEvent(fullscreen);
                report("aurora-stream-reveal-bar/1");
            });
    }
    QTimer tick;
    QObject::connect(&tick, &QTimer::timeout, &app, [&] {
        if (mode == "quality-reset") {
            const bool weak = !QFile::exists(qEnvironmentVariable("AURORA_TEST_PLAYBACK_EXIT"));
            if (weak != fixtureWeak) {
                fixtureWeak = weak;
                report(weak ? "aurora-connection/1,1920,1080,2,5994,18000,100,4200,30,1"
                            : "aurora-connection/1,1920,1080,2,5994,18000,0,4200,30,0");
            }
        }
        if ((mode == "exit-on-fixture" || mode == "transport-loss") &&
            QFile::exists(qEnvironmentVariable("AURORA_TEST_PLAYBACK_EXIT"))) {
            app.exit(mode == "transport-loss" ? Aurora::StreamSession::TransportLost : 0);
            return;
        }
        if (WaitForSingleObject(stop, 0) == WAIT_OBJECT_0) {
            if (mode == "ignore-stop" || mode == "video-ignore-stop")
                return;
            if (supervisor) {
                if (!receivedStop) {
                    receivedStop = true;
                    QTimer::singleShot(240, &app, &QCoreApplication::quit);
                }
                return;
            }
            report("fixture-stop-event");
            app.quit();
            return;
        }
        if (!hasHost(host, pid, tag)) {
            report("fixture-lost-host");
            app.quit();
            return;
        }
        if (deferReady && !video && QFile::exists(qEnvironmentVariable("AURORA_TEST_VIDEO_READY")))
            showVideo();

        const auto input = GetStdHandle(STD_INPUT_HANDLE);
        DWORD queued = 0;
        if (PeekNamedPipe(input, nullptr, 0, nullptr, &queued, nullptr) && queued > 0) {
            char buffer[128];
            DWORD count = 0;
            if (ReadFile(input, buffer, qMin<DWORD>(queued, sizeof buffer), &count, nullptr))
                pending.append(buffer, static_cast<int>(count));
        }
        while (pending.contains('\n')) {
            using namespace Aurora::StreamSession;
            const auto newline = pending.indexOf('\n');
            const auto command = pending.left(newline).trimmed();
            pending.remove(0, newline + 1);
            const char *unlockPrefix = nullptr;
            if (mode == "companion") {
                for (const auto *prefix : {UnlockInputPrefix, UnlockDirectInputPrefix, UnlockWindowsInputPrefix}) {
                    if (command.startsWith(prefix)) {
                        unlockPrefix = prefix;
                        break;
                    }
                }
            }
            if (mode == "companion" && command == UnlockWakeCommand) {
                QFile receipt(qEnvironmentVariable("AURORA_TEST_WAKE_RECEIPT"));
                const bool delivered = receipt.open(QIODevice::WriteOnly | QIODevice::NewOnly);
                receipt.close();
                report(delivered ? UnlockWakeDelivered : UnlockWakeRejected);
            } else if (unlockPrefix) {
                const auto encoded = command.mid(qstrlen(unlockPrefix));
                auto plain = QByteArray::fromBase64(encoded, QByteArray::AbortOnBase64DecodingErrors);
                const bool matches = qgetenv("AURORA_TEST_UNLOCK_PREFIX") == unlockPrefix &&
                    !plain.isEmpty() && QCryptographicHash::hash(plain, QCryptographicHash::Sha256)
                    .toHex() == qgetenv("AURORA_TEST_UNLOCK_DIGEST");
                SecureZeroMemory(plain.data(), plain.size());
                QFile receipt(qEnvironmentVariable("AURORA_TEST_UNLOCK_RECEIPT"));
                const bool delivered = matches && receipt.open(QIODevice::Append) && receipt.write("1") == 1;
                receipt.close();
                report(delivered ? UnlockInputDelivered : UnlockInputRejected);
            } else if (command == "ready" && !video) {
                showVideo();
            } else if (command == "fullscreen") {
                SetEvent(fullscreen);
            } else if (command == "exit74") {
                app.exit(74);
                return;
            } else if (formatPlayback) {
                if (usePairedPlaybackControl && command.startsWith(PairedControlRequest)) {
                    auto args = command.mid(sizeof(PairedControlRequest) - 1).split('\t');
                    const auto id = args.takeFirst();
                    const auto reply = inPlaybackReply(args);
                    const auto line = QByteArray(PairedControlResponse) + id + '\t' +
                        QByteArray::number(reply.exitCode) + '\t' + reply.body.toBase64();
                    report(line.constData());
                } else if (command == QByteArray(VideoCadence) + "120") {
                    recordVideo("cadence", "120");
                } else if (command == QByteArray(DisplayPause).trimmed()) {
                    recordVideo("pause", fps);
                    report(DisplayPaused);
                } else if (command == QByteArray(VideoFormatPrepare) + "2560,1440,144" ||
                           command == QByteArray(VideoFormatPrepare) + "1920,1080,30,420,512" ||
                           command == QByteArray(VideoFormatPrepare) + "1920,1080,30,444") {
                    recordVideo("prepare", fps);
                    report(VideoFormatPrepared);
                } else if (command == QByteArray(DisplayPresent) + "7,49") {
                    recordVideo("present", fps);
                    if (qEnvironmentVariableIsSet("AURORA_TEST_FORMATS"))
                        report((QByteArray(VideoFormatsAvailable) + "512,513").constData());
                    QFile presented(qEnvironmentVariable("AURORA_TEST_VIDEO_READY") + QStringLiteral(".presented"));
                    presented.open(QIODevice::WriteOnly | QIODevice::NewOnly);
                } else if (command == QByteArray(DisplayRelease).trimmed()) {
                    recordVideo("release", fps);
                    const auto releaseMode = qgetenv("AURORA_TEST_DISPLAY_RELEASE");
                    if (releaseMode != "timeout")
                        report(releaseMode == "deny" ? DisplayReleaseDenied : DisplayReleased);
                }
            }
        }

        RECT viewport{};
        if (GetClientRect(host, &viewport)) {
            const QSize size(viewport.right, viewport.bottom);
            if (size != lastSize) {
                SetWindowPos(video ? video : stage, nullptr, 0, 0, size.width(), size.height(),
                             SWP_NOACTIVATE | SWP_NOZORDER);
                std::printf("fixture-size %d %d\n", size.width(), size.height());
                std::fflush(stdout);
                lastSize = size;
            }
        }
    });
    tick.start(15);
    const int status = app.exec();
    if (video)
        DestroyWindow(video);
    DestroyWindow(stage);
    CloseHandle(fullscreen);
    CloseHandle(stop);
    CloseHandle(ready);
    if (recordPlayback)
        recordVideo("exit", fps);
    return status;
#else
    if (qEnvironmentVariableIsSet("AURORA_EMBEDDED_SESSION"))
        return 74;
#ifdef Q_OS_MACOS
    using namespace Aurora::StreamSession;
    if (mode.startsWith("route-switch-")) {
        QFile input;
        if (!input.open(stdin, QIODevice::ReadOnly, QFileDevice::DontCloseHandle))
            return 1;
        QSocketNotifier command(STDIN_FILENO, QSocketNotifier::Read);
        const bool supported = mode != "route-switch-legacy";
        command.setEnabled(supported && qEnvironmentVariableIntValue(SwitchChannel) == 1);
        QObject::connect(&command, &QSocketNotifier::activated, &app, [&] {
            if (input.readLine(sizeof(SwitchRequest)) != SwitchRequest) {
                app.exit(1);
            } else if (mode == "route-switch-deny") {
                report(SwitchDenied);
            } else {
                app.exit(RouteSwitched);
            }
        });
        QTimer::singleShot(0, &app, [&] {
            report(supported ? SwitchReady : PlaybackReady);
            if (mode == "route-switch-unsolicited")
                app.exit(RouteSwitched);
        });
        return app.exec();
    }
#endif
    QTimer::singleShot(40, &app, [] {
        report("aurora-stream-setting/1\tdisplay-mode\tfullscreen");
        report("aurora-stream-setting/1\tresolution\t1920x1080");
        report("aurora-stream-setting/1\tunknown-option\tbogus");
    });
    return app.exec();
#endif
}
