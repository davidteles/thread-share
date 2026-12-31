import CThreadShare
import Foundation

/// What to show while one code is active.
public struct SharingProgress: Sendable, Equatable {
    public enum State: Sendable, Equatable {
        case waiting, connected, handedOver, done, interrupted, expired, locked, failed

        init(_ state: share_state) {
            self =
                switch state {
                case SHARE_WAITING: .waiting
                case SHARE_CONNECTED: .connected
                case SHARE_HANDED_OVER: .handedOver
                case SHARE_DONE: .done
                case SHARE_INTERRUPTED: .interrupted
                case SHARE_EXPIRED: .expired
                case SHARE_LOCKED: .locked
                default: .failed
                }
        }
    }

    public var state: State
    public var code: String
    public var port: UInt16
    public var secondsLeft: Int
    public var wrongCodes: Int

    public init(state: State, code: String, port: UInt16 = 0, secondsLeft: Int, wrongCodes: Int = 0) {
        self.state = state
        self.code = code
        self.port = port
        self.secondsLeft = secondsLeft
        self.wrongCodes = wrongCodes
    }

    /// "123 456 789", easier to read aloud.
    public var spacedCode: String {
        stride(from: 0, to: code.count, by: 3).map { String(code.dropFirst($0).prefix(3)) }.joined(separator: " ")
    }
}

public enum Sharing {
    public struct CannotStart: LocalizedError {
        let reason: String
        public var errorDescription: String? { "Sharing can't start: \(reason)." }
    }

    public static let usualPort = UInt16(SHARE_PORT)

    /// The port in a text, if a person may use it. Ports below 1024 belong to the system.
    public static func port(from text: String) -> UInt16? {
        UInt16(text.trimmingCharacters(in: .whitespaces)).flatMap { $0 >= 1024 ? $0 : nil }
    }

    /// Makes a code and reports every change until it has been used, expires, or the caller stops listening.
    /// The usual port gives way to a free one when it's taken; any other port is used or refused.
    /// `routerName` is the name of a border router of this network, because a real one announces its code under the
    /// name it already has. With another name, SmartThings takes the network but doesn't join.
    /// `renew` hands the network out with a new version, which then spreads to all of its devices.
    public static func start(
        _ details: NetworkDetails, routerName: String? = nil, seconds: UInt32 = 0, port: UInt16 = usualPort,
        renew: Bool = false, announce: Bool = true, log: SessionLog = SessionLog()
    ) throws -> AsyncStream<SharingProgress> {
        var dataset = try NetworkDetails.read(details.hex)
        var options = share_options()
        options.seconds = seconds
        options.port = port == usualPort ? 0 : port
        options.hidden = !announce
        options.renew = renew
        let name = routerName.flatMap { strdup($0) }
        defer { free(name) }
        options.service_name = UnsafePointer(name)
        // The engine holds on to the log for as long as the C code can call this.
        options.log_context = Unmanaged.passUnretained(log).toOpaque()
        options.log = { context, line in
            guard let context, let line else { return }
            Unmanaged<SessionLog>.fromOpaque(context).takeUnretainedValue().add(String(cString: line))
        }
        var reason: UnsafePointer<CChar>?
        guard let share = share_start(&dataset, &options, &reason) else {
            throw CannotStart(reason: reason.map { String(cString: $0) } ?? "unknown reason")
        }
        let engine = Engine(share: share, log: log)
        let (stream, continuation) = AsyncStream.makeStream(of: SharingProgress.self)
        continuation.onTermination = { _ in engine.stop() }
        Thread.detachNewThread { engine.run(reportTo: continuation) }
        return stream
    }
}

/// Owns the C engine. Only its own thread touches `share`; the lock guards the wish to stop.
private final class Engine: @unchecked Sendable {
    private let share: OpaquePointer
    private let log: SessionLog
    private let lock = NSLock()
    private var stopped = false

    init(share: OpaquePointer, log: SessionLog) { (self.share, self.log) = (share, log) }

    func stop() { lock.withLock { stopped = true } }

    func run(reportTo continuation: AsyncStream<SharingProgress>.Continuation) {
        var last: SharingProgress?
        var state = SHARE_WAITING
        repeat {
            let progress = SharingProgress(
                state: .init(state), code: String(cString: share_code(share)), port: share_port(share),
                secondsLeft: Int(share_seconds_left(share)), wrongCodes: Int(share_wrong_codes(share)))
            if progress != last {
                continuation.yield(progress)
                last = progress
            }
            if share_is_over(state) { break }
            state = share_step(share, 100)
        } while !lock.withLock { stopped }
        share_stop(share)
        continuation.finish()
    }
}
