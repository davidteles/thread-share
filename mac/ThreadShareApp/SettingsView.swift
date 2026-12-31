import SwiftUI
import ThreadShareKit

/// Settings that few people need: for homes with a firewall between their networks, and for picky border routers.
struct SettingsView: View {
    private static let key = "port"

    static var savedPort: UInt16 {
        UserDefaults.standard.string(forKey: key).flatMap(Sharing.port(from:)) ?? Sharing.usualPort
    }

    static var renews: Bool { UserDefaults.standard.bool(forKey: "renew") }

    @State private var text = String(savedPort)
    @AppStorage("renew") private var renew = false

    var body: some View {
        Form {
            Section {
                LabeledContent("UDP port") {
                    HStack {
                        TextField("UDP port", text: $text, prompt: Text(String(Sharing.usualPort)))
                            .labelsHidden()
                            .frame(width: 70)
                        Button("Use Default") { text = String(Sharing.usualPort) }
                            .disabled(text == String(Sharing.usualPort))
                    }
                }
            } footer: {
                if Sharing.port(from: text) == nil {
                    Text("Choose a number from 1024 to 65535.").foregroundStyle(.orange)
                } else {
                    Hint("The other border router connects to this Mac on this port. It counts from the next code.")
                }
            }
            Section {
                Toggle("Give the network a new version", isOn: $renew)
            } footer: {
                Hint(
                    """
                    Only for a border router that takes the details but doesn't join. The new version spreads to \
                    all devices of the network, and that can't be undone. Its name and keys stay the same.
                    """)
            }
        }
        .formStyle(.grouped)
        .frame(width: 420)
        .fixedSize(horizontal: false, vertical: true)
        .onChange(of: text) {
            if let port = Sharing.port(from: text) { UserDefaults.standard.set(String(port), forKey: Self.key) }
        }
    }
}
