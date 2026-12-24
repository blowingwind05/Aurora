// SPDX-License-Identifier: GPL-3.0-only
#include "HostServiceProvisioner.h"

#include <QDir>
#include <QFileInfo>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <memory>
#include <string>
#include <utility>

namespace Aurora::Host {
namespace {

struct CloseHandleDeleter {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using FileHandle = std::unique_ptr<void, CloseHandleDeleter>;

std::wstring nativePath(const QString &path)
{
    return QDir::toNativeSeparators(path).toStdWString();
}

} // namespace

HostServiceProvisioner::HostServiceProvisioner(QString applicationDirectory)
    : applicationDirectory_(std::move(applicationDirectory))
{
    process_.setHandle(nullptr);
    connect(&process_, &QWinEventNotifier::activated, this, [this] {
        FileHandle handle(process_.handle());
        process_.setEnabled(false);
        process_.setHandle(nullptr);
        DWORD code = 0;
        if (!GetExitCodeProcess(handle.get(), &code)) {
            emit finished(false, false, tr("无法确认锁屏服务安装程序的结果。"));
            return;
        }
        const bool cancelled = code == 2 || code == 5 || code == ERROR_CANCELLED;
        emit finished(code == 0, cancelled, code == 0 ? QString{} :
            cancelled ? tr("已取消锁屏服务操作。") : tr("锁屏服务操作未完成（安装程序退出码 %1）。").arg(code));
    });
}

HostServiceProvisioner::~HostServiceProvisioner()
{
    FileHandle handle(process_.handle());
    process_.setEnabled(false);
    process_.setHandle(nullptr);
}

QString HostServiceProvisioner::executable() const
{
    const auto root = QFileInfo(applicationDirectory_).canonicalFilePath();
    if (root.isEmpty())
        return {};
    const auto path = QDir(root).filePath(QStringLiteral("Components/Host/AuroraHostServiceProvisioner.exe"));
    const QFileInfo file(path);
    return file.isFile() && !file.isSymLink() && file.canonicalFilePath().compare(path, Qt::CaseInsensitive) == 0
        ? path : QString{};
}

bool HostServiceProvisioner::available() const
{
    return !executable().isEmpty();
}

bool HostServiceProvisioner::start(Mode mode, bool &cancelled, QString &error)
{
    cancelled = false;
    const auto path = executable();
    if (path.isEmpty() || process_.handle()) {
        error = tr("当前无法启动包内的 Aurora 锁屏服务安装程序。");
        return false;
    }

    const auto image = nativePath(path);
    const auto workingDirectory = nativePath(QFileInfo(path).absolutePath());
    std::wstring arguments = L"/VERYSILENT /SUPPRESSMSGBOXES /NORESTART ";
    arguments += mode == Mode::Remove ? L"/AuroraHostRemove" : L"/AuroraHostEnable";

    // Request a local decision only. The installer requires an explicit Yes.
    if (mode == Mode::Install && QFileInfo::exists(QFileInfo(path).absoluteDir().filePath(QStringLiteral("portable-host-setup"))))
        arguments += L" /AuroraPromptServiceSas";

    SHELLEXECUTEINFOW launch{};
    launch.cbSize = sizeof(launch);
    launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    // The Inno stub must start as the original user so it can prove that identity after its own UAC prompt.
    launch.lpVerb = L"open";
    launch.lpFile = image.c_str();
    launch.lpParameters = arguments.c_str();
    launch.lpDirectory = workingDirectory.c_str();
    launch.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&launch) || !launch.hProcess) {
        const auto code = GetLastError();
        cancelled = code == ERROR_CANCELLED;
        error = cancelled ? tr("已取消锁屏服务操作。")
            : tr("无法启动锁屏服务安装程序（Windows 错误 %1）。").arg(code);
        return false;
    }

    process_.setHandle(launch.hProcess);
    process_.setEnabled(true);
    return true;
}

} // namespace Aurora::Host
