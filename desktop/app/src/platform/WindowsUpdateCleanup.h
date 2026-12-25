// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QTimer>
#include <qt_windows.h>

namespace Aurora {
inline const QLoggingCategory &updateLog()
{
    static const QLoggingCategory category("aurora.update.handoff");
    return category;
}

enum class UpdateInstance { Primary, Activated, Error };

inline void cleanupUpdateStage(const QString &stage, int retries = 10,
                               UpdateInstance instance = UpdateInstance::Primary)
{
    const QFileInfo folder(stage);
    static const QRegularExpression name(QStringLiteral(R"(^Aurora-update-[a-zA-Z0-9]{6}\z)"));
    if (!folder.isAbsolute() || folder.absolutePath() != QDir::tempPath() ||
        !name.match(folder.fileName()).hasMatch() || folder.isSymLink() ||
        folder.canonicalFilePath() != folder.absoluteFilePath()) {
        qCInfo(updateLog) << "cleanup skipped: invalid or missing stage";
        return;
    }

    // The 0.8.0 runner only attempts package deletion once. Scanners can
    // still hold the installer, and the runner itself may still be exiting.
    bool busy = false;
    for (const auto &file : {QStringLiteral("/AuroraSetup.exe"), QStringLiteral("/Restart.exe")}) {
        const auto path = QDir::toNativeSeparators(stage + file);
        if (!DeleteFileW(reinterpret_cast<LPCWSTR>(path.utf16()))) {
            const auto error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
                qCInfo(updateLog) << "delete failed" << file << "win32" << error << "retries left" << retries;
            if (error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED)
                busy = true;
        }
    }
    if (busy && retries > 0) {
        if (instance == UpdateInstance::Primary) {
            QTimer::singleShot(500, QCoreApplication::instance(), [stage, retries] {
                cleanupUpdateStage(stage, retries - 1);
            });
        } else {
            // This process exits before app.exec(). Never dispatch startup events here.
            Sleep(500);
            cleanupUpdateStage(stage, retries - 1, instance);
        }
    } else {
        const auto path = QDir::toNativeSeparators(stage);
        if (RemoveDirectoryW(reinterpret_cast<LPCWSTR>(path.utf16()))) {
            qCInfo(updateLog) << "cleanup complete";
        } else {
            const auto error = GetLastError();
            qCInfo(updateLog) << "remove stage failed win32" << error;
        }
    }
}

struct UpdateHandoff {
    QByteArray result;
    QByteArray retry;
};

inline UpdateHandoff takeUpdateHandoff(UpdateInstance instance)
{
    const UpdateHandoff handoff{qgetenv("AURORA_UPDATE_RESULT"), qgetenv("AURORA_UPDATE_FULL")};
    const auto stage = QDir::fromNativeSeparators(qEnvironmentVariable("AURORA_UPDATE_STAGE"));
    qunsetenv("AURORA_UPDATE_RESULT");
    qunsetenv("AURORA_UPDATE_FULL");
    qunsetenv("AURORA_UPDATE_STAGE");
    if (!handoff.result.isEmpty()) {
        qCInfo(updateLog) << "restart instance" << (instance == UpdateInstance::Primary ? "primary" :
            instance == UpdateInstance::Activated ? "activated" : "error");
        cleanupUpdateStage(stage, 10, instance);
    }
    return handoff;
}
}
