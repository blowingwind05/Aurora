// SPDX-License-Identifier: GPL-3.0-only
#include "ClipboardFileStore.h"
#include <QDirIterator>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <algorithm>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Aurora {
namespace {
constexpr int MaxEntries = 1024;
constexpr qint64 MaxBytes = 16LL << 30;

bool safeName(const QString &name)
{
    static const QRegularExpression unsafe(QStringLiteral(
        R"([<>:"/\\|?*\p{Cc}\p{Cf}]|^(?:con|prn|aux|nul|clock\$|conin\$|conout\$|(?:com|lpt)[0-9¹²³]) *(?:\.|$))"),
        QRegularExpression::CaseInsensitiveOption);
    return !name.isEmpty() && name.size() <= 255 && name.toUtf8().size() <= 255
        && QString::fromUtf8(name.toUtf8()) == name && !name.endsWith('.')
        && !name.endsWith(' ') && !unsafe.match(name).hasMatch();
}

struct Manifest {
    QList<ClipboardEntry> items;
    QSet<QString> keys;
    QSet<QString> directories;
    qint64 total = 0;

    bool add(const ClipboardEntry &e)
    {
        if (items.size() >= MaxEntries || e.path.size() > 8191 || e.path.count('/') >= 32
            || e.size < 0 || e.size > MaxBytes - total || (e.directory && e.size))
            return false;
        for (const auto &part : e.path.split('/'))
            if (!safeName(part))
                return false;
        const auto key = e.path.normalized(QString::NormalizationForm_C).toCaseFolded();
        if (keys.contains(key))
            return false;
        keys.insert(key);
        if (e.directory)
            directories.insert(e.path);
        items.append(e);
        total += e.size;
        return true;
    }

    bool complete() const
    {
        for (const auto &e : items) {
            const auto slash = e.path.lastIndexOf('/');
            if (slash >= 0 && !directories.contains(e.path.left(slash)))
                return false;
        }
        return !items.isEmpty();
    }
};

struct Metadata {
    quint64 volume, id, modified;
    qint64 size;
    bool directory;

    bool sameObject(const Metadata &other) const
    {
        return volume == other.volume && id == other.id && directory == other.directory;
    }
};

enum class Mode { Inspect, NewDirectory, NewFile, Read, Write };

// Walk from the filesystem root, refusing links at every step. Inspect never
// requests file data. Transfers use the same handle that supplied the identity.
class LocalFile {
    Q_DISABLE_COPY(LocalFile)
public:
    LocalFile() = default;
    Metadata meta{};
#ifdef Q_OS_WIN
    ~LocalFile()
    {
        for (auto handle : handles)
            CloseHandle(handle);
    }

    bool open(const QString &path, Mode mode)
    {
        if (path.size() < 4 || path.mid(1, 2) != QStringLiteral(":/")
            || !QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ").contains(path.at(0).toUpper()))
            return false;
        QString current = path.left(3);
        if (GetDriveTypeW(reinterpret_cast<LPCWSTR>(current.utf16())) == DRIVE_REMOTE)
            return false;
        current.chop(1);
        const auto parts = path.mid(3).split('/');
        for (int i = 0; i < parts.size(); ++i) {
            if (!safeName(parts.at(i)))
                return false;
            current += '/' + parts.at(i);
            const auto native = QDir::toNativeSeparators(current);
            const auto name = reinterpret_cast<LPCWSTR>(native.utf16());
            const bool last = i + 1 == parts.size();
            if (last && mode == Mode::NewDirectory && !CreateDirectoryW(name, nullptr))
                return false;
            DWORD access = FILE_READ_ATTRIBUTES;
            if (last && mode == Mode::Read)
                access |= GENERIC_READ;
            if (last && (mode == Mode::Write || mode == Mode::NewFile))
                access |= GENERIC_WRITE;
            // Keep ancestors pinned against rename while opening descendants.
            HANDLE h = CreateFileW(name, access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                last && mode == Mode::NewFile ? CREATE_NEW : OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (h == INVALID_HANDLE_VALUE)
                return false;
            handles.append(h);
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(h, &info) || GetFileType(h) != FILE_TYPE_DISK
                || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                return false;
            const bool dir = info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
            if (!last && !dir)
                return false;
            if (last) {
                if (!dir && info.nNumberOfLinks != 1)
                    return false;
                meta = {info.dwVolumeSerialNumber,
                    (quint64(info.nFileIndexHigh) << 32) | info.nFileIndexLow,
                    (quint64(info.ftLastWriteTime.dwHighDateTime) << 32) | info.ftLastWriteTime.dwLowDateTime,
                    dir ? 0 : (qint64(info.nFileSizeHigh) << 32) | info.nFileSizeLow, dir};
            }
        }
        return true;
    }

    bool transfer(qint64 offset, char *out, const char *in, int count)
    {
        LARGE_INTEGER pos{};
        pos.QuadPart = offset;
        DWORD done = 0;
        HANDLE h = handles.last();
        return SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)
            && (out ? ReadFile(h, out, count, &done, nullptr) : WriteFile(h, in, count, &done, nullptr))
            && done == DWORD(count);
    }
private:
    QList<HANDLE> handles;
#else
    ~LocalFile() { if (fd >= 0) ::close(fd); }

    bool open(const QString &path, Mode mode)
    {
        if (!path.startsWith('/'))
            return false;
        constexpr int flags = O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
        fd = ::open("/", flags | O_DIRECTORY);
        const auto parts = path.mid(1).split('/');
        for (int i = 0; i < parts.size(); ++i) {
            if (fd < 0 || !safeName(parts.at(i)))
                return false;
            const auto name = QFile::encodeName(parts.at(i));
            if (i + 1 < parts.size()) {
                const int next = openat(fd, name.constData(), flags | O_DIRECTORY);
                ::close(fd);
                fd = next;
                continue;
            }
            struct stat s{};
            if (mode == Mode::NewDirectory && mkdirat(fd, name.constData(), 0700))
                return false;
            if (mode != Mode::NewFile
                && (fstatat(fd, name.constData(), &s, AT_SYMLINK_NOFOLLOW)
                    || (!S_ISREG(s.st_mode) && !S_ISDIR(s.st_mode))))
                return false;
            if (mode == Mode::Read || mode == Mode::Write || mode == Mode::NewFile) {
                int access = mode == Mode::Read ? O_RDONLY : O_WRONLY;
                if (mode == Mode::NewFile)
                    access |= O_CREAT | O_EXCL;
                const int next = openat(fd, name.constData(), flags | access, 0600);
                ::close(fd);
                fd = next;
                if (fd < 0 || fstat(fd, &s) || !S_ISREG(s.st_mode))
                    return false;
            }
            if (S_ISREG(s.st_mode) && s.st_nlink != 1)
                return false;
#ifdef Q_OS_MACOS
            const auto stamp = s.st_mtimespec;
#else
            const auto stamp = s.st_mtim;
#endif
            meta = {quint64(s.st_dev), quint64(s.st_ino),
                quint64(stamp.tv_sec) * 1000000000 + stamp.tv_nsec,
                S_ISDIR(s.st_mode) ? 0 : s.st_size, bool(S_ISDIR(s.st_mode))};
        }
        return true;
    }

    bool transfer(qint64 offset, char *out, const char *in, int count)
    {
        return (out ? pread(fd, out, count, offset) : pwrite(fd, in, count, offset)) == count;
    }
private:
    int fd = -1;
#endif
};
} // namespace

struct ClipboardFileStore::State {
    Manifest manifest;
    QStringList paths;
    QList<Metadata> identities;
    std::unique_ptr<QTemporaryDir> staging;
    qint64 cursor = 0;
    int index = 0;
    qint64 start = 0;
    bool finished = false;

    bool collect(const QString &path, const QString &relative)
    {
        LocalFile file;
        if (!file.open(path, Mode::Inspect)
            || !manifest.add({relative, file.meta.size, file.meta.directory}))
            return false;
        paths.append(path);
        identities.append(file.meta);
        if (file.meta.directory) {
            if (!QDir(path).isReadable())
                return false;
            QDirIterator children(path, QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden | QDir::System);
            while (children.hasNext()) {
                const auto child = children.next();
                if (!collect(child, relative + '/' + children.fileName()))
                    return false;
            }
        }
        return true;
    }

    bool transfer(char *out, const char *in, int length)
    {
        int done = 0;
        while (done < length) {
            const auto &entry = manifest.items.at(index);
            const auto local = cursor - start;
            if (local == entry.size) {
                start = cursor;
                ++index;
                continue;
            }
            const int count = int(std::min<qint64>(entry.size - local, length - done));
            LocalFile file;
            const auto &expected = identities.at(index);
            if (!file.open(paths.at(index), out ? Mode::Read : Mode::Write)
                || !file.meta.sameObject(expected)
                || file.meta.size != (out ? entry.size : local)
                || (out && file.meta.modified != expected.modified)
                || !file.transfer(local, out ? out + done : nullptr, in ? in + done : nullptr, count))
                return false;
            done += count;
            cursor += count;
        }
        return true;
    }
};

ClipboardFileStore::ClipboardFileStore() = default;
ClipboardFileStore::~ClipboardFileStore() = default;

bool ClipboardFileStore::offer(const QList<QUrl> &urls)
{
    if (state_ && state_->staging)
        return false;
    state_.reset();
    if (urls.isEmpty() || urls.size() > MaxEntries)
        return false;
    auto next = std::make_unique<State>();
    for (const auto &url : urls) {
        if (!url.isValid() || !url.isLocalFile() || !url.authority().isEmpty()
            || url.hasQuery() || url.hasFragment())
            return false;
        auto path = url.toLocalFile();
        if (path.endsWith('/'))
            path.chop(1);
        if (!next->collect(path, path.section('/', -1)))
            return false;
    }
    state_ = std::move(next);
    return true;
}

QList<ClipboardEntry> ClipboardFileStore::entries() const
{
    return state_ ? state_->manifest.items : QList<ClipboardEntry>{};
}

bool ClipboardFileStore::receive(const QList<ClipboardEntry> &entries)
{
    if (state_ || entries.isEmpty() || entries.size() > MaxEntries)
        return false;
    auto next = std::make_unique<State>();
    for (const auto &e : entries)
        if (!next->manifest.add(e))
            return false;
    if (!next->manifest.complete())
        return false;

    next->staging = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/Aurora-XXXXXX"));
    if (!next->staging->isValid())
        return false;
    const auto root = QDir(next->staging->path()).canonicalPath();
    if (root.isEmpty())
        return false;
    QList<int> order;
    for (int i = 0; i < entries.size(); ++i) {
        next->paths.append(root + '/' + entries.at(i).path);
        next->identities.append(Metadata{});
        order.append(i);
    }
    // Create parents first without changing either wire order or result indices.
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return entries.at(a).path.count('/') < entries.at(b).path.count('/');
    });
    for (int i : order) {
        LocalFile file;
        const bool dir = entries.at(i).directory;
        if (!file.open(next->paths.at(i), dir ? Mode::NewDirectory : Mode::NewFile)
            || file.meta.directory != dir || file.meta.size)
            return false;
        next->identities[i] = file.meta;
    }
    state_ = std::move(next);
    return true;
}

QByteArray ClipboardFileStore::read(qint64 offset, int maxBytes, bool &ok)
{
    ok = false;
    if (!state_ || state_->staging || offset != state_->cursor || maxBytes <= 0)
        return {};
    const auto remaining = state_->manifest.total - offset;
    QByteArray result(int(std::min<qint64>({remaining, maxBytes, 4 << 20})), Qt::Uninitialized);
    if (!state_->transfer(result.data(), nullptr, int(result.size()))) {
        state_.reset();
        return {};
    }
    ok = true;
    return result;
}

bool ClipboardFileStore::append(qint64 offset, const QByteArray &data)
{
    if (!state_ || !state_->staging || state_->finished || offset != state_->cursor
        || data.isEmpty() || data.size() > state_->manifest.total - offset || data.size() > INT_MAX)
        return false;
    if (!state_->transfer(nullptr, data.constData(), int(data.size()))) {
        state_.reset();
        return false;
    }
    return true;
}

QStringList ClipboardFileStore::finish()
{
    if (!state_ || !state_->staging || state_->cursor != state_->manifest.total)
        return {};
    for (int i = 0; i < state_->paths.size(); ++i) {
        LocalFile file;
        if (!file.open(state_->paths.at(i), Mode::Inspect)
            || !file.meta.sameObject(state_->identities.at(i))
            || file.meta.size != state_->manifest.items.at(i).size)
            return {};
    }
    state_->finished = true;
    return state_->paths;
}
} // namespace Aurora
