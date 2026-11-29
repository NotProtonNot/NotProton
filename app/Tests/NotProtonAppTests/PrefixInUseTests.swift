import Foundation
import Testing

@testable import NotProtonApp

@Suite("Prefix in use")
struct PrefixInUseTests {

    @Test("The shell preparation lock marks a prefix in use before a server exists")
    func preparationLockIsInUse() throws {
        let dir = try scratchDirectory("pfx-preparing")
        defer { try? FileManager.default.removeItem(at: dir) }
        let prefix = try scratchPrefix(in: dir)
        let root = dir.appending(path: "sockets")
        let lock = prefix.root.appending(path: ".notproton-prefix.lock")
        #expect(!PrefixStore.isInUse(prefix, root: root))
        #expect(!FileManager.default.fileExists(atPath: lock.path))
        let fd = open(lock.path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0o600)
        try #require(fd >= 0)
        defer { close(fd) }
        try #require(flock(fd, LOCK_EX | LOCK_NB) == 0)

        #expect(PrefixStore.isInUse(prefix, root: root))
        let deletion = try #require(throws: StepFailure.self) { try PrefixTools.delete(prefix) }
        #expect(deletion.detail.contains("is running"))
        let rebuild = try #require(throws: StepFailure.self) {
            try PrefixTools.recreate(prefix, runner: dir.appending(path: "runner"))
        }
        #expect(rebuild.detail.contains("is running"))
        #expect(FileManager.default.fileExists(atPath: prefix.pfx.path))
        try #require(flock(fd, LOCK_UN) == 0)
        #expect(!PrefixStore.isInUse(prefix, root: root))
    }

    @Test("A claim keeps the preparation lock until it is released")
    func claimHoldsThePreparationLock() throws {
        let dir = try scratchDirectory("pfx-claim")
        defer { try? FileManager.default.removeItem(at: dir) }
        let prefix = try scratchPrefix(in: dir)
        let root = dir.appending(path: "sockets")

        let claim = try #require(PrefixStore.claim(prefix, root: root))
        #expect(PrefixStore.isInUse(prefix, root: root))
        #expect(PrefixStore.claim(prefix, root: root) == nil)
        claim.release()
        #expect(!PrefixStore.isInUse(prefix, root: root))
    }

    @Test("A linked preparation lock is not mistaken for an idle prefix")
    func linkedPreparationLockIsInUse() throws {
        let dir = try scratchDirectory("pfx-preparation-link")
        defer { try? FileManager.default.removeItem(at: dir) }
        let prefix = try scratchPrefix(in: dir)
        let outside = dir.appending(path: "outside")
        try Data("keep".utf8).write(to: outside)
        try FileManager.default.createSymbolicLink(
            at: prefix.root.appending(path: ".notproton-prefix.lock"), withDestinationURL: outside)

        #expect(PrefixStore.isInUse(prefix, root: dir.appending(path: "sockets")))
        #expect(try String(contentsOf: outside, encoding: .utf8) == "keep")
    }

    @Test("An idle prefix is not reported as in use")
    func idlePrefixIsNotInUse() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let library = SteamLibrary(root: dir)
        try FileManager.default.createDirectory(
            at: library.compatdata.appending(path: "1574480/pfx"), withIntermediateDirectories: true)

        let prefix = try #require(PrefixStore.all(libraries: [library]).first)
        #expect(PrefixStore.serverDirectory(of: prefix) != nil)
        #expect(PrefixStore.isInUse(prefix) == false)
    }

    private func prefixWithServerDirectory() throws -> (WinePrefix, URL, URL) {
        let dir = try scratchDirectory("pfx")
        let library = SteamLibrary(root: dir)
        try FileManager.default.createDirectory(
            at: library.compatdata.appending(path: "1574480/pfx"), withIntermediateDirectories: true)
        let prefix = try #require(PrefixStore.all(libraries: [library]).first)
        let root = dir.appending(path: "wine-sockets")
        let socket = try #require(PrefixStore.serverDirectory(of: prefix, root: root))
        try FileManager.default.createDirectory(at: socket, withIntermediateDirectories: true)
        return (prefix, root, dir)
    }

    private func stubLsof(in dir: URL, body: String) throws -> String {
        let path = dir.appending(path: "lsof")
        try Data("#!/bin/sh\n\(body)\n".utf8).write(to: path)
        try FileManager.default.setAttributes(
            [.posixPermissions: 0o755], ofItemAtPath: path.path(percentEncoded: false))
        return path.path(percentEncoded: false)
    }

    @Test("A prefix whose socket directory is held open is reported as in use")
    func heldPrefixIsInUse() throws {
        let (prefix, root, dir) = try prefixWithServerDirectory()
        defer { try? FileManager.default.removeItem(at: dir) }
        let held = try #require(PrefixStore.serverDirectory(of: prefix, root: root))
            .appending(path: "socket")
        try Data("s".utf8).write(to: held)
        let handle = try FileHandle(forReadingFrom: held)
        defer { try? handle.close() }

        #expect(PrefixStore.isInUse(prefix, root: root))
    }

    @Test("lsof failing to answer is not read as the prefix being free")
    func anUnusableLsofIsNotReadAsFree() throws {
        let (prefix, root, dir) = try prefixWithServerDirectory()
        defer { try? FileManager.default.removeItem(at: dir) }

        #expect(PrefixStore.isInUse(
            prefix, root: root, lsof: dir.appending(path: "absent").path(percentEncoded: false)))

        #expect(PrefixStore.isInUse(
            prefix, root: root,
            lsof: try stubLsof(in: dir, body: "echo trouble >&2; exit 1")))

        #expect(PrefixStore.isInUse(
            prefix, root: root,
            lsof: try stubLsof(in: dir, body: "sleep 3 & exit 1"),
            drainTimeout: .milliseconds(200)))
    }

    @Test("An idle socket directory is still reported as free")
    func anIdleSocketDirectoryIsFree() throws {
        let (prefix, root, dir) = try prefixWithServerDirectory()
        defer { try? FileManager.default.removeItem(at: dir) }

        #expect(PrefixStore.isInUse(prefix, root: root) == false)
    }
}
