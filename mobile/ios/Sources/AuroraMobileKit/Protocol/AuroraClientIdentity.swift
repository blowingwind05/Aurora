// SPDX-License-Identifier: GPL-3.0-only
import CryptoKit
import Foundation
import Security
import LocalAuthentication

/// App-local GameStream transport identity. The private key stays a SecKey.
public struct AuroraClientIdentity: @unchecked Sendable {
    public let identity: SecIdentity
    public let certificateDER: Data

    private static let transport = Store(namespace: "io.github.blowingwind05.aurora.transport.mtls.v1")

    public static func loadOrCreate() throws -> AuroraClientIdentity {
        try transport.loadOrCreate()
    }

    static func existing() throws -> AuroraClientIdentity? {
        let context = LAContext()
        context.interactionNotAllowed = true
        return try transport.load(context: context)
    }

    /// Pass the original message, including the domain's NUL for ClientProof.
    public func sign(_ message: Data) throws -> Data {
        var key: SecKey?
        try checkStatus(SecIdentityCopyPrivateKey(identity, &key))
        guard let key else { throw securityError(errSecDecode) }
        return try Self.sign(message, with: key)
    }

    static func sign(_ message: Data, with key: SecKey) throws -> Data {
        var error: Unmanaged<CFError>?
        guard let result = SecKeyCreateSignature(key, .rsaSignatureMessagePKCS1v15SHA256,
                                                 message as CFData, &error) else {
            if let error { throw error.takeRetainedValue() }
            throw securityError(errSecAuthFailed)
        }
        return result as Data
    }

    struct Store: Sendable {
        let namespace: String
        private static let lock = NSLock()

        // A tag or label alone isn't unique for RSA keys. Publish the fingerprint
        // only after Keychain has paired the certificate with the private key.
        // SecItemAdd on this single service/account also arbitrates across processes.
        var index: [CFString: Any] {
            [kSecClass: kSecClassGenericPassword, kSecUseDataProtectionKeychain: true,
             kSecAttrService: namespace, kSecAttrAccount: "active-certificate-sha256"]
        }

        func query(_ itemClass: CFString, fingerprint: Data) -> [CFString: Any] {
            [kSecClass: itemClass, kSecUseDataProtectionKeychain: true,
             kSecAttrLabel: namespace + "." + fingerprint.base64EncodedString()]
        }

        func loadOrCreate() throws -> AuroraClientIdentity {
            Self.lock.lock()
            defer { Self.lock.unlock() }
            if let existing = try load() { return existing }

            let key = try ClientCertificate.makeKey()
            let der = try ClientCertificate.makeDER(for: key)
            guard let certificate = SecCertificateCreateWithData(nil, der as CFData) else {
                throw securityError(errSecDecode)
            }
            let fingerprint = Data(SHA256.hash(data: der))
            let keyQuery = query(kSecClassKey, fingerprint: fingerprint)
            let certQuery = query(kSecClassCertificate, fingerprint: fingerprint)
            try checkStatus(add(key, to: keyQuery))
            var savedCertificate = false
            var published = false
            defer {
                // Never delete another writer's identity or replace an unreadable one.
                if !published {
                    if savedCertificate { SecItemDelete(certQuery as CFDictionary) }
                    SecItemDelete(keyQuery as CFDictionary)
                }
            }
            try checkStatus(add(certificate, to: certQuery))
            savedCertificate = true
            let candidate = try resolve(fingerprint)
            var marker = index
            marker[kSecAttrAccessible] = kSecAttrAccessibleWhenUnlockedThisDeviceOnly
            marker[kSecValueData] = fingerprint
            let status = SecItemAdd(marker as CFDictionary, nil)
            if status == errSecDuplicateItem {
                guard let winner = try load() else { throw securityError(errSecItemNotFound) }
                return winner
            }
            try checkStatus(status)
            published = true
            return candidate
        }

        private func add(_ ref: CFTypeRef, to query: [CFString: Any]) -> OSStatus {
            var item = query
            item[kSecValueRef] = ref
            item[kSecAttrAccessible] = kSecAttrAccessibleWhenUnlockedThisDeviceOnly
            return SecItemAdd(item as CFDictionary, nil)
        }

        fileprivate func load(context: LAContext? = nil) throws -> AuroraClientIdentity? {
            var lookup = index
            if let context { lookup[kSecUseAuthenticationContext] = context }
            lookup[kSecReturnData] = true
            var result: CFTypeRef?
            let status = SecItemCopyMatching(lookup as CFDictionary, &result)
            if status == errSecItemNotFound { return nil }
            try checkStatus(status)
            guard let fingerprint = result as? Data, fingerprint.count == 32 else {
                throw securityError(errSecDecode)
            }
            return try resolve(fingerprint, context: context)
        }

        private func resolve(_ fingerprint: Data, context: LAContext? = nil) throws -> AuroraClientIdentity {
            var lookup = query(kSecClassIdentity, fingerprint: fingerprint)
            if let context { lookup[kSecUseAuthenticationContext] = context }
            lookup[kSecReturnRef] = true
            var result: CFTypeRef?
            try checkStatus(SecItemCopyMatching(lookup as CFDictionary, &result))
            guard let result, CFGetTypeID(result) == SecIdentityGetTypeID() else {
                throw securityError(errSecDecode)
            }
            let identity = result as! SecIdentity
            var certificate: SecCertificate?
            try checkStatus(SecIdentityCopyCertificate(identity, &certificate))
            guard let certificate else { throw securityError(errSecDecode) }
            let der = SecCertificateCopyData(certificate) as Data
            guard der.count <= 4096, Data(SHA256.hash(data: der)) == fingerprint else {
                throw securityError(errSecDecode)
            }
            return AuroraClientIdentity(identity: identity, certificateDER: der)
        }
    }

    // Match Android's minimal self-signed X.509 v3 profile. Only DER framing
    // is assembled here. Security generates the key, signs, and parses the cert.
    enum ClientCertificate {
        static func makeKey() throws -> SecKey {
            let attributes: [CFString: Any] = [
                kSecAttrKeyType: kSecAttrKeyTypeRSA, kSecAttrKeySizeInBits: 2048
            ]
            var error: Unmanaged<CFError>?
            guard let key = SecKeyCreateRandomKey(attributes as CFDictionary, &error) else {
                if let error { throw error.takeRetainedValue() }
                throw securityError(errSecAuthFailed)
            }
            return key
        }

        static func makeDER(for key: SecKey, now: Date = Date()) throws -> Data {
            guard let publicKey = SecKeyCopyPublicKey(key) else { throw securityError(errSecDecode) }
            var error: Unmanaged<CFError>?
            guard let rsa = SecKeyCopyExternalRepresentation(publicKey, &error) else {
                if let error { throw error.takeRetainedValue() }
                throw securityError(errSecDecode)
            }
            var serial = Data(count: 16)
            try checkStatus(serial.withUnsafeMutableBytes { bytes in
                SecRandomCopyBytes(kSecRandomDefault, bytes.count, bytes.baseAddress!)
            })
            serial[0] = (serial[0] & 0x7f) | 0x40 // positive, nonzero, minimal DER integer

            let signatureAlgorithm = algorithm(0x0b) // sha256WithRSAEncryption
            let subject = sequence(field(0x31, sequence(
                field(0x06, Data([0x55, 0x04, 0x03])),
                field(0x0c, Data("NVIDIA GameStream Client".utf8))
            )))
            let validity = sequence(time(now.addingTimeInterval(-86400)),
                                    time(now.addingTimeInterval(20 * 365 * 86400)))
            // Wrap the PKCS#1 RSA public key from SecKey in SubjectPublicKeyInfo.
            let publicKeyInfo = sequence(algorithm(0x01), bitString(rsa as Data))
            let tbs = sequence(field(0xa0, field(0x02, Data([2]))), field(0x02, serial),
                               signatureAlgorithm, subject, validity, subject, publicKeyInfo)
            let signature = try AuroraClientIdentity.sign(tbs, with: key)
            return sequence(tbs, signatureAlgorithm, bitString(signature))
        }

        private static func algorithm(_ id: UInt8) -> Data {
            let oid = Data([0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, id])
            return sequence(field(0x06, oid), field(0x05, Data()))
        }

        private static func time(_ date: Date) -> Data {
            let formatter = DateFormatter()
            formatter.locale = Locale(identifier: "en_US_POSIX")
            formatter.calendar = Calendar(identifier: .gregorian)
            formatter.timeZone = TimeZone(secondsFromGMT: 0)
            formatter.dateFormat = "yyyyMMddHHmmss'Z'"
            let stamp = formatter.string(from: date)
            if stamp.prefix(4) >= "2050" { return field(0x18, Data(stamp.utf8)) }
            return field(0x17, Data(stamp.utf8.dropFirst(2)))
        }

        private static func sequence(_ elements: Data...) -> Data {
            field(0x30, elements.reduce(into: Data()) { $0.append($1) })
        }

        private static func bitString(_ bytes: Data) -> Data {
            field(0x03, Data([0]) + bytes)
        }

        private static func field(_ tag: UInt8, _ bytes: Data) -> Data {
            let size = bytes.count
            var header = Data([tag])
            if size < 128 {
                header.append(UInt8(size))
            } else if size < 256 {
                header.append(contentsOf: [0x81, UInt8(size)])
            } else {
                header.append(contentsOf: [0x82, UInt8(size >> 8), UInt8(truncatingIfNeeded: size)])
            }
            return header + bytes
        }
    }
}

private func securityError(_ status: OSStatus) -> NSError {
    let reason: String
    switch status {
    case errSecMissingEntitlement: reason = "应用签名缺少钥匙串访问权限"
    case errSecInteractionNotAllowed: reason = "当前无法访问受保护的钥匙串"
    case errSecItemNotFound: reason = "已登记的客户端证书或私钥缺失"
    case errSecDecode: reason = "客户端证书或密钥数据无效"
    default: reason = (SecCopyErrorMessageString(status, nil) as String?) ?? "钥匙串或签名操作失败"
    }
    return NSError(domain: NSOSStatusErrorDomain, code: Int(status),
                   userInfo: [NSLocalizedDescriptionKey: "Aurora mTLS \(reason)（\(status)）"])
}

private func checkStatus(_ status: OSStatus) throws {
    guard status == errSecSuccess else { throw securityError(status) }
}
