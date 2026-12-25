// SPDX-License-Identifier: GPL-3.0-only
#include "desktop/NativeDesktop.h"
#include "platform/NativeInstance.h"
#include "platform/PlatformBackends.h"
#ifdef Q_OS_MACOS
#include "platform/MacUpdater.h"
#endif
#ifdef Q_OS_WIN
#include "platform/WindowsWindowFrame.h"
#include "platform/WindowsUpdateCleanup.h"
#include <qt_windows.h>
#endif
#include "ui/AuroraMore.h"
#include "ui/DesktopBridge.h"
#include "ui/StreamSessionWindow.h"

#include <QApplication>
#include <QDateTime>
#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QIcon>
#include <QKeyEvent>
#include <QLoggingCategory>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkAccessManager>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QStandardPaths>
#include <QTimer>
#include <QWindow>

#include <memory>

#ifdef Q_OS_MACOS
bool installMacTitleBar(QWindow &window);
#endif

#ifdef Q_OS_WIN
void startWindowsUpdates(AuroraMore &, NativeDesktop &);
#endif

namespace {

QMutex gDiagnosticsLogMutex;
QFile *gDiagnosticsLogFile = nullptr;
QtMessageHandler gPreviousMessageHandler = nullptr;

void diagnosticsMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    QtMessageHandler previous;
    {
        QMutexLocker lock(&gDiagnosticsLogMutex);
        previous = gPreviousMessageHandler;
        // Only these categories emit bounded, structured control diagnostics.
        const QLatin1String category(context.category ? context.category : "");
        if (category == QLatin1String("aurora.session.control") || category == QLatin1String("aurora.stream.control") ||
            category == QLatin1String("aurora.session.unlock") || category == QLatin1String("aurora.update.handoff")) {
            const auto line = QStringLiteral("%1 [%2] %3\n")
                .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs), category, message);
            gDiagnosticsLogFile->write(line.toUtf8());
            gDiagnosticsLogFile->flush();
        }
    }
    if (previous)
        previous(type, context, message);
}

void installDiagnosticsLogIfRequested()
{
    const auto path = qEnvironmentVariable("AURORA_DIAGNOSTICS_LOG").trimmed();
    if (path.isEmpty())
        return;
    auto *file = new QFile(path);
    if (!file->open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        delete file;
        return;
    }
    {
        QMutexLocker lock(&gDiagnosticsLogMutex);
        gDiagnosticsLogFile = file;
        gPreviousMessageHandler = qInstallMessageHandler(diagnosticsMessageHandler);
    }
    QLoggingCategory::setFilterRules(QStringLiteral("aurora.session.control.info=true\naurora.stream.control.info=true\n"
                                                    "aurora.session.unlock.info=true\naurora.update.handoff.info=true"));
}

class ToolTipEnvironment final : public QObject
{
    Q_OBJECT

public:
    Q_INVOKABLE QVariantMap colors() const
    {
        return Aurora::Platform::highContrastToolTipColors();
    }

signals:
    void dismissRequested();

protected:
    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape)
            emit dismissRequested();
        return false;
    }
};

#ifdef Q_OS_WIN
bool checkResizeBackground(QWindow &window, const QColor &expected)
{
    const HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    const HBITMAP pixel = CreateBitmap(1, 1, 1, 32, nullptr);
    const HGDIOBJ previous = pixel ? SelectObject(dc, pixel) : nullptr;
    bool matches = false;
    if (previous && previous != HGDI_ERROR) {
        SetPixel(dc, 0, 0, RGB(0, 0, 0));
        const auto erased = SendMessageW(reinterpret_cast<HWND>(window.winId()), WM_ERASEBKGND,
                                         reinterpret_cast<WPARAM>(dc), 0);
        matches = erased == 1 && GetPixel(dc, 0, 0) == RGB(expected.red(), expected.green(), expected.blue());
        SelectObject(dc, previous);
    }
    if (pixel) DeleteObject(pixel);
    DeleteDC(dc);
    return matches;
}
#endif

bool verifyNativeUi(QWindow &window, StreamSessionWindow &sessionWindow, DesktopBridge &bridge)
{
    if (window.isVisible() || !window.property("managedClose").toBool())
        return false;
#ifdef Q_OS_WIN
    Aurora::Session::SessionSupervisor session(QString{});
    Aurora::Session::SessionView view;
    const auto attempt = QUuid::createUuid();
    const auto error = sessionWindow.prepare(attempt, QStringLiteral("Aurora"), session, view);
    const bool ready = error.isEmpty() && view.owner && !view.owner->isVisible() && view.viewport.y() > 0;
    const bool colorsMatch = !window.property("nativeWindowsFrame").toBool() ||
        (ready && checkResizeBackground(window, Aurora::WindowsPalette::surface) &&
         checkResizeBackground(*view.owner, Aurora::WindowsPalette::streamSurface));
    sessionWindow.close(attempt);
    if (!ready || !colorsMatch)
        return false;
#else
    Q_UNUSED(sessionWindow);
#endif
    bridge.sendPreference(QStringLiteral("read-general-settings"), 1, {});
    const auto settings = bridge.state().value(QStringLiteral("generalSettings")).toMap();
    return settings.value(QStringLiteral("acknowledgedRequestId")).toInt() == 1;
}

} // namespace

int main(int argc, char *argv[])
{
#ifdef Q_OS_MACOS
    // Keep Qt SecureTransport TLS private keys out of the user's permanent login keychain.
    qputenv("QT_SSL_USE_TEMPORARY_KEYCHAIN", "1");
#endif
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#endif
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    installDiagnosticsLogIfRequested();
#ifdef Q_OS_WIN
    // Aurora customizes Quick Controls against Fusion, including their focus and hover states.
    QQuickStyle::setStyle(QStringLiteral("Fusion"));
#endif
    app.setApplicationName(QStringLiteral("Aurora"));
    const auto arguments = app.arguments();
    const auto option = arguments.value(1);
    const bool checkNative = option == QLatin1String("--check-native");
    if (arguments.size() > 3 || (arguments.size() > 1 && !checkNative && option != QLatin1String("--native"))) {
        qWarning("Usage: Aurora [--native [<Main.qml>] | --check-native [<Main.qml>]]");
        return 2;
    }
#ifdef Q_OS_WIN
    QIcon icon(QStringLiteral(":/aurora/brand/Aurora.ico"));
    if (icon.availableSizes().isEmpty())
        icon = QIcon(QStringLiteral(":/aurora/brand/Aurora-Windows-32.png"));
    app.setWindowIcon(icon);
#endif

    const auto directory = checkNative ? QString() : Aurora::Preferences::defaultDirectory();
    const auto packagedEntry = DesktopBridge::packagedEntryPoint();
    const auto entry = arguments.value(2, packagedEntry);
    const auto sessionSource = QUrl::fromLocalFile(QFileInfo(entry).dir().absoluteFilePath(
        QStringLiteral("stream/NativeSessionWindow.qml")));
    QNetworkAccessManager network;
    DesktopLog log;
    AuroraMore more(network, &QDesktopServices::openUrl);
    ToolTipEnvironment toolTipEnvironment;
    app.installEventFilter(&toolTipEnvironment);
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("auroraToolTipEnvironment", &toolTipEnvironment);
    StreamSessionWindow sessionWindow(engine, sessionSource);
    const auto version = QStringLiteral(AURORA_DESKTOP_VERSION);
    NativeDesktop desktop(version, directory, sessionWindow, log);
    std::unique_ptr<NativeInstance> instance;
    if (!checkNative) {
        instance = std::make_unique<NativeInstance>(directory);
        const auto result = instance->start();
#ifdef Q_OS_WIN
        if (result != NativeInstance::Result::Primary)
            Aurora::takeUpdateHandoff(result == NativeInstance::Result::Activated ?
                Aurora::UpdateInstance::Activated : Aurora::UpdateInstance::Error);
#endif
        if (result == NativeInstance::Result::Activated)
            return 0;
        if (result == NativeInstance::Result::Error) {
            qWarning("Aurora could not start or activate the desktop instance.");
            return 1;
        }
        QObject::connect(instance.get(), &NativeInstance::activationRequested, &desktop, [&desktop] { desktop.activate(); });
        log.start(directory, version);
        more.setLogExport(log, [](const QString &name) {
            QFileDialog dialog(nullptr, QStringLiteral("导出日志"),
                               QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
                               QStringLiteral("文本文档 (*.txt)"));
            dialog.setAcceptMode(QFileDialog::AcceptSave);
            dialog.setDefaultSuffix(QStringLiteral("txt"));
            dialog.selectFile(name);
            return dialog.exec() == QDialog::Accepted ? dialog.selectedFiles().value(0) : QString{};
        });
    }

    DesktopBridge bridge(desktop);
    more.setApplicationVersion(desktop.state().value(QStringLiteral("applicationVersion")).toString());
    engine.rootContext()->setContextProperty("auroraBridge", &bridge);
    engine.rootContext()->setContextProperty("auroraMore", &more);
#ifdef Q_OS_WIN
    const bool nativeWindowsFrame = QGuiApplication::platformName() == QLatin1String("windows");
#else
    const bool nativeWindowsFrame = false;
#endif
    engine.rootContext()->setContextProperty("auroraNativeWindowsFrame", nativeWindowsFrame);
    engine.load(QUrl::fromLocalFile(entry));
    if (engine.rootObjects().isEmpty())
        return 1;
    const auto window = qobject_cast<QWindow *>(engine.rootObjects().constFirst());
    if (!window)
        return 1;
#ifdef Q_OS_WIN
    if (window->property("nativeWindowsFrame").toBool() && !installWindowsWindowFrame(*window)) {
        qWarning("Aurora could not install the native Windows window frame.");
        if (checkNative)
            return 1;
        window->setProperty("nativeWindowsFrame", false);
    }
#endif
#ifdef Q_OS_MACOS
    const bool cocoaWindow = QGuiApplication::platformName() == QLatin1String("cocoa") &&
        window->metaObject()->indexOfProperty("macTitleBarHeight") >= 0;
    if (cocoaWindow && !installMacTitleBar(*window)) {
        qWarning("Aurora could not install the native macOS title bar.");
        if (checkNative)
            return 1;
    }
#endif

    if (checkNative) {
#ifdef Q_OS_MACOS
        if (!verifyMacUpdateLanguage())
            return 1;
#endif
        if (!verifyNativeUi(*window, sessionWindow, bridge))
            return 1;
        QTimer::singleShot(0, &bridge, [&bridge] { bridge.send(QStringLiteral("window-close")); });
        QTimer::singleShot(2000, &app, [&app] { app.exit(1); });
    } else {
        app.setQuitOnLastWindowClosed(false);
        bridge.installApplicationMenu();
        desktop.start(QFileInfo(packagedEntry).isFile());
        more.watchSessions([&desktop] { return desktop.updateBusy(); });
        more.setReminderContext(QDir(directory).filePath("updates.ini"), [window] {
            return window->isVisible() && window->isActive() && window->visibility() != QWindow::Minimized &&
                   !QApplication::activeModalWidget() && !QApplication::activePopupWidget();
        });
#ifdef Q_OS_WIN
        startWindowsUpdates(more, desktop);
#endif
#ifdef Q_OS_MACOS
        if (QGuiApplication::platformName() == QLatin1String("cocoa")) {
            if (startMacUpdater([&desktop] { return desktop.updateBusy(); },
                                [&more](const QString &version, bool presented) {
                                    more.nativeUpdateAvailable(version, presented);
                                }, &log))
                more.setNativeUpdateCheck(&checkMacUpdates, &checkMacUpdatesInBackground);
            more.startChecks();
        }
#endif
    }
    return app.exec();
}

#include "main.moc"
