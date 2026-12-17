// SPDX-License-Identifier: GPL-3.0-only
import CryptoKit
import Foundation
import Security
import XCTest
@testable import AuroraMobileKit

final class AuroraClientIdentityTests: XCTestCase {
    typealias Store = AuroraClientIdentity.Store

    private func transcript(for der: Data) throws -> Data {
        let challenge = Data((0..<96).map { UInt8($0) })
        let hash = Data(SHA256.hash(data: der))
        let message = try XCTUnwrap(AuroraNativeBridge.shared.buildClientProofTranscript(
            challenge96: challenge, clientCertSha256: hash
        ))
        XCTAssertEqual(message.count, 150)
        XCTAssertEqual(message, Data("aurora-client-proof/1\0".utf8) + challenge + hash)
        return message
    }

    private func verify(_ signature: Data, message: Data, certificate: SecCertificate) throws {
        let key = try XCTUnwrap(SecCertificateCopyKey(certificate))
        XCTAssertEqual(SecKeyGetBlockSize(key), 256)
        XCTAssertEqual(signature.count, 256)
        // Verify the digest independently to detect double hashing and wrong padding.
        let digest = Data(SHA256.hash(data: message))
        XCTAssertTrue(SecKeyVerifySignature(key, .rsaSignatureDigestPKCS1v15SHA256,
                                            digest as CFData, signature as CFData, nil))
        for offset in [0, 21, 22, 54, 86, 118] {
            var changed = message
            changed[offset] ^= 1
            XCTAssertFalse(SecKeyVerifySignature(key, .rsaSignatureMessagePKCS1v15SHA256,
                                                 changed as CFData, signature as CFData, nil))
        }
    }

    // No Keychain entitlement needed. Cover both sides of the 2050 time encoding change.
    func testGameStreamCertificateAndNativeClientProof() throws {
        let key = try AuroraClientIdentity.ClientCertificate.makeKey()
        for year in [2026, 2035] {
            let now = try XCTUnwrap(Calendar(identifier: .gregorian).date(
                from: DateComponents(year: year, month: 6, day: 1)
            ))
            let der = try AuroraClientIdentity.ClientCertificate.makeDER(for: key, now: now)
            XCTAssertLessThanOrEqual(der.count, 4096)
            let certificate = try XCTUnwrap(SecCertificateCreateWithData(nil, der as CFData))
            XCTAssertEqual(SecCertificateCopyData(certificate) as Data, der)
            var cn: CFString?
            XCTAssertEqual(SecCertificateCopyCommonName(certificate, &cn), errSecSuccess)
            XCTAssertEqual(cn as String?, "NVIDIA GameStream Client")
            let message = try transcript(for: der)
            try verify(AuroraClientIdentity.sign(message, with: key),
                       message: message, certificate: certificate)
        }
    }

    func testConcurrentProvisioningReloadAndMissingKey() async throws {
        let store = Store(namespace: "aurora.tests.transport." + UUID().uuidString)
        defer { removeTestItems(store) }
        let identities: [AuroraClientIdentity]
        do {
            identities = try await withThrowingTaskGroup(of: AuroraClientIdentity.self) { group in
                for _ in 0..<8 {
                    group.addTask { try store.loadOrCreate() }
                }
                var values: [AuroraClientIdentity] = []
                for try await item in group { values.append(item) }
                return values
            }
        } catch let error as NSError where error.domain == NSOSStatusErrorDomain &&
                                            error.code == Int(errSecMissingEntitlement) {
            // Unsigned macOS SwiftPM runners cannot use the data protection Keychain.
            throw XCTSkip("Keychain explicitly denied access (\(error.code)). Requires a signed test host.")
        }
        let client = try Store(namespace: store.namespace).loadOrCreate()
        let der = client.certificateDER
        XCTAssertEqual(identities.count, 8)
        XCTAssertTrue(identities.allSatisfy { $0.certificateDER == der })
        var cert: SecCertificate?
        XCTAssertEqual(SecIdentityCopyCertificate(client.identity, &cert), errSecSuccess)
        let certificate = try XCTUnwrap(cert)
        XCTAssertEqual(SecCertificateCopyData(certificate) as Data, der)
        let message = try transcript(for: der)
        try verify(client.sign(message), message: message, certificate: certificate)

        let fingerprint = Data(SHA256.hash(data: der))
        let keyQuery = store.query(kSecClassKey, fingerprint: fingerprint)
        XCTAssertEqual(SecItemDelete(keyQuery as CFDictionary), errSecSuccess)
        XCTAssertThrowsError(try store.loadOrCreate()) { error in
            XCTAssertEqual((error as NSError).code, Int(errSecItemNotFound))
        }
    }

    private func removeTestItems(_ store: Store) {
        var query = store.index
        query[kSecReturnData] = true
        var value: CFTypeRef?
        guard SecItemCopyMatching(query as CFDictionary, &value) == errSecSuccess,
              let fingerprint = value as? Data else { return }
        for item in [kSecClassCertificate, kSecClassKey] {
            let status = SecItemDelete(store.query(item, fingerprint: fingerprint) as CFDictionary)
            XCTAssertTrue(status == errSecSuccess || status == errSecItemNotFound)
        }
        XCTAssertEqual(SecItemDelete(store.index as CFDictionary), errSecSuccess)
    }
}
