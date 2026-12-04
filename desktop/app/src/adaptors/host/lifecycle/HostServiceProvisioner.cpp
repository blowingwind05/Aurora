// SPDX-License-Identifier: GPL-3.0-only
#include "HostServiceProvisioner.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSslCertificate>
#include <QUuid>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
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

bool plainLocalDirectory(const QString &path)
{
    const auto normalized = QDir::cleanPath(QDir::fromNativeSeparators(path));
    auto current = normalized.left(3);
    if (current.size() != 3 || current.at(1) != QLatin1Char(':') || current.at(2) != QLatin1Char('/') ||
        GetDriveTypeW(nativePath(current).c_str()) != DRIVE_FIXED)
        return false;
    for (const auto &part : normalized.mid(3).split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        current = QDir(current).filePath(part);
        const auto attrs = GetFileAttributesW(nativePath(current).c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
            (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
    }
    return true;
}

FileHandle openRegularFile(const QString &path, DWORD access, DWORD limit, DWORD &size)
{
    const auto raw = CreateFileW(nativePath(path).c_str(), access, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        return {};
    FileHandle file(raw);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(raw, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        info.nNumberOfLinks != 1 || info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > limit)
        return {};
    size = info.nFileSizeLow;
    return file;
}

QByteArray readRegularFile(const QString &path, DWORD limit)
{
    DWORD size = 0;
    const auto file = openRegularFile(path, GENERIC_READ, limit, size);
    if (!file)
        return {};
    QByteArray data(int(size), Qt::Uninitialized);
    DWORD read = 0;
    return ReadFile(file.get(), data.data(), size, &read, nullptr) && read == size ? data : QByteArray{};
}

bool validUuid(const QJsonValue &value)
{
    const auto text = value.toString();
    return text.size() == 36 && !QUuid(text).isNull();
}

bool hasCertificate(const QByteArray &data)
{
    return QSslCertificate::fromData(data, QSsl::Pem).size() == 1;
}

bool migratableFlag(const QJsonValue &value)
{
    return value.isUndefined() || value.isNull() || value.isBool() ||
        value.toString().compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0 ||
        value.toString().compare(QStringLiteral("false"), Qt::CaseInsensitive) == 0;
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

bool HostServiceProvisioner::portablePackage() const
{
    const auto path = executable();
    if (path.isEmpty())
        return false;
    const QFileInfo marker(QDir(QFileInfo(path).absolutePath()).filePath(QStringLiteral("portable-host-setup")));
    return marker.isFile() && !marker.isSymLink();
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
    if (mode == Mode::Migrate)
        arguments += L" /AuroraMigratePairs";
    else if (mode == Mode::OfferMigration)
        arguments += L" /AuroraOfferPairMigration";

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

bool HostServiceProvisioner::canOfferMigration(const QString &profileDirectory)
{
    const QDir profile(profileDirectory);
    const auto credentials = profile.filePath(QStringLiteral("credentials"));
    if (profileDirectory.isEmpty() || !plainLocalDirectory(credentials))
        return false;

    const auto state = readRegularFile(profile.filePath(QStringLiteral("sunshine_state.json")), 1024 * 1024);
    const auto root = QJsonDocument::fromJson(state).object().value(QStringLiteral("root")).toObject();
    const auto devices = root.value(QStringLiteral("named_devices")).toArray();
    if (!validUuid(root.value(QStringLiteral("uniqueid"))) || devices.isEmpty() || devices.size() > 128)
        return false;

    const QDir identity(credentials);
    DWORD keySize = 0;
    if (!openRegularFile(identity.filePath(QStringLiteral("cakey.pem")), FILE_READ_ATTRIBUTES, 32 * 1024, keySize) ||
        !hasCertificate(readRegularFile(identity.filePath(QStringLiteral("cacert.pem")), 32 * 1024)))
        return false;

    return std::all_of(devices.cbegin(), devices.cend(), [](const QJsonValue &entry) {
        const auto row = entry.toObject();
        const auto name = row.value(QStringLiteral("name"));
        const auto scope = row.value(QStringLiteral("aurora_tailnet_scope"));
        const auto pem = row.value(QStringLiteral("cert")).toString();
        return validUuid(row.value(QStringLiteral("uuid"))) && name.isString() && name.toString().size() <= 512 &&
            (scope.isUndefined() || scope.isNull() || (scope.isString() && scope.toString().size() <= 256)) &&
            pem.size() <= 16 * 1024 && hasCertificate(pem.toLatin1()) &&
            migratableFlag(row.value(QStringLiteral("enabled"))) && migratableFlag(row.value(QStringLiteral("aurora_unpaired")));
    });
}

} // namespace Aurora::Host
