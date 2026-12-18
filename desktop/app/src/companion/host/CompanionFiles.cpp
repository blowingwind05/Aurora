// SPDX-License-Identifier: GPL-3.0-only
#include "CompanionRpc.h"
#include "HostCompanionServer.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>
#include <QScopeGuard>
#include <cmath>
#include <vector>
#ifdef Q_OS_WIN
#include <windows.h>
#include <winternl.h>
#include <io.h>
#include <fcntl.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Aurora::Host {
namespace {
bool validName(const QString &name)
{
    static const QRegularExpression reserved(
        QStringLiteral("^(?:CON|PRN|AUX|NUL|CONIN\\$|CONOUT\\$|(?:COM|LPT)[0-9¹²³])(?: *\\.|$)"),
        QRegularExpression::CaseInsensitiveOption);
    if (name.isEmpty() || name.size() > 255 || QString::fromUtf8(name.toUtf8()) != name || name.endsWith('.') || name.endsWith(' ') || reserved.match(name).hasMatch())
        return false;
    for (auto ch : name)
        if (ch.unicode() < 32 || QStringLiteral(":*?\"<>|/\\").contains(ch))
            return false;
    return true;
}

qint64 integer(const QJsonValue &v, int fallback)
{
    if (v.isUndefined()) return fallback;
    const double n = v.toDouble(-1);
    return n >= 0 && n <= 9007199254740991.0 && std::floor(n) == n ? static_cast<qint64>(n) : -1;
}

#ifdef Q_OS_WIN
// Resolve just one component against the validated directory handle. Even a
// concurrent rename of an ancestor cannot redirect OPEN_IF to another tree.
HANDLE openChild(HANDLE parent, const QString &name, bool directory, bool create)
{
    if (name.size() > 255) return INVALID_HANDLE_VALUE;
    UNICODE_STRING component{};
    component.Buffer = const_cast<PWSTR>(reinterpret_cast<LPCWSTR>(name.utf16()));
    component.Length = component.MaximumLength = static_cast<USHORT>(name.size() * sizeof(wchar_t));
    OBJECT_ATTRIBUTES attributes{};
    InitializeObjectAttributes(&attributes, &component, OBJ_CASE_INSENSITIVE, parent, nullptr);
    IO_STATUS_BLOCK status{};
    HANDLE handle{};
    const auto access = GENERIC_READ | SYNCHRONIZE | (!directory && create ? GENERIC_WRITE : 0);
    const auto flags = FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT |
        (directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE);
    if (NtCreateFile(&handle, access, &attributes, &status, nullptr, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                     create ? FILE_OPEN_IF : FILE_OPEN, flags, nullptr, 0) < 0)
        return INVALID_HANDLE_VALUE;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        (!directory && (GetFileType(handle) != FILE_TYPE_DISK || info.nNumberOfLinks != 1))) {
        CloseHandle(handle);
        return INVALID_HANDLE_VALUE;
    }
    return handle;
}

QString finalPath(HANDLE handle)
{
    const auto size = GetFinalPathNameByHandleW(handle, nullptr, 0, FILE_NAME_NORMALIZED);
    if (!size || size > 32768) return {};
    std::vector<wchar_t> buffer(size);
    const auto count = GetFinalPathNameByHandleW(handle, buffer.data(), size, FILE_NAME_NORMALIZED);
    return count && count < size ? QString::fromWCharArray(buffer.data(), int(count)) : QString{};
}
#endif

// Keep the traversed directory open through the file operation. Windows locks
// the directory chain against rename/reparse. Unix resolves every child via fd.
class Directory {
public:
    ~Directory() {
#ifdef Q_OS_WIN
        for (HANDLE h : parents_) CloseHandle(h);
#else
        if (fd_ >= 0) ::close(fd_);
#endif
    }

    bool open(const QString &root, const QStringList &parts) {
        const QFileInfo info(root);
        const QString parent = info.absolutePath();
        if (!QDir().mkpath(parent)) return false;
#ifdef Q_OS_WIN
        auto base = CreateFileW(reinterpret_cast<LPCWSTR>(parent.utf16()), FILE_TRAVERSE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (base == INVALID_HANDLE_VALUE) return false;
        const auto rootHandle = openChild(base, info.fileName(), true, true);
        CloseHandle(base);
        if (rootHandle == INVALID_HANDLE_VALUE) return false;
        parents_.push_back(rootHandle);
        for (const auto &part : parts) {
            const auto child = openChild(parents_.back(), part, true, false);
            if (child == INVALID_HANDLE_VALUE) return false;
            parents_.push_back(child);
        }
#else
        QDir(parent).mkdir(info.fileName());
        fd_ = ::open(QFile::encodeName(root), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        for (const auto &part : parts) {
            if (fd_ < 0) return false;
            int child = openat(fd_, QFile::encodeName(part), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            ::close(fd_);
            fd_ = child;
        }
        if (fd_ < 0) return false;
#endif
        return true;
    }

    bool file(QFile &result, const QString &name, bool writing) const {
#ifdef Q_OS_WIN
        const auto handle = openChild(parents_.back(), name, false, writing);
        if (handle == INVALID_HANDLE_VALUE) return false;
        const auto root = finalPath(parents_.front());
        const auto path = finalPath(handle);
        if (root.isEmpty() || !path.startsWith(root + QLatin1Char('\\'))) {
            CloseHandle(handle);
            return false;
        }
        int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_BINARY | (writing ? _O_RDWR : _O_RDONLY));
        if (fd < 0) { CloseHandle(handle); return false; }
#else
        int fd = openat(fd_, QFile::encodeName(name), (writing ? O_RDWR | O_CREAT : O_RDONLY) |
                        O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
        if (fd < 0) return false;
        struct stat info{};
        if (fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_nlink != 1) { ::close(fd); return false; }
#endif
        if (result.open(fd, writing ? QIODevice::ReadWrite : QIODevice::ReadOnly, QFileDevice::AutoCloseHandle))
            return true;
#ifdef Q_OS_WIN
        _close(fd);
#else
        ::close(fd);
#endif
        return false;
    }

    QJsonObject list(const QString &relative) const {
        QJsonArray entries;
        auto append = [&](QString name, bool directory, qint64 size, qint64 modified) {
            entries.append(QJsonObject{{"name", name}, {"path", relative.isEmpty() ? name : relative + '/' + name},
                                       {"isDir", directory}, {"size", size}, {"modTime", modified}});
        };
#ifdef Q_OS_WIN
        alignas(FILE_ID_BOTH_DIR_INFO) char buffer[16384];
        while (GetFileInformationByHandleEx(parents_.back(), FileIdBothDirectoryInfo, buffer, sizeof(buffer))) {
            auto *item = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO *>(buffer);
            for (;;) {
                const auto name = QString::fromWCharArray(item->FileName, item->FileNameLength / sizeof(wchar_t));
                if (!(item->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && validName(name)) {
                    constexpr qint64 unixEpoch = 11644473600;
                    append(name, item->FileAttributes & FILE_ATTRIBUTE_DIRECTORY, item->EndOfFile.QuadPart,
                           item->LastWriteTime.QuadPart / 10000000 - unixEpoch);
                    if (entries.size() > 4096) return rpcError(-32000, "directory exceeds entry limit");
                }
                if (!item->NextEntryOffset) break;
                item = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO *>(
                    reinterpret_cast<const char *>(item) + item->NextEntryOffset);
            }
        }
        if (GetLastError() != ERROR_NO_MORE_FILES) return rpcError(-32000, "cannot list directory");
#else
        const int copy = dup(fd_);
        if (copy < 0) return rpcError(-32000, "cannot list directory");
        DIR *dir = fdopendir(copy);
        if (!dir) {
            ::close(copy);
            return rpcError(-32000, "cannot list directory");
        }
        const auto closeDir = qScopeGuard([&]{ closedir(dir); });
        while (auto *entry = readdir(dir)) {
            const auto name = QFile::decodeName(entry->d_name);
            if (!validName(name)) continue;
            struct stat st{};
            if (fstatat(fd_, entry->d_name, &st, AT_SYMLINK_NOFOLLOW) ||
                !(S_ISREG(st.st_mode) || S_ISDIR(st.st_mode))) continue;
            append(name, S_ISDIR(st.st_mode), st.st_size, st.st_mtime);
            if (entries.size() > 4096) return rpcError(-32000, "directory exceeds entry limit");
        }
#endif
        return rpcResult({{"entries", entries}});
    }

private:
#ifdef Q_OS_WIN
    std::vector<HANDLE> parents_;
#else
    int fd_ = -1;
#endif
};
}

QJsonObject companionFiles(const QString &root, const QString &method, const QJsonObject &params)
{
    const bool listing = method == "fs.list";
    const bool writing = method == "fs.upload";
    if (params.contains("path") && !params["path"].isString())
        return rpcError(-32602, "invalid path");
    QString path = params["path"].toString();
    if (path.size() > 4096) return rpcError(-32602, "path too long");
    path.replace('\\', '/');
    QStringList parts;
    if (!listing || (!path.isEmpty() && path != ".")) {
        parts = path.split('/');
        for (const auto &part : parts)
            if (!validName(part)) return rpcError(-32602, "invalid path");
    }
    QString name;
    if (!listing) name = parts.takeLast();
    Directory dir;
    if (!dir.open(root, parts)) return rpcError(-32602, "unavailable share directory");
    if (listing) return dir.list(parts.join('/'));

    const auto offset = integer(params.value("offset"), 0);
    const auto limit = integer(params.value("maxBytes"), 65536);
    if (offset < 0 || limit < 1 || limit > CompanionChunkLimit)
        return rpcError(-32602, "invalid offset or chunk size");
    QByteArray chunk;
    const bool truncate = params["truncate"].toBool();
    if (writing) {
        const auto value = params["dataBase64"];
        if (!value.isString() || value.toString().size() > 4 * ((CompanionChunkLimit + 2) / 3) ||
            (params.contains("truncate") && !params["truncate"].isBool()) || (truncate && offset != 0))
            return rpcError(-32602, "invalid upload parameters");
        const auto encoded = value.toString().toLatin1();
        chunk = QByteArray::fromBase64(encoded);
        if (chunk.size() > CompanionChunkLimit || chunk.toBase64() != encoded)
            return rpcError(-32602, "invalid base64 chunk");
    }
    QFile file;
    if (!dir.file(file, name, writing)) return rpcError(-32602, "unavailable share file");
    if (offset > file.size() || !file.seek(offset)) return rpcError(-32602, "offset exceeds file size");
    if (writing) {
        if ((truncate && !file.resize(0)) || file.write(chunk) != chunk.size() || !file.flush())
            return rpcError(-32000, "upload failed");
        return rpcResult({{"written", chunk.size()}, {"totalSize", file.size()}});
    }
    chunk = file.read(limit);
    if (file.error() != QFileDevice::NoError) return rpcError(-32000, "download failed");
    const auto digest = QCryptographicHash::hash(chunk, QCryptographicHash::Sha256);
    return rpcResult({{"offset", offset}, {"dataBase64", QString::fromLatin1(chunk.toBase64())},
                      {"size", chunk.size()}, {"totalSize", file.size()}, {"eof", file.pos() >= file.size()},
                      {"sha256", QString::fromLatin1(digest.toHex())}, {"sha256Scope", "chunk"}});
}
}
