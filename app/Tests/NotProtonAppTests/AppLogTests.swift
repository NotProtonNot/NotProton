import Foundation
import Testing

@testable import NotProtonApp

@Suite("App log")
struct AppLogTests {

    @Test("A rebuild started from Steam writes its notes to the run log before it exits")
    func echoesNotes() throws {
        let file = FileManager.default.temporaryDirectory.appending(path: "np-applog-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: file) }
        FileManager.default.createFile(atPath: file.path(percentEncoded: false), contents: nil)
        let handle = try FileHandle(forWritingTo: file)
        AppLog.echo = handle
        AppLog.note("rebuild cloned the prefix from the echo-test template")
        AppLog.echo = nil
        try handle.close()
        let written = try String(contentsOf: file, encoding: .utf8)
        #expect(written.contains(" rebuild cloned the prefix from the echo-test template\n"))
    }
}
