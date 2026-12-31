import CThreadShare
import Foundation

/// What to show while one code is active.
public struct SharingProgress: Sendable, Equatable {
    public enum State: Sendable, Equatable {
        case waiting, connected, done, interrupted, expired, locked, failed

        init(_ state: share_state) {
            self =
                switch state {
                case SHARE_WAITING: .waiting
                case SHARE_CONNECTED: .connected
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

    /// Makes a code and reports every change until it has been used, expires, or the caller stops listening.
    ///
    /// A border router announces its code under the name it already has on the network, and other apps look for
    /// that name. So `routerName` should be the name of a border router of this network.
    public static func start(
        _ details: NetworkDetails, routerName: String? = nil, seconds: UInt32 = 0, announce: Bool = true,
        log: SessionLog = SessionLog()
    ) throws -> AsyncStream<SharingProgress> {
        var dataset = try NetworkDetails.read(details.hex)
        var options = share_options()
        options.seconds = seconds
        options.hidden = !announce
        // The engine holds on to the log for as long as the C code can call this.
        options.log_context = Unmanaged.passUnretained(log).toOpaque()
        options.log = { context, line in
            guard let context, let line else { return }
            Unmanaged<SessionLog>.fromOpaque(context).takeUnretainedValue().add(String(cString: line))
        }
        var reason: UnsafePointer<CChar>?
        let name = routerName.flatMap { strdup($0) }
        defer { free(name) }
        options.service_name = UnsafePointer(name)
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
