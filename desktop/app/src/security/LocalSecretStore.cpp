// SPDX-License-Identifier: GPL-3.0-only
#include "LocalSecretStore.h"
#include <vector>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace Aurora {
void wipeBytes(QByteArray &bytes)
{
    if (!bytes.isEmpty()) {
#ifdef Q_OS_WIN
        SecureZeroMemory(bytes.data(), bytes.size());
#else
        volatile char *data = bytes.data();
        for (qsizetype i = 0; i < bytes.size(); ++i) data[i] = 0;
#endif
    }
    bytes.clear();
}

namespace {
class MemoryStore final : public LocalSecretStore {
    struct Entry { DeviceSecretKey key; QByteArray password; };
    std::vector<Entry> entries_;
    const Entry *find(const DeviceSecretKey &key) const {
        for (const auto &e : entries_)
            if (e.key.tailnetId == key.tailnetId && e.key.ownerId == key.ownerId && e.key.hostId == key.hostId)
                return &e;
        return nullptr;
    }
public:
    ~MemoryStore() override { for (auto &e : entries_) wipeBytes(e.password); }
    bool hasPassword(const DeviceSecretKey &key, QString *error) const override {
        if (error) error->clear();
        return find(key) != nullptr;
    }
    std::optional<QByteArray> loadPassword(const DeviceSecretKey &key, QString *) const override {
        if (const auto *e = find(key)) return QByteArray(e->password.constData(), e->password.size());
        return {};
    }
    bool savePassword(const DeviceSecretKey &key, const QByteArray &password, QString *) override {
        if (!key.isValid() || password.isEmpty() || password.size() > 512) return false;
        clearPassword(key, nullptr);
        entries_.push_back({key, QByteArray(password.constData(), password.size())});
        return true;
    }
    bool clearPassword(const DeviceSecretKey &key, QString *) override {
        if (!key.isValid()) return false;
        if (const auto *e = find(key)) {
            auto it = entries_.begin() + (e - entries_.data());
            wipeBytes(it->password);
            entries_.erase(it);
        }
        return true;
    }
    bool clearAllForAccount(const QString &tailnet, qint64 owner, QString *) override {
        if (tailnet.trimmed().isEmpty() || owner <= 0) return false;
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (it->key.tailnetId == tailnet && it->key.ownerId == owner) {
                wipeBytes(it->password);
                it = entries_.erase(it);
            } else ++it;
        }
        return true;
    }
};
}
std::unique_ptr<LocalSecretStore> createMemorySecretStore() { return std::make_unique<MemoryStore>(); }
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
std::unique_ptr<LocalSecretStore> createNativeSecretStore(const QString &) { return {}; }
#endif
}
