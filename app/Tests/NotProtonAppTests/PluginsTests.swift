import Foundation
import Testing

@testable import NotProtonApp

@Suite("Listing and removing plugins")
struct PluginsTests {

    @Test("A plugin's records, label, games and requires are read")
    func parsesRecords() {
        let text = """
        # comment
        [NOTPROTON_ROSETTA_TRAP_BOOST]
        label = Forza Horizon 6 fix
        label = second label is ignored
        inject = 1
        requires = Library/Application Support/notproton/plugins/boost.dylib
        apps = 2483190
        apps = 1551360

        [NOTPROTON_ENV_HUD_POS]
        type = choice
        empty =
        [ no close
        """
        let records = PluginConf.parse(text)
        #expect(records.map(\.id) == ["NOTPROTON_ROSETTA_TRAP_BOOST", "NOTPROTON_ENV_HUD_POS"])
        #expect(records[0].label == "Forza Horizon 6 fix")
        #expect(records[0].apps == ["2483190", "1551360"])
        #expect(records[0].requires == ["Library/Application Support/notproton/plugins/boost.dylib"])
        #expect(records[1].label == nil)
    }

    @Test("A plugin is listed by its name, or its file name without the number, never a toggle's label")
    func titles() {
        func title(_ file: String, _ text: String) -> String {
            PluginFile(url: URL(filePath: "/p/\(file)"), records: PluginConf.parse(text)).title
        }
        #expect(title("10-framescope.conf", "[A]\nname = FrameScope\nlabel = HUD\n") == "FrameScope")
        #expect(title("30-kosmickrisp.conf", "[A]\nlabel = KosmicKrisp (Mesa Vulkan)\n") == "kosmickrisp")
        #expect(title("mgf-shared.conf", "[A]\nlabel = Engine fixes\n") == "mgf-shared")
        #expect(title("20-.conf", "[A]\n") == "20-")
        #expect(title("40-b.conf", "[A]\nlabel = x\n[B]\nname = Late\n") == "b")
    }

    @Test("Requires resolve against home the way the launcher does")
    func resolvesLikeTheLauncher() {
        let home = URL(filePath: "/Users/tester")
        #expect(PluginConf.resolve("lib/a.dylib", home: home).path(percentEncoded: false) == "/Users/tester/lib/a.dylib")
        #expect(PluginConf.resolve("~/lib/a.dylib", home: home).path(percentEncoded: false) == "/Users/tester/lib/a.dylib")
        #expect(PluginConf.resolve("$HOME/lib/a.dylib", home: home).path(percentEncoded: false) == "/Users/tester/lib/a.dylib")
        #expect(PluginConf.resolve("/opt/a.dylib", home: home).path(percentEncoded: false) == "/opt/a.dylib")
    }

    @Test("Removing takes only its own files from inside the plugins folder")
    @MainActor
    func removalStaysInsideTheFolder() async throws {
        let home = try scratchDirectory("plugins")
        defer { try? FileManager.default.removeItem(at: home) }
        let folder = home.appending(path: "plugins")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        for name in ["own.dylib", "shared.dylib"] {
            try Data().write(to: folder.appending(path: name))
        }
        try Data().write(to: home.appending(path: "outside.dylib"))
        try """
        [NOTPROTON_A]
        label = A
        requires = plugins/own.dylib
        requires = plugins/shared.dylib
        requires = outside.dylib
        requires = plugins/../outside.dylib
        requires = plugins/gone.dylib
        """.write(to: folder.appending(path: "10-a.conf"), atomically: true, encoding: .utf8)
        try "[NOTPROTON_B]\nrequires = ~/plugins/shared.dylib\n"
            .write(to: folder.appending(path: "20-b.conf"), atomically: true, encoding: .utf8)
        try "[NOTPROTON_C]\nrequires = plugins/none.dylib\n"
            .write(to: folder.appending(path: ".hidden.conf"), atomically: true, encoding: .utf8)

        let model = PluginsModel(folder: folder, home: home)
        await model.load()
        #expect(model.plugins.map(\.id) == ["10-a.conf", "20-b.conf"])
        let a = try #require(model.plugins.first)
        let owned = PluginConf.owned(by: a, among: model.plugins, folder: folder, home: home)
        #expect(owned.map(\.lastPathComponent) == ["own.dylib"])
        #expect(model.missing(a) == nil)
        #expect(model.missing(model.plugins[1]) == nil)

        try "[NOTPROTON_D]\nrequires = plugins/gone.dylib\n"
            .write(to: folder.appending(path: "30-d.conf"), atomically: true, encoding: .utf8)
        await model.load()
        #expect(model.missing(model.plugins[2]) == "plugins/gone.dylib")
    }

    @Test("Plugins sharing a group's top level are listed under it, in load order")
    func groupsByCategory() {
        func file(_ name: String, _ group: String?) -> PluginFile {
            var record = PluginRecord(id: name.uppercased())
            record.group = group
            return PluginFile(url: URL(filePath: "/p/\(name).conf"), records: [record])
        }
        let rows = PluginRow.rows([
            file("10-a", nil), file("20-b", "Brand / Video"), file("30-c", " "),
            file("40-d", "Other"), file("50-e", "Brand"),
        ])
        #expect(rows.map(\.id) == ["10-a.conf", "/Brand", "30-c.conf", "/Other"])
        #expect(rows[1].files.map(\.id) == ["20-b.conf", "50-e.conf"])
    }

    @Test("Deleting a category takes what only its plugins require")
    @MainActor
    func removesACategory() async throws {
        let home = try scratchDirectory("plugin-category")
        defer { try? FileManager.default.removeItem(at: home) }
        let folder = home.appending(path: "plugins")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        for name in ["engine.dylib", "shared.dylib"] {
            try Data().write(to: folder.appending(path: name))
        }
        try "[NOTPROTON_A]\ngroup = Brand / One\nrequires = plugins/engine.dylib\n"
            .write(to: folder.appending(path: "10-a.conf"), atomically: true, encoding: .utf8)
        try "[NOTPROTON_B]\ngroup = Brand\nrequires = plugins/engine.dylib\nrequires = plugins/shared.dylib\n"
            .write(to: folder.appending(path: "20-b.conf"), atomically: true, encoding: .utf8)
        try "[NOTPROTON_C]\nrequires = plugins/shared.dylib\n"
            .write(to: folder.appending(path: "30-c.conf"), atomically: true, encoding: .utf8)

        let model = PluginsModel(folder: folder, home: home, compatTools: home.appending(path: "tools"))
        await model.load()
        let brand = try #require(model.row("/Brand"))
        #expect(model.row("20-b.conf") == .file(model.plugins[1]))
        let owned = PluginConf.owned(by: brand.files, among: model.plugins, folder: folder, home: home)
        #expect(owned.map(\.lastPathComponent) == ["engine.dylib"])
    }

    @Test("An app's plugins and its compatibility tool share the app's category")
    @MainActor
    func toolJoinsItsApp() async throws {
        let home = try scratchDirectory("plugin-tool")
        defer { try? FileManager.default.removeItem(at: home) }
        let folder = home.appending(path: "plugins"), tools = home.appending(path: "tools")
        for dir in ["fexmac", "notproton-x", "loose"] {
            try FileManager.default.createDirectory(at: tools.appending(path: dir), withIntermediateDirectories: true)
            try "\"compat_tools\"\n{\n  \"\(dir)\"\n  {\n    \"display_name\" \"\(dir) tool\"\n  }\n}\n"
                .write(to: tools.appending(path: "\(dir)/compatibilitytool.vdf"), atomically: true, encoding: .utf8)
        }
        for dir in ["fexmac", "notproton-x"] {
            try FileManager.default.createSymbolicLink(
                at: tools.appending(path: "\(dir)/FEXMac.app"), withDestinationURL: URL(filePath: "/Applications/FEXMac.app"))
        }
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        try "[NOTPROTON_HUD]\nrequires = /Applications/FEXMac.app/Contents/Frameworks/libhud.dylib\n"
            .write(to: folder.appending(path: "10-hud.conf"), atomically: true, encoding: .utf8)

        let model = PluginsModel(folder: folder, home: home, compatTools: tools)
        await model.load()
        let row = try #require(model.row("/FEXMac"))
        guard case .category(_, let files, let found) = row else { Issue.record("not a category"); return }
        #expect(files.map(\.id) == ["10-hud.conf"])
        #expect(found.map(\.title) == ["fexmac tool"])
        #expect(model.row("tool:fexmac") == .tool(found[0]))
    }
}
