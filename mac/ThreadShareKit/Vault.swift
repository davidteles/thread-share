import CryptoKit
import Foundation
import Security

/// Remembers network details on this Mac, one file per network that only this Mac's Secure Enclave can open.
///
/// The Keychain would also keep out other programs of the same person. But it asks for the Mac's password, twice,
/// after every update of an app without a paid Apple signature. It's still used on Macs without a Secure Enclave.
public struct Vault: Sendable {
    public struct Unreadable: LocalizedError {
        public var errorDescription: String? { "The saved details can't be opened on this Mac. Add them again." }
    }

    private struct File: Codable {
        let name: String
        let key: Data  // worth nothing without this Mac's Secure Enclave
        let encapsulatedKey: Data
        let details: Data
    }

    private static let ciphersuite = HPKE.Ciphersuite.P256_SHA256_AES_GCM_256

    let folder: URL
    let keychain: Keychain

    public init(name: String = "io.github.davidteles.thread-share") {
        folder = .applicationSupportDirectory.appending(path: name)
        keychain = Keychain(service: name)
    }

    private func file(for id: String) -> URL { folder.appending(path: "\(id).json") }

    /// The remembered networks: ID and name, no keys. This never makes macOS ask for permission.
    public func list() -> [String: String] {
        let files = (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)) ?? []
        return files.reduce(into: keychain.list()) { names, url in
            guard let data = try? Data(contentsOf: url), let file = try? JSONDecoder().decode(File.self, from: data)
            else { return }
            names[url.deletingPathExtension().lastPathComponent] = file.name
        }
    }

    public func details(for id: String) throws -> NetworkDetails {
        guard let data = try? Data(contentsOf: file(for: id)) else {
            // From an earlier version of the app. macOS asks for permission one last time.
            let details = try keychain.details(for: id)
            try save(details)
            return details
        }
        do {
            let file = try JSONDecoder().decode(File.self, from: data)
            var recipient = try HPKE.Recipient(
                privateKey: SecureEnclave.P256.KeyAgreement.PrivateKey(dataRepresentation: file.key),
                ciphersuite: Self.ciphersuite, info: Data(), encapsulatedKey: file.encapsulatedKey)
            return try NetworkDetails(hex: String(decoding: recipient.open(file.details), as: UTF8.self))
        } catch {
            throw Unreadable()
        }
    }

    public func save(_ details: NetworkDetails) throws {
        guard SecureEnclave.isAvailable else { return try keychain.save(details) }
        let key = try SecureEnclave.P256.KeyAgreement.PrivateKey()
        var sender = try HPKE.Sender(recipientKey: key.publicKey, ciphersuite: Self.ciphersuite, info: Data())
        let file = try File(
            name: details.name, key: key.dataRepresentation, encapsulatedKey: sender.encapsulatedKey,
            details: sender.seal(Data(details.hex.utf8)))
        try FileManager.default.createDirectory(
            at: folder, withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700])
        try JSONEncoder().encode(file).write(to: self.file(for: details.id), options: .atomic)
        try keychain.forget(details.id)
    }

    public func forget(_ id: String) throws {
        do { try FileManager.default.removeItem(at: file(for: id)) } catch CocoaError.fileNoSuchFile {}
        try keychain.forget(id)
    }
}

/// The same in the Mac's Keychain.
struct Keychain: Sendable {
    struct Failure: LocalizedError {
        let status: OSStatus
        var errorDescription: String? {
            let reason = SecCopyErrorMessageString(status, nil) as String? ?? "error \(status)"
            return "The Keychain refused: \(reason)"
        }
    }

    let service: String

    private func query(_ more: [CFString: Any] = [:]) -> CFDictionary {
        [kSecClass: kSecClassGenericPassword, kSecAttrService: service].merging(more) { $1 } as CFDictionary
    }

    func list() -> [String: String] {
        var found: CFTypeRef?
        let status = SecItemCopyMatching(
            query([kSecMatchLimit: kSecMatchLimitAll, kSecReturnAttributes: true]), &found)
        guard status == errSecSuccess, let items = found as? [[CFString: Any]] else { return [:] }
        return items.reduce(into: [:]) { names, item in
            if let id = item[kSecAttrAccount] as? String { names[id] = item[kSecAttrDescription] as? String ?? id }
        }
    }

    func details(for id: String) throws -> NetworkDetails {
        var found: CFTypeRef?
        let status = SecItemCopyMatching(query([kSecAttrAccount: id, kSecReturnData: true]), &found)
        guard status == errSecSuccess, let data = found as? Data else { throw Failure(status: status) }
        return try NetworkDetails(hex: String(decoding: data, as: UTF8.self))
    }

    func save(_ details: NetworkDetails) throws {
        try forget(details.id)
        let status = SecItemAdd(
            query([
                kSecAttrAccount: details.id, kSecAttrLabel: "Thread network \(details.name)",
                kSecAttrDescription: details.name, kSecValueData: Data(details.hex.utf8),
            ]), nil)
        guard status == errSecSuccess else { throw Failure(status: status) }
    }

    func forget(_ id: String) throws {
        let status = SecItemDelete(query([kSecAttrAccount: id]))
        guard status == errSecSuccess || status == errSecItemNotFound else { throw Failure(status: status) }
    }
}
