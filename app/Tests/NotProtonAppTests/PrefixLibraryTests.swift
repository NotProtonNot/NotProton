import Foundation
import Testing

@testable import NotProtonApp

@Suite("Prefix libraries")
struct PrefixLibraryTests {

    @Test("Every library path in the file is found, in order, without duplicates")
    func readsLibraryPaths() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }

        let vdf = dir.appending(path: "libraryfolders.vdf")
        try writeText(
            """
            "libraryfolders"
            {
            \t"0"
            \t{
            \t\t"path"\t\t"/Users/tester/Library/Application Support/Steam"
            \t\t"label"\t\t""
            \t\t"apps"
            \t\t{
            \t\t\t"480"\t\t"1906055"
            \t\t}
            \t}
            \t"1"
            \t{
            \t\t"path"\t\t"/Volumes/External Games SSD/SteamLibrary"
            \t\t"label"\t\t""
            \t}
            }
            """, to: vdf)

        let libraries = PrefixStore.libraries(vdf: vdf)
        #expect(libraries.count == 2)
        #expect(libraries.first?.root.path(percentEncoded: false) == "/Users/tester/Library/Application Support/Steam")
        #expect(libraries.last?.root.lastPathComponent == "SteamLibrary")
        #expect(libraries.last?.root.path(percentEncoded: false) == "/Volumes/External Games SSD/SteamLibrary")
        #expect(libraries.last?.compatdata.lastPathComponent == "compatdata")
    }

    @Test("A library path with an escaped quote or backslash is read whole")
    func readsEscapedLibraryPaths() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }

        let vdf = dir.appending(path: "libraryfolders.vdf")
        try writeText(
            #"""
            "libraryfolders"
            {
            \#t"0"
            \#t{
            \#t\#t"path"\#t\#t"/Volumes/Bob\"s Drive/Back\\Slash/SteamLibrary"
            \#t}
            }
            """#, to: vdf)

        let libraries = PrefixStore.libraries(vdf: vdf)
        #expect(libraries.map { $0.root.path(percentEncoded: false) } == [#"/Volumes/Bob"s Drive/Back\Slash/SteamLibrary"#])
    }

    @Test("An empty library path is skipped")
    func skipsEmptyLibraryPath() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }

        let vdf = dir.appending(path: "libraryfolders.vdf")
        try writeText(
            #"""
            "libraryfolders"
            {
            \#t"0"
            \#t{
            \#t\#t"path"\#t\#t""
            \#t}
            \#t"1"
            \#t{
            \#t\#t"path"\#t\#t"/Volumes/Games/SteamLibrary"
            \#t}
            }
            """#, to: vdf)

        let libraries = PrefixStore.libraries(vdf: vdf)
        #expect(libraries.map { $0.root.path(percentEncoded: false) } == ["/Volumes/Games/SteamLibrary"])
    }

    @Test("A missing or empty file still yields the default library")
    func fallsBackToTheDefaultLibrary() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }

        let missing = PrefixStore.libraries(vdf: dir.appending(path: "nothing.vdf"))
        #expect(missing.count == 1)
        #expect(missing.first?.root == SupportPaths.Steam.userData)

        let empty = dir.appending(path: "empty.vdf")
        try writeText("\"libraryfolders\"\n{\n}\n", to: empty)
        #expect(PrefixStore.libraries(vdf: empty).first?.root == SupportPaths.Steam.userData)
    }

    @Test("A library on the boot volume is named by its folder alone")
    func bootVolumeLibraryIsNotQualified() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }

        let library = PrefixStore.library(at: dir)
        #expect(library.volume == nil)
        #expect(library.displayName == dir.lastPathComponent)
        #expect(PrefixStore.volumeName(of: dir) == nil)
    }

    @Test("A library on another drive is named by the drive alone")
    func externalLibraryNamesTheDrive() {
        let root = URL(filePath: "/Volumes/External Games SSD/SteamLibrary")
        let library = SteamLibrary(root: root, volume: "External Games SSD")

        #expect(library.displayName == "External Games SSD")
        #expect(SteamLibrary(root: root).displayName == "SteamLibrary")
    }
}
