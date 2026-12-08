// SPDX-License-Identifier: GPL-3.0-only
#include "LocalSecretStore.h"
#include <QCryptographicHash>
#import <Foundation/Foundation.h>
#import <Security/Security.h>

namespace Aurora {
namespace {
NSMutableDictionary *query(const QString &tailnet, qint64 owner, const QString &host = {})
{
    const auto hash = QCryptographicHash::hash(tailnet.toUtf8(), QCryptographicHash::Sha256).toHex();
    const auto service = QStringLiteral("com.aurora.desktop.auto-unlock.%1.%2").arg(QString::fromLatin1(hash)).arg(owner);
    NSMutableDictionary *q = [@{(__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
                                 (__bridge id)kSecAttrService: service.toNSString(),
                                 (__bridge id)kSecUseDataProtectionKeychain: @YES} mutableCopy];
    if (!host.isEmpty()) q[(__bridge id)kSecAttrAccount] = host.toNSString();
    return q;
}
bool checked(OSStatus status, QString *error) {
    if (status == errSecSuccess) {
        if (error) error->clear();
        return true;
    }
    if (error) {
        *error = status == errSecMissingEntitlement
            ? QStringLiteral("应用签名缺少访问 macOS 钥匙串的权限（%1）").arg(status)
            : QStringLiteral("macOS 钥匙串错误（%1）").arg(status);
    }
    return false;
}
class KeychainStore final : public LocalSecretStore {
public:
    bool hasPassword(const DeviceSecretKey &key, QString *error) const override {
        if (!key.isValid()) return checked(errSecParam, error);
        const auto status = SecItemCopyMatching((__bridge CFDictionaryRef)query(key.tailnetId, key.ownerId, key.hostId),
                                                nullptr);
        if (status == errSecItemNotFound) {
            if (error) error->clear();
            return false;
        }
        return checked(status, error);
    }
    std::optional<QByteArray> loadPassword(const DeviceSecretKey &key, QString *error) const override {
        if (!key.isValid()) { checked(errSecParam, error); return {}; }
        auto q = query(key.tailnetId,key.ownerId,key.hostId);
        q[(__bridge id)kSecReturnData] = @YES;
        CFTypeRef value = nullptr;
        if (!checked(SecItemCopyMatching((__bridge CFDictionaryRef)q, &value), error)) return {};
        auto data = static_cast<CFDataRef>(value);
        QByteArray password(reinterpret_cast<const char *>(CFDataGetBytePtr(data)), CFDataGetLength(data));
        CFRelease(value);
        return password;
    }
    bool savePassword(const DeviceSecretKey &key, const QByteArray &password, QString *error) override {
        if (!key.isValid() || password.isEmpty() || password.size() > 512) return checked(errSecParam, error);
        auto q = query(key.tailnetId,key.ownerId,key.hostId);
        // Borrow only for the synchronous Keychain call.
        NSData *data = [NSData dataWithBytesNoCopy:const_cast<char *>(password.constData())
                                             length:password.size() freeWhenDone:NO];
        NSDictionary *attributes = @{(__bridge id)kSecValueData: data,
            (__bridge id)kSecAttrAccessible: (__bridge id)kSecAttrAccessibleWhenUnlockedThisDeviceOnly};
        NSMutableDictionary *item = [q mutableCopy];
        [item addEntriesFromDictionary:attributes];
        auto status = SecItemAdd((__bridge CFDictionaryRef)item, nullptr);
        if (status == errSecDuplicateItem)
            status = SecItemUpdate((__bridge CFDictionaryRef)q, (__bridge CFDictionaryRef)attributes);
        return checked(status, error);
    }
    bool clearPassword(const DeviceSecretKey &key, QString *error) override {
        if (!key.isValid()) return checked(errSecParam, error);
        auto status = SecItemDelete((__bridge CFDictionaryRef)query(key.tailnetId,key.ownerId,key.hostId));
        return checked(status == errSecItemNotFound ? errSecSuccess : status, error);
    }
    bool clearAllForAccount(const QString &tailnet, qint64 owner, QString *error) override {
        if (tailnet.trimmed().isEmpty() || owner <= 0) return checked(errSecParam, error);
        auto status = SecItemDelete((__bridge CFDictionaryRef)query(tailnet,owner));
        return checked(status == errSecItemNotFound ? errSecSuccess : status, error);
    }
};
}
std::unique_ptr<LocalSecretStore> createNativeSecretStore(const QString &) { return std::make_unique<KeychainStore>(); }
}
