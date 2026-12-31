import Foundation
import Network

/// Reads the Thread networks Home Assistant knows, after the person allows it in their browser.
///
/// Home Assistant stores the details of networks made by Apple or Google hubs, but doesn't show them.
/// The app never sees a password, and it signs itself out as soon as it has the networks.
public struct HomeAssistant: Sendable {
    public enum Problem: LocalizedError, Equatable {
        case badAddress, refused, notAnAdministrator, noNetworks, unexpectedAnswer

        public var errorDescription: String? {
            switch self {
            case .badAddress: "This isn't a web address, such as http://homeassistant.local:8123."
            case .refused: "Home Assistant didn't allow it. Try again."
            case .notAnAdministrator: "Log in with a Home Assistant administrator to read the Thread networks."
            case .noNetworks: "Home Assistant doesn't know any Thread network yet."
            case .unexpectedAnswer: "This address didn't answer like Home Assistant."
            }
        }
    }

    private let base: URL
    private static var decoder: JSONDecoder {
        let decoder = JSONDecoder()
        decoder.keyDecodingStrategy = .convertFromSnakeCase
        return decoder
    }

    public init(address: String) throws {
        let text = address.trimmingCharacters(in: .whitespacesAndNewlines)
        guard var parts = URLComponents(string: text.contains("://") ? text : "http://\(text)"),
            ["http", "https"].contains(parts.scheme), parts.host?.isEmpty == false
        else { throw Problem.badAddress }
        (parts.path, parts.query, parts.fragment) = ("", nil, nil)
        guard let url = parts.url else { throw Problem.badAddress }
        base = url
    }

    /// The address of a Home Assistant on the home network, if it announces itself.
    public static func findNearby() async -> String? {
        let browser = NWBrowser(for: .bonjourWithTXTRecord(type: "_home-assistant._tcp", domain: nil), using: .tcp)
        let (addresses, continuation) = AsyncStream.makeStream(of: String.self)
        browser.browseResultsChangedHandler = { results, _ in
            for case .bonjour(let txt) in results.map(\.metadata) {
                for key in ["internal_url", "base_url"] {
                    if let address = txt[key], !address.isEmpty { continuation.yield(address) }
                }
            }
        }
        browser.start(queue: .main)
        defer { browser.cancel() }
        let timeout = Task {
            try await Task.sleep(for: .seconds(3))
            continuation.finish()
        }
        defer { timeout.cancel() }
        return await addresses.first { _ in true }
    }

    /// `openLogin` shows the login page, normally in the person's browser.
    public func networks(openLogin: @Sendable (URL) async -> Void) async throws -> [NetworkDetails] {
        let callback = try await LoginCallback()
        defer { callback.stop() }
        let client = callback.address
        var login = URLComponents(url: base.appending(path: "auth/authorize"), resolvingAgainstBaseURL: false)!
        login.queryItems = [
            .init(name: "response_type", value: "code"),
            .init(name: "client_id", value: client),
            .init(name: "redirect_uri", value: client + "done"),
            .init(name: "state", value: callback.state),
        ]
        await openLogin(login.url!)

        let tokens: Tokens = try await post(
            "auth/token",
            ["grant_type": "authorization_code", "code": callback.code(), "client_id": client])
        do {
            let found = try await readNetworks(tokens.accessToken)
            await signOut(tokens)
            return found
        } catch {
            await signOut(tokens)
            throw error
        }
    }

    private struct Tokens: Decodable { let accessToken, refreshToken: String }

    private func send(_ path: String, _ form: [String: String]) async throws -> (Data, URLResponse) {
        var request = URLRequest(url: base.appending(path: path), timeoutInterval: 15)
        var body = URLComponents()
        body.queryItems = form.map { URLQueryItem(name: $0, value: $1) }
        request.httpMethod = "POST"
        request.httpBody = body.percentEncodedQuery.map { Data($0.replacing("+", with: "%2B").utf8) }
        request.setValue("application/x-www-form-urlencoded", forHTTPHeaderField: "Content-Type")
        return try await URLSession.shared.data(for: request)
    }

    private func post<Answer: Decodable>(_ path: String, _ form: [String: String]) async throws -> Answer {
        let (data, response) = try await send(path, form)
        guard (response as? HTTPURLResponse)?.statusCode == 200 else { throw Problem.refused }
        guard let answer = try? Self.decoder.decode(Answer.self, from: data) else { throw Problem.unexpectedAnswer }
        return answer
    }

    private func signOut(_ tokens: Tokens) async {
        _ = try? await send("auth/revoke", ["token": tokens.refreshToken])
    }

    private struct Message: Decodable {
        struct Result: Decodable {
            struct Dataset: Decodable { let datasetId: String }
            let datasets: [Dataset]?
            let tlv: String?
        }
        struct Failure: Decodable { let code: String }
        let type: String
        let result: Result?
        let error: Failure?
    }

    private func readNetworks(_ token: String) async throws -> [NetworkDetails] {
        var address = URLComponents(url: base.appending(path: "api/websocket"), resolvingAgainstBaseURL: false)!
        address.scheme = address.scheme == "https" ? "wss" : "ws"
        let socket = URLSession.shared.webSocketTask(with: address.url!)
        socket.resume()
        defer { socket.cancel(with: .normalClosure, reason: nil) }

        func ask(_ question: [String: Any]) async throws -> Message {
            let data = try JSONSerialization.data(withJSONObject: question)
            try await socket.send(.string(String(decoding: data, as: UTF8.self)))
            return try await next()
        }
        func next() async throws -> Message {
            guard case .string(let text) = try await socket.receive(),
                let message = try? Self.decoder.decode(Message.self, from: Data(text.utf8))
            else { throw Problem.unexpectedAnswer }
            if message.error?.code == "unauthorized" { throw Problem.notAnAdministrator }
            return message
        }

        guard try await next().type == "auth_required" else { throw Problem.unexpectedAnswer }
        guard try await ask(["type": "auth", "access_token": token]).type == "auth_ok" else { throw Problem.refused }
        guard let list = try await ask(["id": 1, "type": "thread/list_datasets"]).result?.datasets else {
            throw Problem.unexpectedAnswer
        }
        var found: [NetworkDetails] = []
        for (index, dataset) in list.enumerated() {
            let answer = try await ask([
                "id": index + 2, "type": "thread/get_dataset_tlv", "dataset_id": dataset.datasetId,
            ])
            // Home Assistant may hold incomplete networks; those can't be shared.
            if let hex = answer.result?.tlv, let details = try? NetworkDetails(hex: hex) { found.append(details) }
        }
        guard !found.isEmpty else { throw Problem.noNetworks }
        return found
    }
}

/// A one-page web server on this Mac only, where the browser comes back to after the login.
private final class LoginCallback: Sendable {
    let state = UUID().uuidString
    let address: String
    private let listener: NWListener
    private let results: AsyncStream<String?>

    init() async throws {
        let parameters = NWParameters.tcp
        parameters.requiredLocalEndpoint = .hostPort(host: "127.0.0.1", port: .any)
        let listener = try NWListener(using: parameters)
        let (results, continuation) = AsyncStream.makeStream(of: String?.self)
        let state = state
        listener.newConnectionHandler = { connection in
            connection.start(queue: .main)
            connection.receive(minimumIncompleteLength: 1, maximumLength: 8192) { data, _, _, _ in
                let path = String(decoding: data ?? Data(), as: UTF8.self).split(separator: " ").dropFirst().first ?? ""
                let items = URLComponents(string: String(path))?.queryItems ?? []
                func value(_ name: String) -> String? { items.first { $0.name == name }?.value }
                let isOurs = path.hasPrefix("/done") && value("state") == state
                let page = Self.page(isOurs ? "You can close this page and go back to Thread Share." : "Nothing here.")
                connection.send(content: page, completion: .contentProcessed { _ in connection.cancel() })
                if isOurs { continuation.yield(value("code")) }
            }
        }
        let (states, stateContinuation) = AsyncStream.makeStream(of: NWListener.State.self)
        listener.stateUpdateHandler = { state in
            stateContinuation.yield(state)
            if case .cancelled = state { continuation.finish() }
        }
        listener.start(queue: .main)
        for await state in states {
            if case .ready = state { break }
            if case .failed(let error) = state { throw error }
        }
        self.listener = listener
        self.results = results
        address = "http://127.0.0.1:\(listener.port!.rawValue)/"
    }

    /// Waits until the person has logged in.
    func code() async throws -> String {
        guard let code = await results.first(where: { _ in true }) ?? nil else { throw HomeAssistant.Problem.refused }
        return code
    }

    func stop() { listener.cancel() }

    private static func page(_ text: String) -> Data {
        let html = """
            <!doctype html><meta charset="utf-8"><title>Thread Share</title>\
            <body style="font: 20px -apple-system, sans-serif; text-align: center; margin-top: 20vh">\(text)
            """
        return Data(
            """
            HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: \(html.utf8.count)\r\n\
            Cache-Control: no-store\r\nConnection: close\r\n\r\n\(html)
            """.utf8)
    }
}
