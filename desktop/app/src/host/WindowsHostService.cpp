// SPDX-License-Identifier: GPL-3.0-only
#include "InstalledHostService.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "../../../runtime/host/AuroraHostServicePath.h"
#include <shlobj.h>

#include <type_traits>

namespace Aurora::Host {
namespace {

constexpr wchar_t serviceName[] = L"AuroraHostService";
constexpr wchar_t companionReadyEventName[] = L"Global\\AuroraHostService.CompanionReady.v1";
constexpr wchar_t readyEventName[] = L"Global\\AuroraHostService.Ready.v1";

struct CloseService {
    void operator()(SC_HANDLE handle) const { CloseServiceHandle(handle); }
};
using ServiceHandle = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, CloseService>;

struct CloseEvent {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using EventHandle = std::unique_ptr<void, CloseEvent>;

using Phase = InstalledHostService::Phase;
using Status = InstalledHostService::Status;

QString knownFolder(REFKNOWNFOLDERID folder)
{
    wchar_t *path = nullptr;
    if (FAILED(SHGetKnownFolderPath(folder, 0, nullptr, &path)))
        return {};
    const auto result = QString::fromWCharArray(path);
    CoTaskMemFree(path);
    return result;
}

struct ExecutableDigest
{
    QByteArray read(const QString &path)
    {
        const QFileInfo info(path);
        if (!info.isFile()) {
            digest.clear();
            return {};
        }
        const auto modified = info.lastModified();
        const auto created = info.birthTime();
        if (!digest.isEmpty() && size == info.size() && lastModified == modified && birthTime == created)
            return digest;

        size = info.size();
        lastModified = modified;
        birthTime = created;
        QFile file(path);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        digest = file.open(QIODevice::ReadOnly) && hash.addData(&file) ? hash.result() : QByteArray{};
        return digest;
    }

    qint64 size = -1;
    QDateTime lastModified;
    QDateTime birthTime;
    QByteArray digest;
};

QString serviceError(const QString &operation, DWORD code)
{
    if (code == ERROR_ACCESS_DENIED)
        return QStringLiteral("当前 Windows 用户无权%1 Aurora 锁屏服务。").arg(operation);
    return QStringLiteral("无法%1 Aurora 锁屏服务（Windows 错误 %2）。").arg(operation).arg(code);
}

Status queryStatus(SC_HANDLE service)
{
    SERVICE_STATUS_PROCESS status{};
    DWORD bytes = 0;
    if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE *>(&status),
                              sizeof(status), &bytes))
        return {Phase::Unavailable, 0, false, serviceError(QStringLiteral("查询"), GetLastError())};
    if (!(status.dwServiceType & SERVICE_WIN32_OWN_PROCESS))
        return {Phase::Unavailable, 0, false, QStringLiteral("Aurora 锁屏服务的进程类型无效。")};
    switch (status.dwCurrentState) {
    case SERVICE_STOPPED:
        return {Phase::Stopped, 0, false, status.dwWin32ExitCode == ERROR_SUCCESS ? QString{} :
            serviceError(QStringLiteral("运行"), status.dwWin32ExitCode)};
    case SERVICE_START_PENDING: return {Phase::Starting};
    case SERVICE_RUNNING: return {Phase::Running, status.dwProcessId};
    case SERVICE_STOP_PENDING: return {Phase::Stopping};
    default: return {Phase::Paused};
    }
}

bool controlService(bool start, QString &error)
{
    const auto operation = start ? QStringLiteral("启动") : QStringLiteral("停止");
    const ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!manager) {
        error = serviceError(operation, GetLastError());
        return false;
    }
    const ServiceHandle service(OpenServiceW(manager.get(), serviceName, start ? SERVICE_START : SERVICE_STOP));
    if (!service) {
        error = serviceError(operation, GetLastError());
        return false;
    }

    SERVICE_STATUS ignored{};
    if (start ? StartServiceW(service.get(), 0, nullptr)
              : ControlService(service.get(), SERVICE_CONTROL_STOP, &ignored))
        return true;
    const auto code = GetLastError();
    if (code == (start ? ERROR_SERVICE_ALREADY_RUNNING : ERROR_SERVICE_NOT_ACTIVE))
        return true;
    error = serviceError(operation, code);
    return false;
}

class WindowsHostService final : public InstalledHostService
{
public:
    WindowsHostService()
        : bundledHost_(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("Components/Host/AuroraHost.exe")))
    {
    }

    Status status() override
    {
        const ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
        if (!manager)
            return {Phase::Unavailable, 0, false, serviceError(QStringLiteral("查询"), GetLastError())};
        const ServiceHandle service(OpenServiceW(manager.get(), serviceName, SERVICE_QUERY_STATUS));
        if (!service) {
            const auto code = GetLastError();
            return code == ERROR_SERVICE_DOES_NOT_EXIST ? Status{} :
                Status{Phase::Unavailable, 0, false, serviceError(QStringLiteral("查询"), code)};
        }
        auto observed = queryStatus(service.get());
        if (observed.phase == Phase::Stopped || observed.phase == Phase::Running)
            observed.payload = comparePayload();
        if (observed.phase != Phase::Running || !observed.processId)
            return observed;

        // Do not keep the old event object alive across stops or worker replacements.
        const EventHandle companion(OpenEventW(SYNCHRONIZE, FALSE, companionReadyEventName));
        if (!companion) {
            if (GetLastError() == ERROR_FILE_NOT_FOUND)
                observed.companion = Companion::Missing;
        } else {
            observed.companion = Companion::Starting;
        }
        const EventHandle event(OpenEventW(SYNCHRONIZE, FALSE, readyEventName));
        if (!event) {
            const auto code = GetLastError();
            if (code != ERROR_FILE_NOT_FOUND)
                observed.error = serviceError(QStringLiteral("读取就绪状态"), code);
            return observed;
        }

        const auto signal = WaitForSingleObject(event.get(), 0);
        if (signal == WAIT_FAILED)
            observed.error = serviceError(QStringLiteral("读取就绪状态"), GetLastError());
        if (signal != WAIT_OBJECT_0)
            return observed;

        // SCM must still report the same live process after sampling the event.
        auto confirmed = queryStatus(service.get());
        if (confirmed.phase == Phase::Running && confirmed.processId == observed.processId)
            confirmed.payload = observed.payload;
        confirmed.ready = confirmed.phase == Phase::Running && confirmed.processId == observed.processId &&
            WaitForSingleObject(event.get(), 0) == WAIT_OBJECT_0;
        if (confirmed.ready) {
            confirmed.companion = observed.companion;
            if (companion) {
                const auto companionSignal = WaitForSingleObject(companion.get(), 0);
                if (companionSignal == WAIT_OBJECT_0)
                    confirmed.companion = Companion::Ready;
                else if (companionSignal != WAIT_TIMEOUT)
                    confirmed.companion = Companion::Unknown;
            }
        }
        return confirmed;
    }

    bool start(QString &error) override { return controlService(true, error); }
    bool stop(QString &error) override { return controlService(false, error); }

    QString controlDirectory() const override
    {
        const auto location = QString::fromStdWString(Aurora::HostService::registeredDirectory());
        if (location.isEmpty()) return {};
        const auto bin = QDir::fromNativeSeparators(location);
        QString directory;
        if (bin.endsWith(QStringLiteral("/Service/Bin"), Qt::CaseInsensitive)) {
            directory = QDir::cleanPath(bin + QStringLiteral("/../Control"));
        } else {
            // Existing releases used separate Program Files and ProgramData directories.
            const auto data = knownFolder(FOLDERID_ProgramData);
            const auto programs = knownFolder(FOLDERID_ProgramFiles);
            if (data.isEmpty() || programs.isEmpty() || bin.compare(
                    QDir(QDir::fromNativeSeparators(programs)).filePath(QStringLiteral("Aurora Host Service")), Qt::CaseInsensitive) != 0)
                return {};
            directory = QDir(data).filePath(QStringLiteral("Aurora Host Control"));
        }
        const QFileInfo info(directory);
        return info.isDir() && !info.isSymLink() ? directory : QString{};
    }

private:
    Payload comparePayload()
    {
        const auto location = QString::fromStdWString(Aurora::HostService::registeredDirectory());
        if (location.isEmpty())
            return Payload::Unknown;
        const auto bundled = bundledDigest_.read(bundledHost_);
        if (bundled.isEmpty())
            return Payload::Unknown;
        const auto installed = installedDigest_.read(
            QDir(location).filePath(QStringLiteral("AuroraHost.exe")));
        if (installed.isEmpty())
            return Payload::Unknown;
        return bundled == installed ? Payload::Current : Payload::Different;
    }

    QString bundledHost_;
    ExecutableDigest installedDigest_;
    ExecutableDigest bundledDigest_;
};

} // namespace

std::unique_ptr<InstalledHostService> makeWindowsHostService()
{
    return std::make_unique<WindowsHostService>();
}

} // namespace Aurora::Host
