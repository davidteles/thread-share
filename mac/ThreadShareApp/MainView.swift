import SwiftUI
import ThreadShareKit

struct MainView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        @Bindable var model = model
        Group {
            if let sharing = model.sharing {
                CodeView(name: sharing.name, progress: sharing.progress)
            } else {
                NetworkList()
            }
        }
        .onAppear { model.appear() }
        .alert("Something went wrong", isPresented: .constant(model.problem != nil)) {
            Button("OK") { model.problem = nil }
        } message: {
            Text(model.problem ?? "")
        }
    }
}

struct NetworkList: View {
    @Environment(AppModel.self) private var model
    @State private var adding: AddTarget?

    /// Which network the details are for; nil when the person starts from the button at the bottom.
    struct AddTarget: Identifiable {
        let row: AppModel.Row?
        var id: String { row?.id ?? "any" }
    }

    var body: some View {
        VStack(spacing: 0) {
            Form {
                Section {
                    ForEach(model.rows) { row in
                        NetworkRow(row: row) { adding = AddTarget(row: row) }
                    }
                    if let problem = model.finder.problem {
                        Label(problem, systemImage: "exclamationmark.triangle.fill").foregroundStyle(.orange)
                    } else if model.rows.isEmpty {
                        HStack {
                            ProgressView().controlSize(.small)
                            Text("Looking for Thread networks…").foregroundStyle(.secondary)
                        }
                    }
                } header: {
                    Text("Thread networks at home")
                } footer: {
                    Hint("Share a network to let another app or border router join it with a one-time code.")
                }
            }
            .formStyle(.grouped)
            HStack {
                Button("Add Network Details…") { adding = AddTarget(row: nil) }
                Spacer()
            }
            .padding(16)
        }
        .sheet(item: $adding) { AddDetailsSheet(row: $0.row) }
    }
}

/// Text under a section. Without this, macOS puts the second line on the right.
struct Hint: View {
    let text: LocalizedStringKey

    init(_ text: LocalizedStringKey) { self.text = text }

    var body: some View {
        Text(text).multilineTextAlignment(.leading).frame(maxWidth: .infinity, alignment: .leading)
    }
}

struct NetworkRow: View {
    @Environment(AppModel.self) private var model
    let row: AppModel.Row
    let add: () -> Void

    var body: some View {
        HStack(spacing: 12) {
            Image(systemName: "point.3.connected.trianglepath.dotted")
                .font(.title2)
                .foregroundStyle(row.routers.isEmpty ? AnyShapeStyle(.secondary) : AnyShapeStyle(.tint))
                .frame(width: 32)
                .accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 2) {
                Text(row.name).font(.headline)
                Text(subtitle).font(.subheadline).foregroundStyle(.secondary).lineLimit(2)
            }
            Spacer()
            if row.isRemembered {
                Button("Share") { model.share(row) }.buttonStyle(.borderedProminent)
            } else {
                Button("Add Details…", action: add)
            }
        }
        .padding(.vertical, 4)
        .contextMenu {
            if row.isRemembered {
                Button("Replace Details…", action: add)
                Button("Forget Details", role: .destructive) { model.forget(row.id) }
            }
        }
    }

    private var subtitle: String {
        if row.routers.isEmpty { return "Not found nearby right now" }
        return row.routers.map(\.name).formatted(.list(type: .and))
    }
}

struct AddDetailsSheet: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss
    @Environment(\.openURL) private var openURL
    let row: AppModel.Row?
    @State private var address = ""
    @State private var hex = ""
    @State private var problem: String?
    @State private var asking: Task<Void, Never>?

    var body: some View {
        VStack(spacing: 0) {
            Form {
                Section {
                    TextField("Address", text: $address, prompt: Text("http://homeassistant.local:8123"))
                        .onSubmit(askHomeAssistant)
                    HStack {
                        if asking != nil {
                            ProgressView().controlSize(.small)
                            Text("Allow it in your browser…").foregroundStyle(.secondary)
                        }
                        Spacer()
                        Button("Get from Home Assistant", action: askHomeAssistant)
                            .disabled(address.isEmpty || asking != nil)
                    }
                } header: {
                    Text("From Home Assistant")
                } footer: {
                    Hint("Your browser opens so you can log in. The app reads the Thread networks and signs out again.")
                }
                Section {
                    HStack {
                        SecureField("Active dataset", text: $hex).onSubmit(addPasted)
                        Button("Paste") {
                            hex = NSPasteboard.general.string(forType: .string) ?? ""
                            addPasted()
                        }
                    }
                } header: {
                    Text("Or paste them")
                } footer: {
                    Hint("A long line of letters and digits. OpenThread shows it with `dataset active -x`.")
                }
                if let problem {
                    Label(problem, systemImage: "exclamationmark.triangle.fill").foregroundStyle(.red)
                }
            }
            .formStyle(.grouped)
            HStack {
                Label("Kept on this Mac, encrypted", systemImage: "lock.fill")
                    .font(.footnote)
                    .foregroundStyle(.secondary)
                Spacer()
                Button("Cancel", role: .cancel) { dismiss() }.keyboardShortcut(.cancelAction)
            }
            .padding(16)
        }
        .frame(width: 400, height: 460)
        .navigationTitle(row.map { "Details of “\($0.name)”" } ?? "Network details")
        .task { if address.isEmpty { address = await model.homeAssistantAddress() } }
        .onDisappear { asking?.cancel() }
    }

    private func addPasted() {
        problem = model.add(hex, expecting: row)
        if problem == nil { dismiss() }
    }

    private func askHomeAssistant() {
        problem = nil
        asking = Task {
            problem = await model.addFromHomeAssistant(address, expecting: row) { url in
                await MainActor.run { openURL(url) }
            }
            asking = nil
            if problem == nil { dismiss() }
        }
    }
}
