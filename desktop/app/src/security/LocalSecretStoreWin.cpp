// SPDX-License-Identifier: GPL-3.0-only
#include "LocalSecretStore.h"
#include <QCryptographicHash>
#include <QDir>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStandardPaths>
#include <windows.h>
#include <dpapi.h>

namespace Aurora {
namespace {
QByteArray hash(const QByteArray &data) { return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex(); }
QByteArray account(const QString &tailnet, qint64 owner) {
    return hash(QByteArray::number(owner) + ':' + tailnet.toUtf8());
}
QByteArray identifier(const DeviceSecretKey &key) {
    return account(key.tailnetId, key.ownerId) + '_' + hash(key.hostId.toUtf8());
}
bool fail(QString *error, const QString &message) {
    if (error) *error = message;
    return false;
}
DATA_BLOB blob(const QByteArray &data) {
    return {DWORD(data.size()), reinterpret_cast<BYTE *>(const_cast<char *>(data.constData()))};
}
class DpapiStore final : public LocalSecretStore {
    QDir directory_;
    QString path(const DeviceSecretKey &key) const {
        return directory_.filePath(QString::fromLatin1(identifier(key)) + ".bin");
    }
public:
    explicit DpapiStore(const QString &root) : directory_(QDir(root).filePath("secrets")) {}
    bool hasPassword(const DeviceSecretKey &key, QString *error) const override {
        if (error) error->clear();
        return key.isValid() && QFileInfo(path(key)).isFile();
    }
    std::optional<QByteArray> loadPassword(const DeviceSecretKey &key, QString *error) const override {
        if (!key.isValid()) { fail(error, "Invalid secret key"); return {}; }
        QFile file(path(key));
        if (!file.open(QIODevice::ReadOnly)) { fail(error, file.errorString()); return {}; }
        const auto bytes = file.read(64 * 1024);
        if (!file.atEnd() || file.error() != QFile::NoError) { fail(error, "Invalid encrypted secret"); return {}; }
        const auto id = identifier(key);
        DATA_BLOB input = blob(bytes), entropy = blob(id), plain{};
        if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain)) {
            fail(error, "Could not decrypt device secret");
            return {};
        }
        auto release = qScopeGuard([&]{ SecureZeroMemory(plain.pbData, plain.cbData); LocalFree(plain.pbData); });
        return QByteArray(reinterpret_cast<const char *>(plain.pbData), int(plain.cbData));
    }
    bool savePassword(const DeviceSecretKey &key, const QByteArray &password, QString *error) override {
        if (!key.isValid() || password.isEmpty() || password.size() > 512) return fail(error, "Invalid key or password size");
        if (!directory_.mkpath(".")) return fail(error, "Could not create secret directory");
        const auto id = identifier(key);
        DATA_BLOB input = blob(password), entropy = blob(id), encrypted{};
        if (!CryptProtectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &encrypted))
            return fail(error, "Could not encrypt device secret");
        auto release = qScopeGuard([&]{ LocalFree(encrypted.pbData); });
        QSaveFile file(path(key));
        if (!file.open(QIODevice::WriteOnly) ||
            file.write(reinterpret_cast<const char *>(encrypted.pbData), encrypted.cbData) != encrypted.cbData ||
            !file.commit()) return fail(error, file.errorString());
        return true;
    }
    bool clearPassword(const DeviceSecretKey &key, QString *error) override {
        if (!key.isValid()) return fail(error, "Invalid secret key");
        QFile file(path(key));
        return !file.exists() || file.remove() || fail(error, file.errorString());
    }
    bool clearAllForAccount(const QString &tailnet, qint64 owner, QString *error) override {
        if (tailnet.trimmed().isEmpty() || owner <= 0) return fail(error, "Invalid account");
        const auto pattern = QString::fromLatin1(account(tailnet, owner)) + "_*.bin";
        const auto search = QDir::toNativeSeparators(directory_.filePath(pattern)).toStdWString();
        WIN32_FIND_DATAW entry{};
        const auto handle = FindFirstFileW(search.c_str(), &entry);
        if (handle == INVALID_HANDLE_VALUE) {
            const DWORD code = GetLastError();
            return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND ||
                   fail(error, "Could not enumerate account secrets");
        }
        auto close = qScopeGuard([&]{ FindClose(handle); });
        bool ok = true;
        do {
            if (!directory_.remove(QString::fromWCharArray(entry.cFileName))) ok = false;
        } while (FindNextFileW(handle, &entry));
        return (ok && GetLastError() == ERROR_NO_MORE_FILES) || fail(error, "Could not remove all account secrets");
    }
};
}
std::unique_ptr<LocalSecretStore> createNativeSecretStore(const QString &directory)
{
    const auto root = directory.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) : directory;
    if (root.isEmpty()) return {};
    return std::make_unique<DpapiStore>(root);
}
}
