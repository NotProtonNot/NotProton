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

    @Test("A translation file's name gives its language, as conf.c reads it")
    func translationNames() {
        #expect(PluginConf.language(of: "zh-Hans.lang") == "zh-hans")
        #expect(PluginConf.language(of: "pt_BR.lang") == "pt-br")
        #expect(PluginConf.language(of: "zh_TW.lang") == "zh-hant")
        #expect(PluginConf.language(of: "zh.lang") == "zh-hans")
        #expect(PluginConf.language(of: "es-419.lang") == "es-419")
        #expect(PluginConf.language(of: "fil.lang") == "fil")
        #expect(PluginConf.language(of: "EN_US.lang") == "en-us")
        #expect(PluginConf.language(of: "en-aaaaaaaa-bbbbbbbb-cccccccc-ddddd.lang") != nil)
        for bad in [".lang", "1x.lang", "en-abcdefghi.lang", "e.lang", "language.lang", "it.conf", "nothoyo.it.lang",
                    "en-aaaaaaaa-bbbbbbbb-cccccccc-dddddd.lang"] {
            #expect(PluginConf.language(of: bad) == nil, "\(bad)")
        }
    }

    @Test("Every fixture file name gives the language conf.c gives it")
    func translationNamesAgreeWithConf() throws {
        let expected = URL(filePath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent()
            .deletingLastPathComponent().deletingLastPathComponent()
            .appending(path: "dylib/tests/conf-fixtures/LANG_EXPECTED")
        var checked = 0
        for line in try String(contentsOf: expected, encoding: .utf8).split(separator: "\n") {
            let parts = line.split(separator: line.hasPrefix("!") ? "\t" : " ").map(String.init)
            if line.hasPrefix("== "), parts.count == 3 {
                let name = URL(filePath: parts[1]).lastPathComponent
                #expect(PluginConf.language(of: name) == parts[2], "\(name)")
                checked += 1
            } else if line.hasPrefix("!"), parts.count == 3, parts[2] == "bad-name" {
                let name = URL(filePath: parts[1]).lastPathComponent
                #expect(PluginConf.language(of: name) == nil, "\(name)")
                checked += 1
            }
        }
        #expect(checked > 10)
    }

    @Test("The Mac's first language picks a translation the way Steam's language does")
    func picksALanguage() {
        let offered = ["it", "zh-hans", "pt"]
        #expect(PluginConf.pick(offered, for: "zh-Hans-CN") == "zh-hans")
        #expect(PluginConf.pick(offered, for: "zh-CN") == "zh-hans")
        #expect(PluginConf.pick(offered, for: "pt-BR") == "pt")
        #expect(PluginConf.pick(offered, for: "fr-FR") == nil)
        #expect(PluginConf.pick(offered, for: "zh-Hant-TW") == nil)
        #expect(PluginConf.pick(["zh-hans"], for: "zh-TW") == nil)
        #expect(PluginConf.pick(["zh-hans"], for: "zh") == "zh-hans")
        #expect(PluginConf.pick(["no"], for: "nb-NO") == "no")
        #expect(PluginConf.pick(["nb"], for: "no") == "nb")
        #expect(PluginConf.pick(["pt-br"], for: "pt-PT") == "pt-br")
        #expect(PluginConf.pick(["es", "es-419"], for: "es-MX") == "es")
        #expect(PluginConf.pick(["es-419"], for: "es-MX") == "es-419")
        #expect(PluginConf.pick(offered, for: "en") == nil)
        #expect(PluginConf.pick(offered, for: nil) == nil)
        #expect(PluginConf.pick([], for: "en") == nil)
        #expect(PluginConf.pick(["en", "zh-hans"], for: "en-US") == "en", "a conf not written in English can ship en.lang")
    }

    @Test("A plugin is listed in the Mac's language, and its translations go with it")
    func translatedPlugin() throws {
        let home = try scratchDirectory("plugin-lang")
        defer { try? FileManager.default.removeItem(at: home) }
        let folder = home.appending(path: "plugins")
        let tr = folder.appending(path: "translations")
        for dir in ["10-a", "20-other"] {
            try FileManager.default.createDirectory(at: tr.appending(path: dir), withIntermediateDirectories: true)
        }
        try "[NOTPROTON_A]\nname = Hoyo\ngroup = Games / Hoyo\nlabel = Enable\n[NOTPROTON_B]\nlabel = Fix\n"
            .write(to: folder.appending(path: "10-a.conf"), atomically: true, encoding: .utf8)
        try "[NOTPROTON_A]\nname = 米哈游\ngroup = 游戏 / 米哈游\n[NOTPROTON_B]\nlabel = 修复\n"
            .write(to: tr.appending(path: "10-a/zh-Hans.lang"), atomically: true, encoding: .utf8)
        try "[NOTPROTON_A]\nname = Hoyo IT\n"
            .write(to: tr.appending(path: "10-a/it.lang"), atomically: true, encoding: .utf8)
        try "[NOTPROTON_A]\nname = Elsewhere\n"
            .write(to: tr.appending(path: "20-other/zh-Hans.lang"), atomically: true, encoding: .utf8)

        let zh = try #require(PluginsModel.scan(folder, language: "zh-Hans-CN").first)
        #expect(zh.title == "米哈游")
        #expect(zh.category == "Games")
        #expect(zh.categoryTitle == "游戏")
        let other = PluginFile(url: URL(filePath: "/p/05-b.conf"), records: PluginConf.parse("[NOTPROTON_C]\ngroup = Games / Other\n"))
        let rows = PluginRow.rows([other, zh])
        #expect(rows.map(\.title) == ["游戏"])
        #expect(rows.first?.files.count == 2)
        #expect(zh.records.map(\.label) == ["Enable", "修复"])
        #expect(zh.translations?.lastPathComponent == "10-a")
        #expect(try #require(PluginsModel.scan(folder, language: "it").first).title == "Hoyo IT")
        #expect(try #require(PluginsModel.scan(folder, language: "en-US").first).title == "Hoyo")
        let going = PluginsModel.removing([zh], among: [zh], home: home)
        #expect(going.map(\.lastPathComponent) == ["10-a.conf", "10-a"])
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

    @Test("The config folder is XDG_CONFIG_HOME/notproton when that is absolute, as file.c has it")
    func configFolder() {
        let home = URL(filePath: "/h")
        #expect(SupportPaths.config(environment: [:], home: home).path() == "/h/.config/notproton")
        #expect(SupportPaths.config(environment: ["XDG_CONFIG_HOME": ""], home: home).path() == "/h/.config/notproton")
        #expect(SupportPaths.config(environment: ["XDG_CONFIG_HOME": "rel/dir"], home: home).path() == "/h/.config/notproton")
        #expect(SupportPaths.config(environment: ["XDG_CONFIG_HOME": "/abs/dir"], home: home).path() == "/abs/dir/notproton")
        #expect(!SupportPaths.config.path().hasPrefix(SupportPaths.support.path()))
    }

    @Test("Plugins in the config folder are listed, and replace the installed file of their name")
    @MainActor
    func listsTheConfigFolder() async throws {
        let home = try scratchDirectory("plugin-config")
        defer { try? FileManager.default.removeItem(at: home) }
        let folder = home.appending(path: "support/plugins"), config = home.appending(path: "config/plugins")
        for dir in [folder, config, config.appending(path: "translations/20-b")] {
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        }
        try "[NOTPROTON_A]\n".write(to: folder.appending(path: "10-a.conf"), atomically: true, encoding: .utf8)
        try "[NOTPROTON_B]\nname = Installed\n".write(to: folder.appending(path: "20-b.conf"), atomically: true, encoding: .utf8)
        try "[NOTPROTON_B]\nname = Mine\nrequires = config/plugins/b.dylib\n"
            .write(to: config.appending(path: "20-b.conf"), atomically: true, encoding: .utf8)
        try "[NOTPROTON_B]\nname = Mia\n"
            .write(to: config.appending(path: "translations/20-b/it.lang"), atomically: true, encoding: .utf8)
        try "[NOTPROTON_C]\n".write(to: config.appending(path: "15-c.conf"), atomically: true, encoding: .utf8)
        try Data().write(to: config.appending(path: "b.dylib"))

        let model = PluginsModel(folder: folder, config: config, home: home, compatTools: home.appending(path: "tools"))
        await model.load()
        #expect(model.plugins.map(\.id) == ["10-a.conf", "15-c.conf", "20-b.conf"])
        let b = model.plugins[2]
        #expect(b.title == "Mine")
        #expect(b.url == config.appending(path: "20-b.conf"))
        #expect(b.replaces == folder.appending(path: "20-b.conf"))
        #expect(model.plugins[0].replaces == nil && model.plugins[1].replaces == nil)
        #expect(model.shown(model.plugins[0]) == "10-a.conf")
        let plain = URL(filePath: "/np-absent/plugins")
        #expect(PluginsModel.same(plain.appending(path: "10-a.conf").deletingLastPathComponent(), plain))
        #expect(model.shown(b) == config.appending(path: "20-b.conf").path(percentEncoded: false))
        #expect(try #require(PluginsModel.scan(folder, config: config, language: "it").last).title == "Mia")

        let going = PluginsModel.removing([b], among: model.plugins, home: home)
        #expect(going == [config.appending(path: "20-b.conf"), config.appending(path: "translations/20-b"),
                          config.appending(path: "b.dylib")])
    }

    @Test("A config folder that is the installed folder is read once")
    func configIsTheSupportFolder() throws {
        let home = try scratchDirectory("plugin-config-same")
        defer { try? FileManager.default.removeItem(at: home) }
        let folder = home.appending(path: "plugins")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        try FileManager.default.createSymbolicLink(at: home.appending(path: "linked"), withDestinationURL: folder)
        try "[NOTPROTON_A]\n".write(to: folder.appending(path: "10-a.conf"), atomically: true, encoding: .utf8)
        let plugins = PluginsModel.scan(folder, config: home.appending(path: "linked"))
        #expect(plugins.map(\.id) == ["10-a.conf"])
        #expect(plugins[0].replaces == nil && !plugins[0].fromConfig)
    }

    @Test("A config file whose name differs only in capitals replaces the installed one, as the launch does")
    func configNameIgnoresCase() throws {
        let home = try scratchDirectory("plugin-config-case")
        defer { try? FileManager.default.removeItem(at: home) }
        let folder = home.appending(path: "support/plugins"), config = home.appending(path: "config/plugins")
        for dir in [folder, config] {
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        }
        try "[NOTPROTON_A]\n".write(to: folder.appending(path: "10-a.conf"), atomically: true, encoding: .utf8)
        try "[NOTPROTON_A]\n".write(to: config.appending(path: "10-A.conf"), atomically: true, encoding: .utf8)
        let plugins = PluginsModel.scan(folder, config: config)
        #expect(plugins.map(\.url) == [config.appending(path: "10-A.conf")])
        #expect(plugins[0].replaces == folder.appending(path: "10-a.conf"))
    }

    @Test("Removing a linked plugin takes the link, not what it points at")
    func removesTheLink() throws {
        let home = try scratchDirectory("plugin-config-link")
        defer { try? FileManager.default.removeItem(at: home) }
        let config = home.appending(path: "config/plugins"), dotfiles = home.appending(path: "dotfiles")
        for dir in [config, dotfiles] {
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        }
        try "[NOTPROTON_A]\n".write(to: dotfiles.appending(path: "10-a.conf"), atomically: true, encoding: .utf8)
        try FileManager.default.createSymbolicLink(
            at: config.appending(path: "10-a.conf"), withDestinationURL: dotfiles.appending(path: "10-a.conf"))
        let plugins = PluginsModel.scan(home.appending(path: "none"), config: config)
        #expect(plugins.map(\.url) == [config.appending(path: "10-a.conf")])
        #expect(PluginsModel.removing(plugins, among: plugins, home: home) == [config.appending(path: "10-a.conf")])
    }
}
