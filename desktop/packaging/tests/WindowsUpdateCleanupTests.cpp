// SPDX-License-Identifier: GPL-3.0-only
// Build with MSVC and Qt Core. No installation or elevation required.
#include "../../app/src/platform/WindowsUpdateCleanup.h"
#include <QTemporaryDir>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir stage(QDir::tempPath() + "/Aurora-update-XXXXXX");
    QTemporaryDir other(QDir::tempPath() + "/Aurora-update-XXXXXXX");
    if (!stage.isValid() || !other.isValid()) return 1;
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
    Aurora::cleanupUpdateStage(stage.path());
    CloseHandle(lock);
    if (!setup.exists() || runner.exists()) return 5;
    QTimer::singleShot(1500, &app, &QCoreApplication::quit);
    app.exec();
    if (QFileInfo::exists(stage.path())) return 6;
    stage.setAutoRemove(false);
    return 0;
}
