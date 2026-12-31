import SwiftUI
import ThreadShareKit

@main
struct ThreadShareApp: App {
    @NSApplicationDelegateAdaptor private var delegate: Delegate
    @State private var model = AppModel(demo: CommandLine.arguments.contains("--demo"))

    final class Delegate: NSObject, NSApplicationDelegate {
        func applicationDidFinishLaunching(_: Notification) { Screenshots.takeIfAsked() }
        func applicationShouldTerminateAfterLastWindowClosed(_: NSApplication) -> Bool { true }
    }

    var body: some Scene {
        Window("Thread Share", id: "main") {
            MainView()
                .environment(model)
                .frame(width: 420, height: 560)
        }
        .windowResizability(.contentSize)
        .commands {
            CommandGroup(replacing: .help) {
                Button("Save Log for a Bug Report…") { model.saveLog() }
            }
        }
        Settings { SettingsView() }
    }
}

/// Draws the app's screens to PNG files for the guide: `--screenshots FOLDER`, with made-up networks only.
@MainActor
enum Screenshots {
    static func takeIfAsked() {
        let arguments = CommandLine.arguments
        guard let option = arguments.firstIndex(of: "--screenshots"), option + 1 < arguments.count else { return }
        let folder = URL(filePath: arguments[option + 1])
        let model = AppModel(demo: true)
        let waiting = SharingProgress(state: .waiting, code: "617706245", secondsLeft: 287)
        let done = SharingProgress(state: .done, code: "617706245", secondsLeft: 0)
        let screens: [(String, NSSize, AnyView)] = [
            ("networks", .init(width: 420, height: 560), AnyView(NetworkList())),
            ("code", .init(width: 420, height: 560), AnyView(CodeView(name: "ESP-BR-4760", progress: waiting))),
            ("done", .init(width: 420, height: 560), AnyView(CodeView(name: "ESP-BR-4760", progress: done))),
            ("details", .init(width: 400, height: 460), AnyView(AddDetailsSheet(row: nil))),
            ("settings", .init(width: 420, height: 270), AnyView(SettingsView())),
        ]
        for appearance in [NSAppearance.Name.aqua, .darkAqua] {
            for (name, size, view) in screens {
                let window = NSWindow(
                    contentRect: .init(origin: .init(x: -5000, y: -5000), size: size), styleMask: .borderless,
                    backing: .buffered, defer: false)
                window.appearance = NSAppearance(named: appearance)
                let host = NSHostingView(
                    rootView: view.environment(model).frame(width: size.width, height: size.height)
                        .background(.windowBackground))
                window.contentView = host
                window.orderFrontRegardless()
                RunLoop.main.run(until: .now + 0.6)
                let picture = host.bitmapImageRepForCachingDisplay(in: host.bounds)!
                host.cacheDisplay(in: host.bounds, to: picture)
                let file = folder.appending(path: "\(name)-\(appearance == .aqua ? "light" : "dark").png")
                try! picture.representation(using: .png, properties: [:])!.write(to: file)
                window.close()
            }
        }
        exit(0)
    }
}

/// The networks to show and the code being shared, if any.
@MainActor @Observable
final class AppModel {
    struct Row: Identifiable, Equatable {
        let id: String
        let name: String
        let routers: [ThreadNetwork.Router]
        let isRemembered: Bool
    }

    let finder = NetworkFinder()
    private(set) var remembered: [String: String] = [:]
    private(set) var sharing: (name: String, progress: SharingProgress)?
    var problem: String?

    private let log = SessionLog()
    private let vault = Vault()
    private let demo: Bool
    private var listening: Task<Void, Never>?

    init(demo: Bool) {
        self.demo = demo
        if demo {
            remembered = [Demo.networks[0].id: Demo.networks[0].name]
        } else {
            remembered = vault.list()
        }
    }

    var rows: [Row] {
        let nearby = demo ? Demo.networks : finder.networks
        let away = remembered.filter { id, _ in !nearby.contains { $0.id == id } }
        return nearby.map {
            Row(id: $0.id, name: $0.name, routers: $0.routers, isRemembered: remembered[$0.id] != nil)
        } + away.sorted { $0.value < $1.value }.map { Row(id: $0, name: $1, routers: [], isRemembered: true) }
    }

    func appear() {
        if !demo { finder.start() }
    }

    /// Remembers pasted details. Returns what is wrong with them, or nil.
    func add(_ hex: String, expecting row: Row?) -> String? {
        do {
            let details = try NetworkDetails(hex: hex)
            if let row, details.id != row.id {
                return "These details belong to “\(details.name)”, not to “\(row.name)”."
            }
            if !demo { try vault.save(details) }
            remembered[details.id] = details.name
            return nil
        } catch {
            return error.localizedDescription
        }
    }

    func homeAssistantAddress() async -> String {
        if demo { return "http://homeassistant.local:8123" }
        let last = UserDefaults.standard.string(forKey: "homeAssistantAddress")
        return if let last { last } else { await HomeAssistant.findNearby() ?? "" }
    }

    /// Remembers the networks Home Assistant knows. Returns what went wrong, or nil.
    func addFromHomeAssistant(
        _ address: String, expecting row: Row?, openLogin: @Sendable (URL) async -> Void
    ) async -> String? {
        do {
            let known = try await HomeAssistant(address: address).networks(openLogin: openLogin)
            UserDefaults.standard.set(address, forKey: "homeAssistantAddress")
            // Home Assistant also keeps networks that no longer exist: prefer the ones that are here.
            let here = known.filter { details in finder.networks.contains { $0.id == details.id } }
            for details in here.isEmpty ? known : here {
                try vault.save(details)
                remembered[details.id] = details.name
            }
            if let row, !known.contains(where: { $0.id == row.id }) {
                return "Home Assistant doesn't know “\(row.name)”."
            }
            log.add("Home Assistant: \(known.count) networks, \(here.count) of them nearby")
            return nil
        } catch {
            log.add("Home Assistant", error)
            return error.localizedDescription
        }
    }

    func saveLog() {
        let panel = NSSavePanel()
        panel.nameFieldStringValue = "Thread Share.log"
        panel.message = "The log has no codes, network names, keys or addresses."
        guard panel.runModal() == .OK, let file = panel.url else { return }
        attempt { try log.text.write(to: file, atomically: true, encoding: .utf8) }
    }

    func forget(_ id: String) {
        attempt {
            if !demo { try vault.forget(id) }
            remembered[id] = nil
        }
    }

    /// Opens one code at a time, however often somebody clicks.
    func share(_ row: Row) {
        guard listening == nil else { return }
        attempt {
            let details = try demo ? Demo.details : vault.details(for: row.id)
            let routers = finder.networks.map { $0.routers.map { $0.vendor ?? "?" }.sorted().joined(separator: "+") }
            log.add("sharing; border routers nearby, by network: \(routers.joined(separator: " | "))")
            let stream = try Sharing.start(
                details, routerName: row.routers.first?.name, port: SettingsView.savedPort,
                renew: SettingsView.renews, announce: !demo, log: log)
            listening = Task {
                for await progress in stream { sharing = (row.name, progress) }
            }
        }
    }

    func stopSharing() {
        listening?.cancel()
        listening = nil
        sharing = nil
    }

    private func attempt(_ work: () throws -> Void) {
        do { try work() } catch { problem = error.localizedDescription }
    }
}

/// Made-up networks for screenshots and for trying the app: `--demo`.
enum Demo {
    static let networks = [
        ThreadNetwork(
            id: "02784020fbd06377", name: "ESP-BR-4760",
            routers: [.init(name: "Living Room", vendor: "Apple"), .init(name: "Kitchen", vendor: "Apple")]),
        ThreadNetwork(
            id: "1122334455667788", name: "Upstairs", routers: [.init(name: "Hub", vendor: "OpenThread")]),
    ]
    /// The example from Espressif's article on Thread credential sharing.
    static var details: NetworkDetails {
        get throws {
            try NetworkDetails(
                hex: """
                    0e080000000000010000000300000e4a0300001535060004001fffe0020802784020fbd063770708fd2cc3b9f1fa5de9
                    0510c3d8c8cf8a427b13facf757d2bab1249030b4553502d42522d343736300102fc3004108001219ca519cdf7103bb5
                    c814fbf3200c0402a0f7f8
                    """)
        }
    }
}
