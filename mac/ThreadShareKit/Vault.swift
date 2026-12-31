import Foundation
import Security

/// Remembers network details in the Mac's Keychain, one item per network.
public struct Vault: Sendable {
    public struct Failure: LocalizedError {
        let status: OSStatus
        public var errorDescription: String? {
            let reason = SecCopyErrorMessageString(status, nil) as String? ?? "error \(status)"
            return "The Keychain refused: \(reason)"
        }
    }

    let service: String

    public init(service: String = "io.github.davidteles.thread-share") { self.service = service }

    private func query(_ more: [CFString: Any] = [:]) -> CFDictionary {
        [kSecClass: kSecClassGenericPassword, kSecAttrService: service].merging(more) { $1 } as CFDictionary
    }

    /// The remembered networks: ID and name, no keys. This never makes macOS ask for permission.
    public func list() -> [String: String] {
        var found: CFTypeRef?
        let status = SecItemCopyMatching(
            query([kSecMatchLimit: kSecMatchLimitAll, kSecReturnAttributes: true]), &found)
        guard status == errSecSuccess, let items = found as? [[CFString: Any]] else { return [:] }
        return items.reduce(into: [:]) { names, item in
            if let id = item[kSecAttrAccount] as? String { names[id] = item[kSecAttrDescription] as? String ?? id }
        }
    }

    public func details(for id: String) throws -> NetworkDetails {
        var found: CFTypeRef?
        let status = SecItemCopyMatching(query([kSecAttrAccount: id, kSecReturnData: true]), &found)
        guard status == errSecSuccess, let data = found as? Data else { throw Failure(status: status) }
        return try NetworkDetails(hex: String(decoding: data, as: UTF8.self))
    }

    /// Like `details(for:)`, and saves them again. macOS asks for the password twice when another version of the app
    /// saved them. The new copy belongs to this version, so it doesn't ask again, even after a plain "Allow".
    public func detailsMadeOurs(for id: String) throws -> NetworkDetails {
        let details = try details(for: id)
        try save(details)
        return details
    }

    public func save(_ details: NetworkDetails) throws {
        try forget(details.id)
        let status = SecItemAdd(
            query([
                kSecAttrAccount: details.id, kSecAttrLabel: "Thread network \(details.name)",
                kSecAttrDescription: details.name, kSecValueData: Data(details.hex.utf8),
            ]), nil)
        guard status == errSecSuccess else { throw Failure(status: status) }
    }

    public func forget(_ id: String) throws {
        let status = SecItemDelete(query([kSecAttrAccount: id]))
        guard status == errSecSuccess || status == errSecItemNotFound else { throw Failure(status: status) }
    }
}
