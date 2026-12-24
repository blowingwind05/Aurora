#include "aurora-stream.h"
#include "commandlineparser.h"
#include "settings/streamingpreferences.h"
#include "../AuroraStreamStartup.h"
#include "../AuroraStreamEntry.h"
#include <QEventLoop>
#include <QSocketNotifier>
#include <cerrno>
#include <unistd.h>
#include "../AuroraStreamSessionProtocol.h"
#include "streaming/aurora-connection-details.h"
#include "startstream.h"
#include "backend/computermanager.h"
#include "aurora-mac-window.h"
#include "streaming/session.h"
#include "qt-session/AuroraMacControlsView.h"

#import <AppKit/AppKit.h>

#include <cstdio>
#include <QDebug>
#include <QGuiApplication>
#include <QQuickStyle>
#include <QThreadPool>
#include <QTimer>

namespace {
constexpr int RetryConnection = 75;

NSString* nativeText(const QString& text)
{
    return [NSString stringWithUTF8String:text.toUtf8().constData()];
}

}

static int runConnectionAttempt(QGuiApplication& app, const QString& host, const QString& appName,
                                StreamingPreferences* preferences, AuroraConnectWindow* window)
{
    @autoreleasepool {
        ComputerManager manager(preferences);
        CliStartStream::Launcher launcher(host, appName, preferences);

        Session* session = nullptr;
        bool cancelled = false;
        bool failed = false;
        QObject::connect(&manager, &ComputerManager::authorizationExpired, &launcher, [&]() {
            if (!cancelled && !failed && !session)
                app.exit(Aurora::StreamSession::AuthorizationExpired);
        });
        bool quittingPreviousApp = false;
        bool connected = false;
        QString sessionError;
        const bool resumeOnly = qEnvironmentVariableIsSet("AURORA_STREAM_RESUME_ONLY");

        auto showProgress = [&](NSString* title) {
            if (cancelled || failed || connected) return;
            [window showTitle:title detail:@"" progress:YES failure:NO offerQuit:NO];
        };
        auto showFailure = [&](const QString& detail) {
            if (cancelled || failed) return;
            failed = true;
            qWarning().noquote() << detail;
            if (resumeOnly && !connected) {
                app.exit(1);
                return;
            }
            const auto title = connected ? QStringLiteral("串流已结束") : QStringLiteral("连接失败");
            [window showTitle:nativeText(title)
                       detail:nativeText(detail) progress:NO failure:YES offerQuit:NO];
        };
        window->dismiss = [&]() {
            [window hideConnection];
            if (failed || session == nullptr) {
                cancelled = !failed;
                app.exit(failed ? 1 : 0);
                return;
            }
            cancelled = true;
            session->cancelAuroraConnection();
        };
        window->retry = [&]() {
            if (failed && session == nullptr) app.exit(RetryConnection);
        };
        window->confirmQuit = [&]() {
            quittingPreviousApp = true;
            showProgress(@"正在启动远程桌面…");
            launcher.quitRunningApp();
        };

        QObject::connect(&launcher, &CliStartStream::Launcher::failed, &launcher, showFailure);
        QObject::connect(&launcher, &CliStartStream::Launcher::appQuitRequired, &launcher,
                         [&](const QString& runningApp) {
            if (quittingPreviousApp || cancelled || failed) return;
            if (resumeOnly) {
                showFailure(QStringLiteral("原来的应用已停止运行。"));
                return;
            }
            const auto message = QStringLiteral("要退出 %1 并启动 %2 吗？未保存的进度可能丢失。")
                                     .arg(runningApp, appName);
            [window showTitle:nativeText(QStringLiteral("已有应用正在运行"))
                       detail:nativeText(message) progress:NO failure:NO offerQuit:YES];
        });
        QObject::connect(&launcher, &CliStartStream::Launcher::sessionCreated, &launcher,
                         [&](const QString&, Session* created) {
            created->setParent(&launcher);
            if (cancelled || failed) return;
            session = created;

            QObject::connect(session, &Session::connectionStarted, &launcher, [&]() {
                showProgress(@"正在接收画面…");
            });
            QObject::connect(session, &Session::stageFailed, &launcher,
                             [&](const QString& stage, int code, const QString& ports) {
                sessionError = QStringLiteral("启动 %1 失败（错误 %2）。").arg(stage).arg(code);
                if (!ports.isEmpty()) {
                    sessionError += QStringLiteral("\n\n") +
                        QStringLiteral("请检查以下端口的防火墙和转发设置：%1").arg(ports);
                }
            });
            QObject::connect(session, &Session::displayLaunchError, &launcher, [&](const QString& text) {
                sessionError = text;
            });
            QObject::connect(session, &Session::auroraVideoReady, &launcher, [&]() {
                connected = true;
                [window showPlayback];
                using namespace Aurora::StreamSession;
                std::puts(qEnvironmentVariableIntValue(SwitchChannel) == 1 ? SwitchReady : PlaybackReady);
                std::fflush(stdout);
            });
            QObject::connect(session, &Session::sessionFinished, &launcher, [&](int portTestResult) {
                if (!sessionError.isEmpty() && portTestResult > 0) {
                    sessionError += QStringLiteral("\n\n") +
                        QStringLiteral("当前网络可能阻止了串流连接。");
                }
            });
            QObject::connect(session, &Session::readyForDeletion, &launcher, [&]() {
                cancelled = cancelled || session->auroraConnectionCancelled();
                const bool transportLost = session->transportLost();
                const bool routeSwitched = session->routeSwitched();
                session->deleteLater();
                session = nullptr;
                if (cancelled) {
                    app.exit(0);
                } else if (routeSwitched) {
                    app.exit(Aurora::StreamSession::RouteSwitched);
                } else if (transportLost) {
                    app.exit(Aurora::StreamSession::TransportLost);
                } else if (!sessionError.isEmpty() || !connected) {
                    showFailure(sessionError.isEmpty() ? QStringLiteral("Aurora 未能启动串流。") : sessionError);
                } else {
                    app.exit(0);
                }
            }, Qt::QueuedConnection);

            QTimer::singleShot(0, &launcher, [&]() {
                if (cancelled) {
                    app.exit(0);
                    return;
                }
                session->execAurora(window->playbackWindow);
            });
        });

        QTimer::singleShot(0, &launcher, [&]() {
            showProgress(@"正在启动远程桌面…");
            [NSApp activateIgnoringOtherApps:YES];
            launcher.execute(&manager);
        });
        const int result = app.exec();

        // Keep the paired host and Session alive until deferred stream cleanup has finished.
        QThreadPool::globalInstance()->waitForDone();
        window->dismiss = {};
        window->confirmQuit = {};
        window->retry = {};
        return result;
    }
}

// The player owns the same NSWindow before and after route authorization.
// Stop reading here before SDL takes over stdin for session controls.
static int awaitLaunch(AuroraConnectWindow* window, QStringList& arguments)
{
    QEventLoop loop;
    QSocketNotifier input(STDIN_FILENO, QSocketNotifier::Read);
    QByteArray pending;
    window->dismiss = [&]() {
        input.setEnabled(false);
        loop.exit(0);
    };
    QObject::connect(&input, &QSocketNotifier::activated, &loop, [&]() {
        if (!input.isEnabled()) return;
        char bytes[4096];
        const auto count = ::read(STDIN_FILENO, bytes, sizeof bytes);
        if (count < 0 && (errno == EINTR || errno == EAGAIN)) return;
        if (count <= 0) return loop.exit(count == 0 ? 0 : 2);
        pending.append(bytes, int(count));
        int end;
        while ((end = pending.indexOf('\n')) >= 0) {
            const auto record = QJsonDocument::fromJson(pending.left(end)).object();
            pending.remove(0, end + 1);
            if (record.value("progress").isString()) {
                [window showTitle:nativeText(record.value("progress").toString())
                            detail:@"" progress:YES failure:NO offerQuit:NO];
                continue;
            }
            input.setEnabled(false);
            if (!Aurora::Stream::applyStartupLaunch(record, arguments)) return loop.exit(2);
            const int relay = auroraGameStreamRelayBase();
            if (relay < 0 || (relay && qEnvironmentVariableIsEmpty("AURORA_GAMESTREAM_HOST_UUID")))
                return loop.exit(2);
            std::puts(Aurora::StreamSession::LaunchAccepted);
            std::fflush(stdout);
            return loop.exit(1);
        }
        if (pending.size() > 256 * 1024) loop.exit(2);
    });
    [window showTitle:@"正在选择线路…" detail:@"" progress:YES failure:NO offerQuit:NO];
    [NSApp activateIgnoringOtherApps:YES];
    const int result = loop.exec();
    window->dismiss = {};
    return result;
}

int runAuroraMacStream(QGuiApplication& app, QStringList arguments,
                       StreamingPreferences* preferences)
{
    @autoreleasepool {
        app.setApplicationDisplayName(QStringLiteral("Aurora"));
        QQuickStyle::setStyle(QStringLiteral("Fusion"));
        if (qEnvironmentVariableIsSet("AURORA_CONNECTION_DETAILS"))
            AuroraConnectionMonitor::instance().enableParentReporting();
        const auto preferred = qEnvironmentVariable("AURORA_STREAM_DEVICE_NAME").simplified();
        auto* window = [[AuroraConnectWindow alloc] initWithDeviceName:
            preferred.isEmpty() ? @"远程设备" : nativeText(preferred)];
        if (!window) return 1;

        int result = 1;
        if (arguments.size() == 3 && arguments.at(2) == QLatin1String(Aurora::Stream::AwaitLaunch))
            result = awaitLaunch(window, arguments);
        if (result == 1) {
            StreamCommandLineParser parser;
            parser.parse(arguments, preferences);
            preferences->connectionWarnings = false;
            preferences->audioConfig = StreamingPreferences::AC_STEREO;
            do {
                result = runConnectionAttempt(app, parser.getHost(), parser.getAppName(), preferences, window);
            } while (result == RetryConnection);
        }

        [window finish];
        [window release];
        return result;
    }
}
