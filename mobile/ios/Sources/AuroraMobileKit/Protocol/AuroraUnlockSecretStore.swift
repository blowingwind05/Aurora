// SPDX-License-Identifier: GPL-3.0-only
import AuroraCoreC
import CryptoKit
import Foundation
import Security

public struct AuroraUnlockSecretKey: Hashable, Sendable {
    public let tailnetId: String
    public let ownerId: String
    public let hostId: String

    public init(tailnetId: String, ownerId: String, hostId: String) {
        self.tailnetId = tailnetId
        self.ownerId = ownerId
        self.hostId = hostId
    }

    var account: String {
        let canonical = [tailnetId, ownerId, hostId]
            .map { Data($0.utf8).base64EncodedString() }.joined(separator: ".")
        return SHA256.hash(data: Data(canonical.utf8)).map { String(format: "%02x", $0) }.joined()
    }

    var isValid: Bool { !tailnetId.isEmpty && !ownerId.isEmpty && !hostId.isEmpty }
    var preferenceKey: String { "aurora.autoUnlock.\(account)" }
}

/// The raw tailnet status supplies the same stable account identifiers used
/// by desktop pairing. Bind the observation to the active mobile profile.
struct AuroraUnlockAccountScope: Equatable, Sendable {
    struct Status: Decodable {
        let BackendState: String
        let CurrentTailnet: AuroraTailnetGrant.Status.Tailnet
        let local: AuroraTailnetGrant.Status.Node
        let TailscaleIPs: [String]

        private enum CodingKeys: String, CodingKey {
            case BackendState, CurrentTailnet, local = "Self", TailscaleIPs
        }
    }

    let profileKey: String
    let tailnetId: String
    let ownerId: String

    init?(status: Status, profile: AccountProfile) {
        guard status.BackendState == "Running", status.local.personal, !status.local.ID.isEmpty,
              !status.CurrentTailnet.StableID.isEmpty, !profile.id.isEmpty,
              MobileAddressKind(profile.address) == .tailnetNode,
              status.TailscaleIPs.contains(profile.address) else { return nil }
        profileKey = CompanionInventory.key(profile)
        tailnetId = status.CurrentTailnet.StableID
        ownerId = String(status.local.UserID)
    }

    func key(for hostId: String) -> AuroraUnlockSecretKey {
        .init(tailnetId: tailnetId, ownerId: ownerId, hostId: hostId)
    }
}

enum AuroraUnlockSecretError: LocalizedError {
    case invalidKey, invalidPassword, keychain(OSStatus)

    var errorDescription: String? {
        switch self {
        case .invalidKey: return "无法确认当前设备身份"
        case .invalidPassword: return "密码须为 1–512 字节的可打印文字"
        case .keychain: return "无法访问解锁密码钥匙串"
        }
    }
}

func validUnlockPassword(_ password: String) -> Bool {
    password.withCString { aurora_unlock_valid_secret($0, password.utf8.count) }
}

@MainActor
public protocol AuroraUnlockSecretStoring {
    func hasPassword(for key: AuroraUnlockSecretKey) throws -> Bool
    func savePassword(_ password: String, for key: AuroraUnlockSecretKey) throws
    func loadPassword(for key: AuroraUnlockSecretKey) throws -> String?
    func clearPassword(for key: AuroraUnlockSecretKey) throws
}

public struct AuroraKeychainUnlockSecretStore: AuroraUnlockSecretStoring {
    public init() {}

    private func query(_ key: AuroraUnlockSecretKey) throws -> [CFString: Any] {
        guard key.isValid else { throw AuroraUnlockSecretError.invalidKey }
        return [kSecClass: kSecClassGenericPassword,
                kSecUseDataProtectionKeychain: true,
                kSecAttrService: "com.aurora.mobile.auto-unlock",
                kSecAttrAccount: key.account,
                kSecAttrSynchronizable: false]
    }

    public func hasPassword(for key: AuroraUnlockSecretKey) throws -> Bool {
        let status = SecItemCopyMatching(try query(key) as CFDictionary, nil)
        if status == errSecItemNotFound { return false }
        try check(status)
        return true
    }

    public func savePassword(_ password: String, for key: AuroraUnlockSecretKey) throws {
        guard validUnlockPassword(password) else { throw AuroraUnlockSecretError.invalidPassword }
        let lookup = try query(key)
        let attributes: [CFString: Any] = [
            kSecAttrAccessible: kSecAttrAccessibleWhenUnlockedThisDeviceOnly,
            kSecValueData: Data(password.utf8)
        ]
        let status = SecItemUpdate(lookup as CFDictionary, attributes as CFDictionary)
        if status == errSecItemNotFound {
            let item = lookup.merging(attributes) { _, new in new }
            let added = SecItemAdd(item as CFDictionary, nil)
            if added == errSecDuplicateItem {
                try check(SecItemUpdate(lookup as CFDictionary, attributes as CFDictionary))
            } else {
                try check(added)
            }
        } else {
            try check(status)
        }
    }

    public func loadPassword(for key: AuroraUnlockSecretKey) throws -> String? {
        var lookup = try query(key)
        lookup[kSecReturnData] = true
        lookup[kSecMatchLimit] = kSecMatchLimitOne
        var result: CFTypeRef?
        let status = SecItemCopyMatching(lookup as CFDictionary, &result)
        if status == errSecItemNotFound { return nil }
        try check(status)
        guard let data = result as? Data, let password = String(data: data, encoding: .utf8),
              validUnlockPassword(password) else { throw AuroraUnlockSecretError.invalidPassword }
        return password
    }

    public func clearPassword(for key: AuroraUnlockSecretKey) throws {
        let status = SecItemDelete(try query(key) as CFDictionary)
        if status != errSecItemNotFound { try check(status) }
    }

    private func check(_ status: OSStatus) throws {
        guard status == errSecSuccess else { throw AuroraUnlockSecretError.keychain(status) }
    }
}
