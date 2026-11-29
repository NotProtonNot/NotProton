import Foundation
import Testing

@testable import NotProtonApp

@Suite("Prefix backups")
struct PrefixBackupTests {

    @Test("Only the parked prefixes count as backups")
    func backupsIgnoreEverythingElseInTheEntry() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let library = SteamLibrary(root: dir)
        let fm = FileManager.default

        let entry = library.compatdata.appending(path: "1574480")
        for folder in ["pfx", "pfx.rebuild", "notproton-msync",
                       "pfx.previous-20260101-120000", "pfx.previous-20260102-133000"] {
            try fm.createDirectory(
                at: entry.appending(path: folder), withIntermediateDirectories: true)
        }
        try writeText("not a prefix", to: entry.appending(path: "pfx.previous-note.txt"))

        let prefix = try #require(PrefixStore.all(libraries: [library]).first)

        #expect(PrefixStore.backups(of: prefix).map(\.lastPathComponent)
            == ["pfx.previous-20260101-120000", "pfx.previous-20260102-133000"])
    }

    @Test("Backing up a prefix copies it into a listed slot and leaves the prefix alone")
    func backUpCopiesTheLivePrefix() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let prefix = try scratchPrefix(in: dir)
        try writeText("save", to: prefix.pfx.appending(path: "user.reg"))
        let taken = try #require(PrefixStore.backupClock().date(from: "20260101-120000"))

        let slot = try PrefixTools.backUp(prefix, now: taken)

        #expect(slot.lastPathComponent == "pfx.previous-20260101-120000")
        #expect(PrefixStore.backups(of: prefix).map(\.lastPathComponent)
            == ["pfx.previous-20260101-120000"])
        #expect(try String(contentsOf: slot.appending(path: "user.reg"), encoding: .utf8) == "save")
        #expect(
            try String(contentsOf: prefix.pfx.appending(path: "user.reg"), encoding: .utf8)
                == "save")
    }

    @Test("Backing up refuses a game that has never made a prefix")
    func backUpRefusesAMissingPrefix() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let prefix = try scratchPrefix(in: dir)
        try FileManager.default.removeItem(at: prefix.pfx)

        let refusal = try #require(throws: StepFailure.self) { try PrefixTools.backUp(prefix) }
        #expect(refusal.detail.hasPrefix(prefix.title))
        #expect(refusal.detail.hasSuffix("."))
        #expect(PrefixStore.backups(of: prefix).isEmpty)
    }

    @Test("A backup carries the time in its name back out as a date")
    func backupDetailsReadTheStamp() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let library = SteamLibrary(root: dir)

        let entry = library.compatdata.appending(path: "1574480")
        try writeText("live", to: entry.appending(path: "pfx/drive_c/users/crossover/save.dat"))
        try writeText("older", to: entry.appending(path: "pfx.previous-20260101-120000/user.reg"))
        try writeText("newer", to: entry.appending(path: "pfx.previous-20260102-133000-2/user.reg"))

        let prefix = try #require(PrefixStore.all(libraries: [library]).first)
        let details = PrefixStore.backupDetails(of: prefix)

        #expect(details.count == 2)
        #expect(details.allSatisfy { $0.bytes > 0 })
        #expect(details.map(\.prefix) == [prefix, prefix])

        let clock = PrefixStore.backupClock()
        #expect(details[0].taken == clock.date(from: "20260101-120000"))
        #expect(details[1].taken == clock.date(from: "20260102-133000"))
        #expect(PrefixStore.usage(of: prefix).profileFiles == 1)
    }

    @Test("A parked prefix with no readable stamp still lists, without a date")
    func backupWithoutAStampHasNoDate() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let library = SteamLibrary(root: dir)

        let entry = library.compatdata.appending(path: "1574480")
        try writeText("live", to: entry.appending(path: "pfx/user.reg"))
        try writeText("old", to: entry.appending(path: "pfx.previous/user.reg"))

        let prefix = try #require(PrefixStore.all(libraries: [library]).first)
        let details = PrefixStore.backupDetails(of: prefix)

        #expect(details.count == 1)
        #expect(details[0].taken == nil)
        #expect(PrefixStore.backupDate(of: details[0].url) == nil)
    }
}
