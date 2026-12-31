import SwiftUI
import ThreadShareKit

/// Settings that few people need: only the port, for homes with a firewall between their networks.
struct SettingsView: View {
    private static let key = "port"

    static var savedPort: UInt16 {
        UserDefaults.standard.string(forKey: key).flatMap(Sharing.port(from:)) ?? Sharing.usualPort
    }

    @State private var text = String(savedPort)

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
        }
        .formStyle(.grouped)
        .frame(width: 420)
        .fixedSize(horizontal: false, vertical: true)
        .onChange(of: text) {
            if let port = Sharing.port(from: text) { UserDefaults.standard.set(String(port), forKey: Self.key) }
        }
    }
}
