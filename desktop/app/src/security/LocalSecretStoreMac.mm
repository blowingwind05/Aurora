// SPDX-License-Identifier: GPL-3.0-only
#include "LocalSecretStore.h"
#include <QCryptographicHash>
#import <Foundation/Foundation.h>
#import <Security/Security.h>

namespace Aurora {
namespace {
NSMutableDictionary *query(const QString &tailnet, qint64 owner, const QString &host, bool dataProtection)
{
    const auto hash = QCryptographicHash::hash(tailnet.toUtf8(), QCryptographicHash::Sha256).toHex();
    const auto service = QStringLiteral("com.aurora.desktop.auto-unlock.%1.%2").arg(QString::fromLatin1(hash)).arg(owner);
    NSMutableDictionary *q = [@{(__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
                                 (__bridge id)kSecAttrService: service.toNSString()} mutableCopy];
    if (dataProtection) q[(__bridge id)kSecUseDataProtectionKeychain] = @YES;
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
        auto status = SecItemCopyMatching(
            (__bridge CFDictionaryRef)query(key.tailnetId, key.ownerId, key.hostId, true), nullptr);
        if (status == errSecMissingEntitlement || status == errSecItemNotFound) {
            const auto legacy = SecItemCopyMatching(
                (__bridge CFDictionaryRef)query(key.tailnetId, key.ownerId, key.hostId, false), nullptr);
            if (status == errSecMissingEntitlement || legacy == errSecSuccess) status = legacy;
        }
        if (status == errSecItemNotFound) {
            if (error) error->clear();
            return false;
        }
        return checked(status, error);
    }
    std::optional<QByteArray> loadPassword(const DeviceSecretKey &key, QString *error) const override {
        if (!key.isValid()) { checked(errSecParam, error); return {}; }
        auto readWith = [&](bool dataProtection, CFTypeRef *out) {
            auto q = query(key.tailnetId, key.ownerId, key.hostId, dataProtection);
            q[(__bridge id)kSecReturnData] = @YES;
            return SecItemCopyMatching((__bridge CFDictionaryRef)q, out);
        };
        CFTypeRef value = nullptr;
        auto status = readWith(true, &value);
        if (status == errSecMissingEntitlement || status == errSecItemNotFound) {
            CFTypeRef legacyValue = nullptr;
            const auto legacy = readWith(false, &legacyValue);
            if (status == errSecMissingEntitlement || legacy == errSecSuccess) {
                if (value) CFRelease(value);
                value = legacyValue;
                status = legacy;
            } else if (legacyValue) {
                CFRelease(legacyValue);
            }
        }
        if (!checked(status, error) || !value) {
            if (value) CFRelease(value);
            return {};
        }
        auto data = static_cast<CFDataRef>(value);
        QByteArray password(reinterpret_cast<const char *>(CFDataGetBytePtr(data)), CFDataGetLength(data));
        CFRelease(value);
        return password;
    }
    bool savePassword(const DeviceSecretKey &key, const QByteArray &password, QString *error) override {
        if (!key.isValid() || password.isEmpty() || password.size() > 512) return checked(errSecParam, error);
        // Borrow only for the synchronous Keychain call.
        NSData *data = [NSData dataWithBytesNoCopy:const_cast<char *>(password.constData())
                                             length:password.size() freeWhenDone:NO];
        auto saveWith = [&](bool dataProtection) {
            auto q = query(key.tailnetId, key.ownerId, key.hostId, dataProtection);
            NSMutableDictionary *attributes = [@{(__bridge id)kSecValueData: data,
                                                 (__bridge id)kSecAttrLabel: @"Aurora 自动解锁"} mutableCopy];
            if (dataProtection) {
                attributes[(__bridge id)kSecAttrAccessible] = (__bridge id)kSecAttrAccessibleWhenUnlockedThisDeviceOnly;
            }
            NSMutableDictionary *item = [q mutableCopy];
            [item addEntriesFromDictionary:attributes];
            auto status = SecItemAdd((__bridge CFDictionaryRef)item, nullptr);
            if (status == errSecDuplicateItem)
                status = SecItemUpdate((__bridge CFDictionaryRef)q, (__bridge CFDictionaryRef)attributes);
            return status;
        };
        auto status = saveWith(true);
        if (status == errSecMissingEntitlement) status = saveWith(false);
        return checked(status, error);
    }
    bool clearPassword(const DeviceSecretKey &key, QString *error) override {
        if (!key.isValid()) return checked(errSecParam, error);
        const auto dp = SecItemDelete((__bridge CFDictionaryRef)query(key.tailnetId, key.ownerId, key.hostId, true));
        const auto legacy = SecItemDelete((__bridge CFDictionaryRef)query(key.tailnetId, key.ownerId, key.hostId, false));
        const bool dpOk = dp == errSecSuccess || dp == errSecItemNotFound || dp == errSecMissingEntitlement;
        const bool legacyOk = legacy == errSecSuccess || legacy == errSecItemNotFound;
        if (dpOk && legacyOk) return checked(errSecSuccess, error);
        return checked(!legacyOk ? legacy : dp, error);
    }
    bool clearAllForAccount(const QString &tailnet, qint64 owner, QString *error) override {
        if (tailnet.trimmed().isEmpty() || owner <= 0) return checked(errSecParam, error);
        const auto dp = SecItemDelete((__bridge CFDictionaryRef)query(tailnet, owner, {}, true));
        const auto legacy = SecItemDelete((__bridge CFDictionaryRef)query(tailnet, owner, {}, false));
        const bool dpOk = dp == errSecSuccess || dp == errSecItemNotFound || dp == errSecMissingEntitlement;
        const bool legacyOk = legacy == errSecSuccess || legacy == errSecItemNotFound;
        if (dpOk && legacyOk) return checked(errSecSuccess, error);
        return checked(!legacyOk ? legacy : dp, error);
    }
};
}
std::unique_ptr<LocalSecretStore> createNativeSecretStore(const QString &) { return std::make_unique<KeychainStore>(); }
}
