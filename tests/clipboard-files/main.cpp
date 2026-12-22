// SPDX-License-Identifier: GPL-3.0-only
// Build with ClipboardFileStore.cpp, the companion include directory and Qt Core.
#include "ClipboardFileStore.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <cstdio>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

using namespace Aurora;

#define CHECK(expr) do { if (!(expr)) qFatal("line %d: %s", __LINE__, #expr); } while (false)

static void put(const QString &path, const QByteArray &data)
{
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    CHECK(file.write(data) == data.size());
}

static QByteArray get(const QString &path)
{
    QFile file(path);
    CHECK(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

static void roundTrip(const QDir &root)
{
    CHECK(root.mkpath("tree/empty"));
    put(root.filePath("tree/.hidden"), "abc");
    put(root.filePath("tree/zero"), {});
    put(root.filePath("second"), QByteArray("d\0ef", 4));
    ClipboardFileStore sender;
    CHECK(sender.offer({QUrl::fromLocalFile(root.filePath("tree")),
                        QUrl::fromLocalFile(root.filePath("second"))}));
    const auto items = sender.entries();
    CHECK(items.size() == 5);
    QStringList paths;
    {
        ClipboardFileStore receiver;
        CHECK(receiver.receive(items));
        CHECK(receiver.finish().isEmpty());
        bool ok = true;
        CHECK(sender.read(1, 3, ok).isEmpty() && !ok);
        CHECK(sender.read(0, -1, ok).isEmpty() && !ok);
        CHECK(!receiver.append(-1, "a") && !receiver.append(1, "a"));
        CHECK(!receiver.append(0, "too long"));
        const auto first = sender.read(0, 5, ok);
        CHECK(ok && first == QByteArray("abcd\0", 5));
        CHECK(receiver.append(0, first));
        CHECK(!receiver.append(0, "a") && receiver.finish().isEmpty());
        const auto last = sender.read(5, 100, ok);
        CHECK(ok && last == "ef" && receiver.append(5, last));
        CHECK(sender.read(7, 1, ok).isEmpty() && ok);
        paths = receiver.finish();
        CHECK(paths.size() == items.size() && paths == receiver.finish());
        CHECK(!receiver.append(7, "x"));
        for (int i = 0; i < items.size(); ++i) {
            CHECK(paths[i].endsWith('/' + items[i].path));
            CHECK(QFileInfo(paths[i]).isDir() == items[i].directory);
            if (!items[i].directory)
                CHECK(get(paths[i]) == get(root.filePath(items[i].path)));
        }
    }
    for (const auto &path : paths)
        CHECK(!QFile::exists(path));

    ClipboardFileStore a, b;
    const QList<ClipboardEntry> empty{{"d/z", 0, false}, {"d/e", 0, true}, {"d", 0, true}};
    CHECK(a.receive(empty) && b.receive(empty));
    const auto result = a.finish();
    CHECK(result.size() == 3 && result != b.finish());
    CHECK(result[0] == result[2] + "/z" && QFileInfo(result[0]).isFile());
    CHECK(result[1] == result[2] + "/e" && QFileInfo(result[1]).isDir());
}

static void manifests()
{
    ClipboardFileStore store;
    CHECK(!store.receive({}));
    for (const auto &s : QStringList{"", ".", "..", "../evil", "/root", "dir//x", "x/",
            "C:/x", "C:x", "\\\\host\\share", "dir\\x", "x:stream", "x.", "x ", "x?",
            "CON.txt", "com1", "lpt².txt", "nul .ext", "a\nb", "x\u202ey", "missing/z",
            QString(256, 'x'), QString::fromLatin1("a\0b", 3)})
        CHECK(!store.receive({{s, 0, false}}));
    CHECK(!store.receive({{"a", -1, false}}));
    CHECK(!store.receive({{"a", 1, true}}));
    CHECK(!store.receive({{"a", 0, false}, {"a/x", 0, false}}));
    CHECK(!store.receive({{"a", 0, true}, {"A", 0, false}}));
    CHECK(!store.receive({{"é", 0, false}, {"e\u0301", 0, false}}));
    constexpr qint64 limit = 16LL << 30;
    CHECK(!store.receive({{"a", limit, false}, {"b", 1, false}}));
    CHECK(!store.receive({{"a", Q_INT64_C(9223372036854775807), false}}));
    CHECK(store.receive({{"a", limit, false}}) && store.finish().isEmpty());

    QList<ClipboardEntry> entries;
    QString path;
    for (int i = 0; i < 33; ++i) {
        path += i ? "/x" : "x";
        entries.append({path, 0, true});
    }
    CHECK(!ClipboardFileStore().receive(entries));
    entries.removeLast();
    CHECK(ClipboardFileStore().receive(entries));
    while (entries.size() < 1025)
        entries.append({QString::number(entries.size()), 0, false});
    CHECK(!ClipboardFileStore().receive(entries));
    entries.removeLast();
    CHECK(ClipboardFileStore().receive(entries));
}

static void sources(const QDir &root)
{
    ClipboardFileStore sender;
    const QString path = root.filePath("second");
    const auto url = QUrl::fromLocalFile(path);
    CHECK(!sender.offer({url, url}) && sender.entries().isEmpty());
    CHECK(!sender.offer({QUrl("https://example.invalid/file")}));
    CHECK(!sender.offer({QUrl::fromLocalFile(root.filePath("tree/../second"))}));
#ifdef Q_OS_WIN
    // Allow metadata queries but deny content reads until the simulated paste.
    HANDLE guard = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()),
        GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(guard != INVALID_HANDLE_VALUE);
    CHECK(sender.offer({url}) && sender.entries().first().size == 4);
    CHECK(CloseHandle(guard));
    bool pasted = false;
    CHECK(sender.read(0, 4, pasted) == QByteArray("d\0ef", 4) && pasted);
#endif
    CHECK(sender.offer({url}));
    CHECK(QFile::rename(path, path + ".old"));
    put(path, "fake");
    bool ok;
    CHECK(sender.read(0, 4, ok).isEmpty() && !ok);
    CHECK(sender.offer({url}));
    put(path, "different size");
    CHECK(sender.read(0, 4, ok).isEmpty() && !ok);

    const auto link = root.filePath("link");
    const auto target = root.filePath("tree");
#ifdef Q_OS_WIN
    CHECK(QProcess::execute("cmd.exe", {"/d", "/c", "mklink", "/J",
        QDir::toNativeSeparators(link), QDir::toNativeSeparators(target)}) == 0);
#else
    CHECK(QFile::link(target, link));
#endif
    CHECK(!sender.offer({QUrl::fromLocalFile(link)}));
    CHECK(!sender.offer({QUrl::fromLocalFile(link + "/zero")}));
    CHECK(!sender.offer({QUrl::fromLocalFile(root.path())}));
#ifdef Q_OS_WIN
    CHECK(QDir().rmdir(link));
#else
    CHECK(QFile::remove(link));
#endif
    CHECK(QFile::exists(target + "/zero"));
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    CHECK(temp.isValid());
    QDir root(QDir(temp.path()).canonicalPath());
    roundTrip(root);
    manifests();
    sources(root);
    std::printf("Clipboard file tests passed on Qt %s\n", qVersion());
}
