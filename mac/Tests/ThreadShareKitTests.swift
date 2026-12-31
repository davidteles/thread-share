import CryptoKit
import Foundation
import Network
import Testing

@testable import ThreadShareApp
@testable import ThreadShareKit

/// The example network from Espressif's article on Thread credential sharing. Not a real home.
private let example = """
    0e080000000000010000000300000e4a0300001535060004001fffe0020802784020fbd063770708fd2cc3b9f1fa5de9
    0510c3d8c8cf8a427b13facf757d2bab1249030b4553502d42522d343736300102fc3004108001219ca519cdf7103bb5
    c814fbf3200c0402a0f7f8
    """

@Test func readsNetworkDetails() throws {
    let details = try NetworkDetails(hex: example)
    #expect(details.id == "02784020fbd06377")
    #expect(details.name == "ESP-BR-4760")
    #expect(details.channel == 14)
}

@Test(arguments: ["", "hello", "0e08", String(example.dropLast(2))])
func refusesBadDetailsWithoutRepeatingThem(text: String) {
    let error = #expect(throws: NetworkDetails.Unusable.self) { try NetworkDetails(hex: text) }
    #expect(error?.localizedDescription.contains("can't be used") == true)
    #expect(text.isEmpty || error?.localizedDescription.contains(text.prefix(12)) == false)
}

private func announcement(_ name: String?, _ id: [UInt8]?, vendor: String = "Apple") -> NWTXTRecord {
    var txt = NWTXTRecord()
    if let name { txt["nn"] = name }
    if let id { txt.setEntry(.data(Data(id)), for: "xp") }
    txt["vn"] = vendor
    return txt
}

@Test func putsRoutersOfOneNetworkTogether() {
    let home: [UInt8] = [0x02, 0x78, 0x40, 0x20, 0xfb, 0xd0, 0x63, 0x77]
    let networks = ThreadNetwork.group([
        ("Kitchen", announcement("Home", home)),
        ("Hub", announcement("Other", [1, 2, 3, 4, 5, 6, 7, 8], vendor: "Samsung")),
        ("Bedroom", announcement("Home", home)),
        ("Bedroom", announcement("Home", home)),  // the same router seen on Wi-Fi and Ethernet
        ("Not set up", announcement(nil, nil)),
        ("Damaged", announcement("Home", [1, 2])),
    ])
    #expect(networks.map(\.name) == ["Home", "Other"])
    #expect(networks[0].id == "02784020fbd06377")
    #expect(networks[0].routers.map(\.name) == ["Bedroom", "Kitchen"])
    #expect(networks[1].routers == [.init(name: "Hub", vendor: "Samsung")])
}

@Test func readsAnIDThatHappensToBeText() {
    // Bonjour hands over bytes that look like text as text.
    let networks = ThreadNetwork.group([("Kitchen", announcement("Home", Array("ABCDEFGH".utf8)))])
    #expect(networks.map(\.id) == ["4142434445464748"])
}

private func testVault() -> Vault { Vault(name: "io.github.davidteles.thread-share.tests.\(UUID())") }

@Test func remembersAndForgetsDetails() throws {
    let vault = testVault()
    let details = try NetworkDetails(hex: example)
    defer { try? FileManager.default.removeItem(at: vault.folder) }
    #expect(vault.list().isEmpty)
    try vault.save(details)
    try vault.save(details)  // replaces, no error
    #expect(vault.list() == [details.id: "ESP-BR-4760"])
    #expect(try vault.details(for: details.id) == details)
    try vault.forget(details.id)
    #expect(vault.list().isEmpty)
    #expect(throws: Keychain.Failure.self) { try vault.details(for: details.id) }
}

@Test func remembersInTheKeychainWithoutASecureEnclave() throws {
    let keychain = testVault().keychain
    let details = try NetworkDetails(hex: example)
    defer { try? keychain.forget(details.id) }
    try keychain.save(details)
    try keychain.save(details)
    #expect(keychain.list() == [details.id: "ESP-BR-4760"])
    #expect(try keychain.details(for: details.id) == details)
    try keychain.forget(details.id)
    #expect(keychain.list().isEmpty)
}

@Test(.enabled(if: SecureEnclave.isAvailable)) func takesDetailsOutOfTheKeychain() throws {
    let vault = testVault()
    let details = try NetworkDetails(hex: example)
    defer { try? FileManager.default.removeItem(at: vault.folder) }
    try vault.keychain.save(details)
    #expect(vault.list() == [details.id: "ESP-BR-4760"])
    #expect(try vault.details(for: details.id) == details)
    #expect(vault.keychain.list().isEmpty)
    #expect(vault.list() == [details.id: "ESP-BR-4760"])
    #expect(try vault.details(for: details.id) == details)
}

@Test(.enabled(if: SecureEnclave.isAvailable)) func keepsDetailsUnreadableForOthers() throws {
    let vault = testVault()
    let details = try NetworkDetails(hex: example)
    defer { try? FileManager.default.removeItem(at: vault.folder) }
    try vault.save(details)
    let file = vault.folder.appending(path: "\(details.id).json")
    let text = try String(contentsOf: file, encoding: .utf8)
    let inBase64 = String(Data(details.hex.utf8).base64EncodedString().prefix(40))
    for secret in ["c3d8c8cf", inBase64] { #expect(!text.contains(secret)) }
    let permissions = try FileManager.default.attributesOfItem(atPath: vault.folder.path)[.posixPermissions] as? Int
    #expect(permissions == 0o700)
    // From another Mac, or damaged: the key in the file means nothing to this Secure Enclave.
    var saved = try #require(JSONSerialization.jsonObject(with: Data(text.utf8)) as? [String: String])
    saved["key"] = Data(repeating: 7, count: 280).base64EncodedString()
    try JSONSerialization.data(withJSONObject: saved).write(to: file)
    #expect(vault.list() == [details.id: "ESP-BR-4760"])
    #expect(throws: Vault.Unreadable.self) { try vault.details(for: details.id) }
}

/// Uses a code with the test receiver that the Makefile builds.
private func fetch(port: UInt16, code: String) async throws -> Int32 {
    let process = Process()
    let input = Pipe()
    process.executableURL = URL(filePath: "build/thread-fetch")
    process.arguments = ["127.0.0.1", "\(port)"]
    process.standardInput = input
    process.standardOutput = FileHandle.nullDevice
    process.standardError = FileHandle.nullDevice
    try input.fileHandleForWriting.write(contentsOf: Data("\(code)\n".utf8))
    try input.fileHandleForWriting.close()
    return try await withCheckedThrowingContinuation { continuation in
        process.terminationHandler = { continuation.resume(returning: $0.terminationStatus) }
        do { try process.run() } catch { continuation.resume(throwing: error) }
    }
}

@Test(.timeLimit(.minutes(1))) func sharesWithAnotherProgram() async throws {
    var states: [SharingProgress.State] = []
    for await progress in try Sharing.start(NetworkDetails(hex: example), announce: false) {
        if states.isEmpty {
            #expect(progress.secondsLeft > 290)
            #expect(progress.spacedCode.count == 11)
            #expect(try await fetch(port: progress.port, code: "000000000") != 0)
            #expect(try await fetch(port: progress.port, code: progress.code) == 0)
        }
        if states.last != progress.state { states.append(progress.state) }
    }
    #expect(states == [.waiting, .connected, .handedOver, .done])
}

/// With any other name, SmartThings takes the network but its border router stays where it is.
@Test(.timeLimit(.minutes(1))) func announcesTheCodeAsTheBorderRouter() async throws {
    let router = "Test Router \(UUID().uuidString.prefix(8))"
    let (names, continuation) = AsyncStream.makeStream(of: String.self)
    let browser = NWBrowser(for: .bonjour(type: "_meshcop-e._udp", domain: nil), using: .udp)
    browser.browseResultsChangedHandler = { results, _ in
        for case .service(let name, _, _, _) in results.map(\.endpoint) { continuation.yield(name) }
    }
    browser.start(queue: .main)
    defer { browser.cancel() }
    let stream = try Sharing.start(NetworkDetails(hex: example), routerName: router)
    let sharing = Task { for await _ in stream {} }
    defer { sharing.cancel() }
    #expect(await names.first { $0 == router } == router)
}

@Test(.timeLimit(.minutes(1))) func logsWithoutSecrets() async throws {
    let log = SessionLog()
    var code = ""
    for await progress in try Sharing.start(NetworkDetails(hex: example), announce: false, log: log) {
        if code.isEmpty {
            code = progress.code
            #expect(try await fetch(port: progress.port, code: code) == 0)
        }
    }
    log.add("Home Assistant", URLError(.cannotFindHost, userInfo: [NSURLErrorFailingURLStringErrorKey: "http://home"]))
    #expect(log.text.hasPrefix("Thread Share "))
    #expect(log.text.contains("the code is right"))
    #expect(log.text.contains("NSURLErrorDomain -1003"))
    for secret in [code, "ESP-BR-4760", "c3d8c8cf", "127.0.0.1", "http://home"] {
        #expect(!log.text.contains(secret))
    }
}

/// A second click must not open a second code.
@MainActor @Test(.timeLimit(.minutes(1))) func clickingShareTwiceOpensOneCode() async throws {
    let model = AppModel(demo: true)
    let row = try #require(model.rows.first { $0.isRemembered })
    model.share(row)
    model.share(row)
    defer { model.stopSharing() }
    var codes: Set<String> = []
    for _ in 0..<30 {
        if let sharing = model.sharing { codes.insert(sharing.progress.code) }
        try await Task.sleep(for: .milliseconds(100))
    }
    #expect(codes.count == 1)
}

@Test(arguments: [
    ("46500", 46500), (" 1024 ", 1024), ("65535", 65535), ("1023", nil), ("65536", nil), ("", nil), ("a", nil),
])
func acceptsOnlyPortsThatWork(text: String, port: UInt16?) {
    #expect(Sharing.port(from: text) == port)
}

@Test(.timeLimit(.minutes(1))) func usesTheChosenPortOrSaysThatItIsTaken() async throws {
    let details = try NetworkDetails(hex: example)
    let port = UInt16.random(in: 20000..<30000)
    let stream = try Sharing.start(details, port: port, announce: false)
    let sharing = Task { for await _ in stream {} }
    defer { sharing.cancel() }
    let error = #expect(throws: Sharing.CannotStart.self) {
        try Sharing.start(details, port: port, announce: false)
    }
    #expect(error?.localizedDescription == "Sharing can't start: that port is in use.")
}

@Test func keepsTheNewestLogLines() {
    let log = SessionLog()
    for line in 1...6000 { log.add("line \(line).") }
    #expect(log.text.contains("line 6000."))
    #expect(!log.text.contains("line 1."))
}

@Test(.timeLimit(.minutes(1))) func stopsWhenNobodyListens() async throws {
    var port: UInt16 = 0
    var code = ""
    for await progress in try Sharing.start(NetworkDetails(hex: example), announce: false) {
        (port, code) = (progress.port, progress.code)
        break
    }
    try await Task.sleep(for: .milliseconds(500))
    #expect(try await fetch(port: port, code: code) != 0)
}

@Test func spacesTheCode() {
    #expect(SharingProgress(state: .waiting, code: "123456789", secondsLeft: 1).spacedCode == "123 456 789")
}

/// Runs tests/fake_home_assistant.py while `work` talks to it.
private func withHomeAssistant(_ mode: String, _ work: (String) async throws -> Void) async throws {
    let process = Process()
    let output = Pipe()
    process.executableURL = URL(filePath: "/usr/bin/env")
    process.arguments = ["uv", "run", "--quiet", "--no-project", "tests/fake_home_assistant.py", mode]
    process.standardOutput = output
    try process.run()
    defer { process.terminate() }
    var lines = output.fileHandleForReading.bytes.lines.makeAsyncIterator()
    let address = try await lines.next()
    try await work(#require(address))
}

/// How many logins the stand-in still counts as signed in.
private func openSessions(_ address: String) async throws -> String {
    let (data, _) = try await URLSession.shared.data(from: URL(string: "\(address)/sessions")!)
    return String(decoding: data, as: UTF8.self)
}

/// Follows the login page's redirect like a browser does.
private let browser: @Sendable (URL) async -> Void = { url in
    _ = try? await URLSession.shared.data(from: url)
}

@Test(.timeLimit(.minutes(1))) func getsNetworksFromHomeAssistantAndSignsOut() async throws {
    try await withHomeAssistant("allow") { address in
        let networks = try await HomeAssistant(address: " \(address)/lovelace/0 ").networks(openLogin: browser)
        #expect(networks.map(\.name) == ["ESP-BR-4760"])
        let expected = try NetworkDetails(hex: example)
        #expect(networks.first == expected)
        #expect(try await openSessions(address) == "0")
    }
}

@Test(
    .timeLimit(.minutes(1)),
    arguments: [
        ("deny", HomeAssistant.Problem.refused), ("not-admin", .notAnAdministrator), ("empty", .noNetworks),
    ])
func explainsWhatHomeAssistantRefused(mode: String, problem: HomeAssistant.Problem) async throws {
    try await withHomeAssistant(mode) { address in
        let homeAssistant = try HomeAssistant(address: address)
        await #expect(throws: problem) { try await homeAssistant.networks(openLogin: browser) }
        #expect(try await openSessions(address) == "0")
    }
}

@Test(.timeLimit(.minutes(1))) func ignoresALoginItDidNotAskFor() async throws {
    try await withHomeAssistant("allow") { address in
        let networks = try await HomeAssistant(address: address).networks { url in
            let query = URLComponents(url: url, resolvingAgainstBaseURL: false)!.queryItems!
            let back = query.first { $0.name == "redirect_uri" }!.value!
            _ = try? await URLSession.shared.data(from: URL(string: "\(back)?code=stolen&state=guess")!)
            await browser(url)
        }
        #expect(networks.count == 1)
    }
}

@Test(arguments: ["", "  ", "ftp://home", "http://"]) func refusesBadAddresses(address: String) {
    #expect(throws: HomeAssistant.Problem.badAddress) { _ = try HomeAssistant(address: address) }
}

/// Only with tests/real_home_assistant.py, which starts one and sets these variables.
@Test(
    .enabled(if: ProcessInfo.processInfo.environment["REAL_HOME_ASSISTANT"] != nil), .timeLimit(.minutes(1))
)
func getsNetworksFromARealHomeAssistant() async throws {
    let environment = ProcessInfo.processInfo.environment
    let address = try #require(environment["REAL_HOME_ASSISTANT"])
    let password = try #require(environment["REAL_HOME_ASSISTANT_PASSWORD"])

    /// Does what the login page does when someone types their name and password.
    @Sendable func logIn(_ url: URL) async {
        let query = URLComponents(url: url, resolvingAgainstBaseURL: false)!.queryItems!
        func value(_ name: String) -> String { query.first { $0.name == name }!.value! }
        func post(_ path: String, _ body: [String: Any]) async -> [String: Any] {
            var request = URLRequest(url: URL(string: address + path)!)
            request.httpMethod = "POST"
            request.httpBody = try? JSONSerialization.data(withJSONObject: body)
            guard let (data, _) = try? await URLSession.shared.data(for: request) else { return [:] }
            return (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] ?? [:]
        }
        let flow = await post(
            "/auth/login_flow",
            [
                "client_id": value("client_id"), "redirect_uri": value("redirect_uri"),
                "handler": ["homeassistant", NSNull()],
            ])
        let result = await post(
            "/auth/login_flow/\(flow["flow_id"] ?? "")",
            ["client_id": value("client_id"), "username": "test", "password": password])
        var back = URLComponents(string: value("redirect_uri"))!
        back.queryItems = [
            .init(name: "code", value: result["result"] as? String), .init(name: "state", value: value("state")),
        ]
        await browser(back.url!)
    }

    let networks = try await HomeAssistant(address: address).networks(openLogin: logIn)
    #expect(networks.map(\.name) == ["ESP-BR-4760"])
    let expected = try NetworkDetails(hex: example)
    #expect(networks.first == expected)
}
