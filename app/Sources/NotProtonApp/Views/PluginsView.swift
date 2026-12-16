import SwiftUI

struct PluginsView: View {

    @Environment(PluginsModel.self) private var model
    @State private var selection: PluginRow.ID?

    var body: some View {
        Group {
            if !model.hasLoaded {
                ProgressView("Looking for plugins")
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else if model.plugins.isEmpty {
                ContentUnavailableView {
                    Label("No Plugins", systemImage: "puzzlepiece.extension")
                } description: {
                    Text("Add a plugin by putting its .conf file in the plugins folder.")
                } actions: {
                    Button("Open Plugins Folder") { model.openFolder() }
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                table
            }
        }
        .navigationTitle("Plugins")
        .navigationSubtitle(summary)
        .safeAreaInset(edge: .bottom) {
            if let failure = model.failure {
                report(StatusRow(title: String(localized: "Failed"), value: failure, tone: .bad))
            } else if let outcome = model.outcome {
                report(StatusRow(title: String(localized: "Done"), value: outcome, tone: .ok))
            }
        }
        .toolbar {
            ToolbarItemGroup(placement: .primaryAction) { strip }
        }
        .task { await model.load() }
        .onChange(of: model.plugins) { _, kept in
            if model.row(selection) == nil { selection = nil }
        }
        .confirmationDialog(
            removalTitle,
            isPresented: asking,
            titleVisibility: .visible
        ) {
            Button("Move to Trash", role: .destructive) {
                guard let target = model.pendingRemoval else { return }
                model.pendingRemoval = nil
                Task { await model.remove(target) }
            }
            Button("Cancel", role: .cancel) { model.pendingRemoval = nil }
                .keyboardShortcut(.defaultAction)
        } message: {
            if case .category(_, let files, _) = model.pendingRemoval, files.count > 1 {
                Text("Are you sure you want to delete \(files.map(\.title).formatted(.list(type: .and)))?")
            } else {
                Text("Are you sure you want to delete this plugin?")
            }
        }
    }

    private var summary: String {
        switch model.plugins.count {
        case 0: ""
        case 1: String(localized: "1 plugin")
        default: String(localized: "\(model.plugins.count) plugins")
        }
    }

    private var selected: PluginRow? { model.row(selection) }

    // A tool belongs to the app that installed it.
    private var deletable: PluginRow? {
        if case .tool = selected { return nil }
        return selected
    }

    private var removalTitle: String {
        switch model.pendingRemoval {
        case .category(let name, let files, _)? where files.count == 1:
            String(localized: "Move the \(name) plugin to the Trash?")
        case .category(let name, let files, _)?:
            String(localized: "Move all \(files.count) \(name) plugins to the Trash?")
        case .file(let file)?:
            String(localized: "Move “\(file.title)” to the Trash?")
        case .tool, nil:
            ""
        }
    }

    private var asking: Binding<Bool> {
        Binding(
            get: { model.pendingRemoval != nil },
            set: { shown in if !shown { model.pendingRemoval = nil } }
        )
    }

    @ViewBuilder
    private var strip: some View {
        Button("Reveal in Finder", systemImage: "folder") {
            if let row = selected { model.reveal(row) }
        }
        .disabled(selected == nil)
        .help("Show the selected plugin in the Finder.")

        Button("Delete", systemImage: "trash") {
            if let row = deletable { model.pendingRemoval = row }
        }
        .disabled(deletable == nil || model.isLoading)
        .help("Move the selected plugin to the Trash.")

        Button("Open Plugins Folder", systemImage: "folder.badge.plus") {
            model.openFolder()
        }
        .help("Open the folder NotProton reads plugins from.")

        Button("Refresh", systemImage: "arrow.clockwise") {
            Task { await model.load() }
        }
        .disabled(model.isLoading)
        .help("List the plugins again.")
    }

    private var table: some View {
        Table(of: PluginRow.self, selection: $selection) {
            TableColumn("Plugin") { row in
                switch row {
                case .category(let name, _, _): Text(name)
                case .file(let file): Text(file.title).help(file.records.map(\.id).joined(separator: ", "))
                case .tool(let tool): Text(tool.title)
                }
            }
            .width(min: 80, ideal: 200)

            TableColumn("File") { row in
                switch row {
                case .category(_, let files, _):
                    Text(files.count == 1 ? String(localized: "1 plugin") : String(localized: "\(files.count) plugins"))
                        .foregroundStyle(.secondary)
                case .file(let file):
                    Text(model.shown(file)).truncationMode(.middle).foregroundStyle(.secondary)
                        .help(file.url.path(percentEncoded: false))
                case .tool(let tool):
                    Text(tool.url.lastPathComponent).foregroundStyle(.secondary).help(tool.url.path(percentEncoded: false))
                }
            }
            .width(min: 60, ideal: 160)

            TableColumn("Games") { row in
                if case .file(let file) = row {
                    Text(file.apps.isEmpty ? String(localized: "All games") : file.apps.joined(separator: ", "))
                        .monospacedDigit()
                        .foregroundStyle(.secondary)
                }
            }
            .width(min: 60, ideal: 110)

            TableColumn("Status") { row in
                if case .tool = row {
                    Text("Compatibility tool").foregroundStyle(.secondary)
                } else {
                    status(row)
                }
            }
            .width(min: 60, ideal: 160)
        } rows: {
            ForEach(model.rows) { row in
                if case .category(_, let files, let tools) = row {
                    DisclosureTableRow(row) {
                        ForEach(tools) { TableRow(PluginRow.tool($0)) }
                        ForEach(files) { TableRow(PluginRow.file($0)) }
                    }
                } else {
                    TableRow(row)
                }
            }
        }
        .contextMenu(forSelectionType: PluginRow.ID.self) { ids in
            if let id = ids.first, ids.count == 1, let row = model.row(id) {
                Button("Reveal in Finder") { model.reveal(row) }
                if case .tool = row {} else {
                    Divider()
                    Button("Delete", role: .destructive) { model.pendingRemoval = row }
                        .disabled(model.isLoading)
                }
            }
        }
        .onDeleteCommand {
            if let row = deletable { model.pendingRemoval = row }
        }
    }

    @ViewBuilder
    private func status(_ row: PluginRow) -> some View {
        let missing = row.files.compactMap { model.missing($0) }
        if let first = missing.first {
            if case .category = row {
                Text("Missing files").foregroundStyle(.red).help(missing.joined(separator: "\n"))
            } else {
                Text("Missing \(first)").foregroundStyle(.red).help(first)
            }
        } else if case .file(let file) = row, let replaced = file.replaces {
            Text("Overrides Application Support copy").foregroundStyle(.secondary)
                .help(replaced.path(percentEncoded: false))
        } else {
            Text("Ready").foregroundStyle(.secondary)
        }
    }

    private func report(_ row: StatusRow) -> some View {
        row.padding(10).frame(maxWidth: .infinity, alignment: .leading).background(.bar)
    }
}
