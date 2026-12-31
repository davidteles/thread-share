import CThreadShare
import Foundation

/// Everything needed to join a Thread network, keys included. Never print or log it.
public struct NetworkDetails: Sendable, Equatable {
    public struct Unusable: LocalizedError, Equatable {
        let reason: String
        public var errorDescription: String? { "These details can't be used: \(reason)." }
    }

    let hex: String
    /// The network's extended PAN ID, which routers announce too.
    public let id: String
    public let name: String
    public let channel: Int

    /// Reads the "active dataset", a long line of letters and digits.
    public init(hex: String) throws {
        self.hex = hex.filter { !$0.isWhitespace }
        var dataset = try Self.read(self.hex)
        id = withUnsafeBytes(of: &dataset.bytes) { bytes in
            var size = 0
            let start = bytes.bindMemory(to: UInt8.self).baseAddress
            let value = tlv_find(start, dataset.len, UInt8(TLV_EXT_PAN_ID.rawValue), &size)
            return Data(bytes: value!, count: size).hex  // the engine already checked it is there
        }
        var text = [CChar](repeating: 0, count: 17)
        dataset_name(&dataset, &text, text.count)
        name = String(decoding: text.prefix { $0 != 0 }.map(UInt8.init(bitPattern:)), as: UTF8.self)
        channel = Int(dataset_channel(&dataset))
    }

    static func read(_ hex: String) throws -> dataset {
        var dataset = dataset()
        var reason: UnsafePointer<CChar>?
        guard dataset_from_hex(&dataset, hex, &reason) else {
            throw Unusable(reason: reason.map { String(cString: $0) } ?? "unknown reason")
        }
        return dataset
    }
}

extension Data {
    var hex: String { map { String(format: "%02x", $0) }.joined() }
}
