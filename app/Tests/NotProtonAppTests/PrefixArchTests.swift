import Foundation
import Testing

@testable import NotProtonApp

@Suite("Prefix architecture")
struct PrefixArchTests {

    private func writeNtdll(machine: UInt16?, in pfx: URL, lfanew: UInt32 = 0x40) throws {
        var bytes = [UInt8](repeating: 0, count: 0x40)
        withUnsafeBytes(of: lfanew.littleEndian) { bytes.replaceSubrange(0x3c..<0x40, with: $0) }
        if let machine {
            bytes += [0x50, 0x45, 0x00, 0x00]
            bytes += withUnsafeBytes(of: machine.littleEndian) { Array($0) }
        }
        let dll = pfx.appending(path: "drive_c/windows/system32/ntdll.dll")
        try FileManager.default.createDirectory(
            at: dll.deletingLastPathComponent(), withIntermediateDirectories: true)
        try Data(bytes).write(to: dll)
    }

    @Test("A prefix names the compatibility tool that built it through its own ntdll")
    func readsPrefixArch() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let prefix = try scratchPrefix(in: dir)

        for (machine, expected) in [
            (UInt16(0xaa64), PrefixArch.arm64),
            (UInt16(0x8664), PrefixArch.x86_64),
            (UInt16(0x014c), PrefixArch.i386),
        ] {
            try writeNtdll(machine: machine, in: prefix.pfx)
            #expect(PrefixStore.arch(of: prefix) == expected)
        }
    }

    @Test("An unreadable header is no arch rather than a wrong one")
    func unreadableArchIsNil() throws {
        let dir = try scratchDirectory("pfx")
        defer { try? FileManager.default.removeItem(at: dir) }
        let prefix = try scratchPrefix(in: dir)

        #expect(PrefixStore.arch(of: prefix) == nil)

        try writeNtdll(machine: 0x1234, in: prefix.pfx)
        #expect(PrefixStore.arch(of: prefix) == nil)

        try writeNtdll(machine: 0xaa64, in: prefix.pfx, lfanew: 0x40000)
        #expect(PrefixStore.arch(of: prefix) == nil)

        try writeNtdll(machine: nil, in: prefix.pfx)
        #expect(PrefixStore.arch(of: prefix) == nil)

        let dll = prefix.pfx.appending(path: "drive_c/windows/system32/ntdll.dll")
        try writeText("just text", to: dll)
        #expect(PrefixStore.arch(of: prefix) == nil)

        var stub = [UInt8](repeating: 0, count: 0x40)
        withUnsafeBytes(of: UInt32(0x40).littleEndian) { stub.replaceSubrange(0x3c..<0x40, with: $0) }
        stub += [0x4d, 0x5a, 0x00, 0x00, 0x64, 0x86]
        try Data(stub).write(to: dll)
        #expect(PrefixStore.arch(of: prefix) == nil)
    }
}
