import Foundation
import Network
import Observation

/// A Thread network and the border routers that announce it.
public struct ThreadNetwork: Identifiable, Sendable, Equatable {
    public struct Router: Sendable, Equatable, Hashable {
        public let name: String
        public let vendor: String?

        public init(name: String, vendor: String?) {
            self.name = name
            self.vendor = vendor
        }
    }

    public let id: String
    public let name: String
    public var routers: [Router]

    public init(id: String, name: String, routers: [Router]) {
        self.id = id
        self.name = name
        self.routers = routers
    }

    /// Puts the routers of the same network together. Entries without a network are left out.
    static func group(_ announcements: [(router: String, txt: NWTXTRecord)]) -> [ThreadNetwork] {
        var networks: [String: ThreadNetwork] = [:]
        for (router, txt) in announcements {
            guard let id = txt.data("xp"), id.count == 8, let name = txt.text("nn"), !name.isEmpty else { continue }
            networks[id.hex, default: .init(id: id.hex, name: name, routers: [])]
                .routers.append(.init(name: router, vendor: txt.text("vn")))
        }
        return networks.values
            .map { network in
                var network = network
                network.routers = Set(network.routers).sorted { $0.name < $1.name }
                return network
            }
            .sorted { ($0.name, $0.id) < ($1.name, $1.id) }
    }
}

extension NWTXTRecord {
    fileprivate func data(_ key: String) -> Data? {
        switch getEntry(for: key) {
        case .string(let text): Data(text.utf8)
        case .data(let data): data
        default: nil
        }
    }

    fileprivate func text(_ key: String) -> String? { data(key).map { String(decoding: $0, as: UTF8.self) } }
}

/// Looks for Thread border routers on the home network and keeps the list up to date.
@MainActor @Observable
public final class NetworkFinder {
    public private(set) var networks: [ThreadNetwork] = []
    /// Set when macOS doesn't let the app look, usually a missing Local Network permission.
    public private(set) var problem: String?
    private var browser: NWBrowser?

    public init() {}

    public func start() {
        guard browser == nil else { return }
        let browser = NWBrowser(for: .bonjourWithTXTRecord(type: "_meshcop._udp", domain: nil), using: .udp)
        browser.browseResultsChangedHandler = { [weak self] results, _ in
            let found = results.compactMap { result -> (router: String, txt: NWTXTRecord)? in
                guard case .service(let name, _, _, _) = result.endpoint,
                    case .bonjour(let txt) = result.metadata
                else { return nil }
                return (name, txt)
            }
            MainActor.assumeIsolated { self?.networks = ThreadNetwork.group(found) }
        }
        browser.stateUpdateHandler = { [weak self] state in
            MainActor.assumeIsolated {
                switch state {
                case .waiting, .failed:
                    self?.problem = "Allow Thread Share in System Settings → Privacy & Security → Local Network."
                default: self?.problem = nil
                }
            }
        }
        browser.start(queue: .main)
        self.browser = browser
    }
}
