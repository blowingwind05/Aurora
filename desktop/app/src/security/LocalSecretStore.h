// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QByteArray>
#include <QString>
#include <memory>
#include <optional>

namespace Aurora {
struct DeviceSecretKey {
    QString tailnetId;
    qint64 ownerId = 0;
    QString hostId;
    bool isValid() const { return !tailnetId.trimmed().isEmpty() && ownerId > 0 && !hostId.trimmed().isEmpty(); }
};

void wipeBytes(QByteArray &bytes);

class LocalSecretStore {
public:
    virtual ~LocalSecretStore() = default;
    // A missing item is a normal result. An error describes a failed lookup.
    virtual bool hasPassword(const DeviceSecretKey &key, QString *error = nullptr) const = 0;
    // The caller owns the UTF-8 buffer and must wipe it after use.
    virtual std::optional<QByteArray> loadPassword(const DeviceSecretKey &key, QString *error = nullptr) const = 0;
    virtual bool savePassword(const DeviceSecretKey &key, const QByteArray &passwordUtf8, QString *error = nullptr) = 0;
    virtual bool clearPassword(const DeviceSecretKey &key, QString *error = nullptr) = 0;
    virtual bool clearAllForAccount(const QString &tailnetId, qint64 ownerId, QString *error = nullptr) = 0;
};

std::unique_ptr<LocalSecretStore> createNativeSecretStore(const QString &storageDirectory = {});
std::unique_ptr<LocalSecretStore> createMemorySecretStore();
}
