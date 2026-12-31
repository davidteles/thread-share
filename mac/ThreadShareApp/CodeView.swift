import CoreImage.CIFilterBuiltins
import SwiftUI
import ThreadShareKit

struct CodeView: View {
    @Environment(AppModel.self) private var model
    let name: String
    let progress: SharingProgress

    var body: some View {
        VStack(spacing: 18) {
            Text("Share “\(name)”").font(.title2.bold())
            if progress.state == .waiting {
                QRCode(text: progress.code)
                    .frame(width: 220, height: 220)
                    .accessibilityLabel("QR code with the same one-time code")
                Text(progress.spacedCode)
                    .font(.system(size: 40, weight: .semibold, design: .rounded).monospacedDigit())
                    .textSelection(.enabled)
                    .accessibilityLabel("One-time code \(progress.code.map(String.init).joined(separator: " "))")
                Text(
                    "In the other app, choose to join an existing Thread network, then scan or type this code. \(hint)"
                )
                .multilineTextAlignment(.center)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
                Label(timeLeft, systemImage: "timer").monospacedDigit()
                if progress.wrongCodes > 0 {
                    Text("^[\(progress.wrongCodes) wrong code](inflect: true) so far").foregroundStyle(.orange)
                }
            } else {
                Spacer()
                outcome
                Spacer()
            }
            Spacer(minLength: 0)
            if isOver && !isShared {
                Button("Save Log…") { model.saveLog() }.buttonStyle(.link)
            }
            Button(isOver ? "Done" : "Stop") { model.stopSharing() }
                .controlSize(.large)
                .keyboardShortcut(isOver ? .defaultAction : .cancelAction)
        }
        .padding(24)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    private var isOver: Bool { progress.state != .waiting && progress.state != .connected }
    private var isShared: Bool { progress.state == .handedOver || progress.state == .done }

    private var hint: String {
        progress.secondsLeft > 260
            ? "Both devices must be on the same home network."
            : "Nothing happening? The other border router must reach this Mac on UDP port \(progress.port)."
    }

    private var timeLeft: String {
        "Works for \(Duration.seconds(progress.secondsLeft).formatted(.time(pattern: .minuteSecond)))"
    }

    @ViewBuilder private var outcome: some View {
        switch progress.state {
        case .waiting: EmptyView()
        case .connected:
            ProgressView().controlSize(.large)
            Text("Connected. Handing over the network…")
        case .handedOver:
            Outcome(
                symbol: "checkmark.circle.fill", color: .green, title: "Network shared",
                text: "The other app has what it needs. Leave this open until it says that it has joined.")
        case .done:
            Outcome(
                symbol: "checkmark.circle.fill", color: .green, title: "Network shared",
                text: "The other app has what it needs to join. Its border router can take a few minutes to move.")
        case .interrupted:
            Outcome(
                symbol: "exclamationmark.circle.fill", color: .orange, title: "Not finished",
                text: "The other app connected but left without the network. Share again for a new code.")
        case .expired:
            Outcome(
                symbol: "clock.fill", color: .secondary, title: "Code expired",
                text: "Nobody used the code in time. Share again for a new one.")
        case .locked:
            Outcome(
                symbol: "lock.fill", color: .red, title: "Too many wrong codes",
                text: "The code was cancelled to keep the network safe. Share again for a new one.")
        case .failed:
            Outcome(
                symbol: "xmark.circle.fill", color: .red, title: "Sharing stopped",
                text: "Something went wrong on this Mac. Share again for a new code.")
        }
    }
}

private struct Outcome: View {
    let symbol: String
    let color: Color
    let title: String
    let text: String

    var body: some View {
        VStack(spacing: 12) {
            Image(systemName: symbol).font(.system(size: 64)).foregroundStyle(color).accessibilityHidden(true)
            Text(title).font(.title2.bold())
            Text(text).multilineTextAlignment(.center).foregroundStyle(.secondary)
        }
    }
}

/// Black on white with a quiet edge, so cameras can read it in dark mode too.
struct QRCode: View {
    let text: String

    var body: some View {
        if let image {
            Image(decorative: image, scale: 1)
                .interpolation(.none)
                .resizable()
                .padding(16)
                .background(.white, in: .rect(cornerRadius: 16))
        }
    }

    private var image: CGImage? {
        let filter = CIFilter.qrCodeGenerator()
        filter.message = Data(text.utf8)
        filter.correctionLevel = "Q"
        return filter.outputImage.flatMap { CIContext().createCGImage($0, from: $0.extent) }
    }
}
