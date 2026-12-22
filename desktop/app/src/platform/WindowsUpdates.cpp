// SPDX-License-Identifier: GPL-3.0-only
#include "ui/AuroraMore.h"
#include "desktop/NativeDesktop.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <qt_windows.h>

namespace {
bool launchHandoff(const QString &setup, const QByteArray &digest, const QByteArray &fallback)
{
    const auto module = GetModuleHandleW(nullptr);
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(201), MAKEINTRESOURCEW(10));
    const auto bytes = resource ? SizeofResource(module, resource) : 0;
    const auto data = bytes ? LockResource(LoadResource(module, resource)) : nullptr;
    if (!data) return false;
    const auto folder = QFileInfo(setup).absolutePath();
    QFile helper(folder + "/Restart.exe");
    if (!helper.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        helper.write(static_cast<const char *>(data), bytes) != bytes || !helper.flush())
        return false;
    helper.close();
    return QProcess::startDetached(helper.fileName(),
        {QString::number(QCoreApplication::applicationPid()),
         QDir::toNativeSeparators(QCoreApplication::applicationDirPath()),
         QString::fromLatin1(digest), fallback.isEmpty() ? QStringLiteral("-") : QString::fromLatin1(fallback)}, folder);
}
}

void startWindowsUpdates(AuroraMore &more, NativeDesktop &desktop)
{
    const auto result = qgetenv("AURORA_UPDATE_RESULT");
    const auto retry = qgetenv("AURORA_UPDATE_FULL");
    const auto stage = QDir::fromNativeSeparators(qEnvironmentVariable("AURORA_UPDATE_STAGE"));
    qunsetenv("AURORA_UPDATE_RESULT");
    qunsetenv("AURORA_UPDATE_FULL");
    qunsetenv("AURORA_UPDATE_STAGE");
    const QFileInfo folder(stage);
    if (!result.isEmpty() && folder.absolutePath() == QDir::tempPath() &&
        QRegularExpression("^Aurora-update-[a-zA-Z0-9]{6}$").match(folder.fileName()).hasMatch() &&
        !folder.isSymLink() && folder.canonicalFilePath() == folder.absoluteFilePath()) {
        QFile::remove(stage + "/Restart.exe");
        QDir().rmdir(stage);
    }
    const auto root = QCoreApplication::applicationDirPath();
    QSettings pending(QSettings::IniFormat, QSettings::UserScope, "Aurora", "update");
    const auto previous = pending.value("full").toByteArray();
    pending.remove("full");
    if (QDir(root + "/Installer").entryList({"unins*.exe"}, QDir::Files).size() > 0 &&
        !QFileInfo::exists(root + "/Components/Host/portable-host-setup")) {
        more.setInstaller([&desktop](const QString &setup, const QByteArray &hash, const QByteArray &fallback) {
            if (desktop.updateBusy() || !launchHandoff(setup, hash, fallback)) return false;
            QSettings state(QSettings::IniFormat, QSettings::UserScope, "Aurora", "update");
            if (!fallback.isEmpty()) state.setValue("full", fallback);
            state.sync();
            desktop.requestExit();
            return true;
        });
    }
    const bool retrying = result == "42" && retry.size() == 64 && retry == previous;
    more.startChecks(retrying ? retry : QByteArray{});
    if (!result.isEmpty() && !retrying) {
        QTimer::singleShot(500, &more, [&more, result] {
            emit more.notice(result == "0" ? QStringLiteral("Aurora 已更新") :
                result == "1223" ? QStringLiteral("已取消更新") :
                result == "3010" ? QStringLiteral("请重启 Windows 以完成更新") :
                QStringLiteral("更新未完成，请重试（%1）。").arg(QString::fromLatin1(result.left(10))));
        });
    }
}
