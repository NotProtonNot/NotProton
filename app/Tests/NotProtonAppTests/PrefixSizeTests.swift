import Foundation
import Testing

@testable import NotProtonApp

@Suite("Prefix sizes")
struct PrefixSizeTests {

    @Test("Sizing a prefix stops at a symlink instead of walking through it")
    func doesNotFollowLinksOutOfThePrefix() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let library = SteamLibrary(root: dir)

        let outside = dir.appending(path: "outside-the-prefix")
        try writeText("host file one", to: outside.appending(path: "one.txt"))
        try writeText("host file two", to: outside.appending(path: "two.txt"))

        let profile = library.compatdata.appending(path: "1574480/pfx/drive_c/users/crossover")
        try writeText("in prefix", to: profile.appending(path: "AppData/Roaming/game/save.dat"))
        try FileManager.default.createSymbolicLink(
            at: profile.appending(path: "Documents"), withDestinationURL: outside)

        let prefix = try #require(PrefixStore.all(libraries: [library]).first)
        let usage = PrefixStore.usage(of: prefix)

        #expect(usage.profileFiles == 1)
        #expect(usage.bytes > 0)
    }

    @Test("A linked folder outside the prefix adds nothing to its size")
    func sizeSkipsLinkedFolders() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let outside = dir.appending(path: "outside")
        let inside = dir.appending(path: "inside")
        try FileManager.default.createDirectory(at: outside, withIntermediateDirectories: true)
        try FileManager.default.createDirectory(at: inside, withIntermediateDirectories: true)
        try Data(repeating: 7, count: 4 << 20).write(to: outside.appending(path: "big"))
        try FileManager.default.createSymbolicLink(
            at: inside.appending(path: "Documents"), withDestinationURL: outside)

        #expect(PrefixStore.directoryBytes(outside) >= 4 << 20)
        #expect(PrefixStore.directoryBytes(inside) < 1 << 20)
    }

    @Test("Private bytes exclude shared clone extents until the source is deleted")
    func privateSizeExcludesSharedExtents() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let source = dir.appending(path: "template")
        let clone = dir.appending(path: "clone")
        try FileManager.default.createDirectory(at: source, withIntermediateDirectories: true)
        let bytes = Data((0..<(4 << 20)).map { UInt8(truncatingIfNeeded: $0 &* 2_654_435_761 >> 13) })
        try bytes.write(to: source.appending(path: "ntdll.dll"))
        try #require(
            clonefile(source.path(percentEncoded: false), clone.path(percentEncoded: false), 0) == 0,
            "scratch volume cannot clone")

        #expect(PrefixStore.directoryBytes(clone) < 1 << 20)
        #expect(PrefixStore.directoryBytes(source) < 1 << 20)
        #expect(PrefixStore.directoryBytes(clone, metric: .allocated) >= 4 << 20)
        #expect(PrefixStore.directoryBytes(source, metric: .allocated) >= 4 << 20)

        try FileManager.default.removeItem(at: source)
        #expect(PrefixStore.directoryBytes(clone) >= 4 << 20)
    }

    @Test("A symlink passed as the size root is not traversed")
    func sizeDoesNotFollowLinkedRoot() throws {
        let dir = try scratchDirectory("pfx-size-root")
        defer { try? FileManager.default.removeItem(at: dir) }
        let outside = dir.appending(path: "outside")
        try FileManager.default.createDirectory(at: outside, withIntermediateDirectories: true)
        try Data(repeating: 7, count: 4 << 20).write(to: outside.appending(path: "big"))
        let link = dir.appending(path: "pfx")
        try FileManager.default.createSymbolicLink(at: link, withDestinationURL: outside)

        #expect(PrefixStore.directoryBytes(link) < 1 << 20)
        #expect(PrefixStore.directoryBytes(link, metric: .allocated) < 1 << 20)
        let directoryURL = URL(filePath: link.path + "/", directoryHint: .isDirectory)
        #expect(PrefixStore.directoryBytes(directoryURL) < 1 << 20)
        #expect(PrefixStore.directoryBytes(directoryURL, metric: .allocated) < 1 << 20)
    }

    @Test("Hardlinks within a folder are counted once by device and inode")
    func sizeDeduplicatesHardlinks() throws {
        let dir = try scratchDirectory("pfx-hardlinks")
        defer { try? FileManager.default.removeItem(at: dir) }
        let file = dir.appending(path: "original")
        try Data(repeating: 7, count: 4 << 20).write(to: file)
        try FileManager.default.linkItem(at: file, to: dir.appending(path: "same-inode"))

        #expect(PrefixStore.directoryBytes(dir) >= 4 << 20)
        #expect(PrefixStore.directoryBytes(dir) < 5 << 20)
        #expect(PrefixStore.directoryBytes(dir, metric: .allocated) >= 4 << 20)
        #expect(PrefixStore.directoryBytes(dir, metric: .allocated) < 5 << 20)
    }
}
