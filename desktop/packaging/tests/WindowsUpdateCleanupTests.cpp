// SPDX-License-Identifier: GPL-3.0-only
// Build with MSVC and Qt Core. No installation or elevation required.
#include "../../app/src/platform/WindowsUpdateCleanup.h"
#include <QTemporaryDir>
#include <thread>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir stage(QDir::tempPath() + "/Aurora-update-XXXXXX");
    QTemporaryDir other(QDir::tempPath() + "/Aurora-update-XXXXXXX");
    if (!stage.isValid() || !other.isValid()) return 1;
    // Simulate the updater's second launch before any event loop runs.
    QTemporaryDir activated(QDir::tempPath() + "/Aurora-update-XXXXXX");
    if (!activated.isValid()) return 7;
    const auto restart = QDir::toNativeSeparators(activated.filePath("Restart.exe"));
    const auto handle = CreateFileW(reinterpret_cast<LPCWSTR>(restart.utf16()), GENERIC_READ,
                                    FILE_SHARE_READ, nullptr, CREATE_NEW, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return 8;
    qunsetenv("AURORA_UPDATE_RESULT");
    qputenv("AURORA_UPDATE_STAGE", QDir::toNativeSeparators(activated.path()).toLocal8Bit());
    Aurora::takeUpdateHandoff(Aurora::UpdateInstance::Activated);
    if (!QFileInfo::exists(restart)) return 9;
    qputenv("AURORA_UPDATE_STAGE", QDir::toNativeSeparators(activated.path()).toLocal8Bit());
    qputenv("AURORA_UPDATE_RESULT", "0");
    qputenv("AURORA_UPDATE_FULL", "private-test-value");
    std::thread release([handle] {
        Sleep(150);
        CloseHandle(handle);
    });
    Aurora::takeUpdateHandoff(Aurora::UpdateInstance::Activated);
    release.join();
    if (QFileInfo::exists(activated.path())) return 10;
    activated.setAutoRemove(false);
    if (qEnvironmentVariableIsSet("AURORA_UPDATE_STAGE") || qEnvironmentVariableIsSet("AURORA_UPDATE_RESULT") ||
        qEnvironmentVariableIsSet("AURORA_UPDATE_FULL")) return 11;
    QFile setup(stage.filePath("AuroraSetup.exe"));
    QFile runner(stage.filePath("Restart.exe"));
    QFile unrelated(other.filePath("AuroraSetup.exe"));
    for (auto file : {&setup, &runner, &unrelated}) {
        if (!file->open(QIODevice::WriteOnly | QIODevice::NewOnly)) return 2;
        file->close();
    }
    Aurora::cleanupUpdateStage(other.path());
    if (!unrelated.exists()) return 3;

    const auto path = QDir::toNativeSeparators(setup.fileName());
    const auto lock = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
                                  FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (lock == INVALID_HANDLE_VALUE) return 4;
    qputenv("AURORA_UPDATE_STAGE", stage.path().toLocal8Bit());
    qputenv("AURORA_UPDATE_RESULT", "42");
    qputenv("AURORA_UPDATE_FULL", QByteArray(64, 'a'));
    const auto handoff = Aurora::takeUpdateHandoff(Aurora::UpdateInstance::Primary);
    CloseHandle(lock);
    if (handoff.result != "42" || handoff.retry != QByteArray(64, 'a')) return 12;
    if (!setup.exists() || runner.exists()) return 5;
    QTimer::singleShot(1500, &app, &QCoreApplication::quit);
    app.exec();
    if (QFileInfo::exists(stage.path())) return 6;
    stage.setAutoRemove(false);
    return 0;
}
