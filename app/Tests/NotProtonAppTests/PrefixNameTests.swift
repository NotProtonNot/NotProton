import Foundation
import Testing

@testable import NotProtonApp

@Suite("Prefix names")
struct PrefixNameTests {

    @Test("An entry without a pfx is not a prefix")
    func skipsEntriesWithoutAPrefix() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let library = SteamLibrary(root: dir)

        try FileManager.default.createDirectory(
            at: library.compatdata.appending(path: "0"), withIntermediateDirectories: true)
        try FileManager.default.createDirectory(
            at: library.compatdata.appending(path: "1574480/pfx"), withIntermediateDirectories: true)
        try writeText("", to: library.compatdata.appending(path: "9999"))

        let prefixes = PrefixStore.all(libraries: [library])
        #expect(prefixes.map(\.appID) == ["1574480"])
    }

    @Test("A name comes from the library's own appmanifest, and its absence is not a failure")
    func readsTheAppName() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let library = SteamLibrary(root: dir)

        try FileManager.default.createDirectory(
            at: library.compatdata.appending(path: "1574480/pfx"), withIntermediateDirectories: true)
        try FileManager.default.createDirectory(
            at: library.compatdata.appending(path: "1649240/pfx"), withIntermediateDirectories: true)
        try writeText(
            """
            "AppState"
            {
            \t"appid"\t\t"1574480"
            \t"name"\t\t"Agent 64: Spies Never Die"
            }
            """, to: library.steamapps.appending(path: "appmanifest_1574480.acf"))

        let prefixes = PrefixStore.all(libraries: [library])
        let named = prefixes.first { $0.appID == "1574480" }
        let orphan = prefixes.first { $0.appID == "1649240" }

        #expect(named?.name == "Agent 64: Spies Never Die")
        #expect(named?.title == "Agent 64: Spies Never Die")
        #expect(orphan?.name == nil)
        #expect(orphan?.title == "App 1649240")
    }

    @Test("A quote inside the name survives the manifest's escaping")
    func readsAnEscapedAppName() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let library = SteamLibrary(root: dir)

        try FileManager.default.createDirectory(
            at: library.compatdata.appending(path: "5102100/pfx"), withIntermediateDirectories: true)
        try writeText(
            """
            "AppState"
            {
            \t"appid"\t\t"5102100"
            \t"name"\t\t"Rideshare \\"Stimulator\\" Demo"
            \t"installdir"\t\t"RideshareStimulatorDemo"
            }
            """, to: library.steamapps.appending(path: "appmanifest_5102100.acf"))

        let prefix = PrefixStore.all(libraries: [library]).first { $0.appID == "5102100" }
        #expect(prefix?.name == "Rideshare \"Stimulator\" Demo")
    }

    @Test("Newline, tab and backslash escapes in the name are decoded")
    func decodesManifestEscapes() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let library = SteamLibrary(root: dir)

        try FileManager.default.createDirectory(
            at: library.compatdata.appending(path: "5102101/pfx"), withIntermediateDirectories: true)
        try writeText(
            """
            "AppState"
            {
            \t"appid"\t\t"5102101"
            \t"name"\t\t"One\\nTwo\\tThree\\\\Four\\qFive"
            }
            """, to: library.steamapps.appending(path: "appmanifest_5102101.acf"))

        let prefix = PrefixStore.all(libraries: [library]).first { $0.appID == "5102101" }
        #expect(prefix?.name == "One\nTwo\tThree\\Four\\qFive")
    }

    @Test("A non-Steam shortcut prefix is named from shortcuts.vdf")
    func readsTheShortcutName() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let library = SteamLibrary(root: dir.appending(path: "library"))
        let config = dir.appending(path: "userdata/12345/config")
        let ids: [UInt32] = [2_898_422_707, 3_000_000_001, 3_000_000_002]

        func text(_ value: String) -> [UInt8] { Array(value.utf8) + [0] }
        var vdf = [0x00] + text("shortcuts")
        for (n, id) in ids.prefix(2).enumerated() {
            vdf += [0x00] + text(String(n))
            vdf += [0x02] + text("appid") + withUnsafeBytes(of: id.littleEndian, Array.init)
            vdf += [0x01] + text("AppName") + text("Shortcut \(n)")
            vdf += [0x07] + text("LastPlayTime") + [UInt8](repeating: 1, count: 8)
            vdf += [0x00] + text("tags") + [0x08, 0x08]
        }
        vdf += [0x08, 0x08]
        try FileManager.default.createDirectory(at: config, withIntermediateDirectories: true)
        try Data(vdf).write(to: config.appending(path: "shortcuts.vdf"))
        for id in ids {
            try FileManager.default.createDirectory(
                at: library.compatdata.appending(path: "\(id)/pfx"), withIntermediateDirectories: true)
        }

        let prefixes = PrefixStore.all(libraries: [library], userdata: dir.appending(path: "userdata"))
        let titles = Dictionary(uniqueKeysWithValues: prefixes.map { ($0.appID, $0.title) })

        #expect(titles == [
            "2898422707": "Shortcut 0", "3000000001": "Shortcut 1", "3000000002": "App 3000000002",
        ])
        #expect(PrefixStore.shortcutNames(vdf: Data(vdf.prefix(40))).isEmpty)
    }

    @Test("A prefix points at the game's install folder while the game is installed")
    func findsTheInstallDirectory() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let library = SteamLibrary(root: dir)

        try FileManager.default.createDirectory(
            at: library.compatdata.appending(path: "1574480/pfx"), withIntermediateDirectories: true)
        try writeText(
            """
            "AppState"
            {
            \t"appid"\t\t"1574480"
            \t"installdir"\t\t"Agent 64"
            }
            """, to: library.steamapps.appending(path: "appmanifest_1574480.acf"))

        let prefix = try #require(PrefixStore.all(libraries: [library]).first)
        #expect(PrefixStore.installDirectory(of: prefix) == nil)

        let installed = library.steamapps.appending(path: "common/Agent 64")
        try FileManager.default.createDirectory(at: installed, withIntermediateDirectories: true)
        #expect(
            PrefixStore.installDirectory(of: prefix)?.path(percentEncoded: false)
                == installed.path(percentEncoded: false))
    }
}
