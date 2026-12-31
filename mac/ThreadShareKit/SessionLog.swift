import Foundation

/// What happened since the app started, for bug reports. It stays in memory until the person saves it.
///
/// Lines never contain the code, a network's name or keys, or anybody's address.
public final class SessionLog: @unchecked Sendable {
    private static let limit = 5000
    private let lock = NSLock()
    private var lines: [String] = []

    public init() {}

    public func add(_ line: String) {
        lock.withLock {
            if lines.count == Self.limit { lines.removeFirst(Self.limit / 10) }
            lines.append(line)
        }
    }

    /// The kind of error only: its text could name a computer.
    public func add(_ what: String, _ error: any Error) {
        add(
            "\(what): \(error is any LocalizedError ? "\(error)" : "\((error as NSError).domain) \((error as NSError).code)")"
        )
    }

    public var text: String {
        let info = Bundle.main.infoDictionary ?? [:]
        let version = info["CFBundleShortVersionString"] as? String ?? "development"
        let system = ProcessInfo.processInfo.operatingSystemVersionString
        return "Thread Share \(version) on macOS \(system)\n" + lock.withLock { lines.joined(separator: "\n") } + "\n"
    }
}
