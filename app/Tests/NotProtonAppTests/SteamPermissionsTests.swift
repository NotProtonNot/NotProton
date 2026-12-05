import Foundation
import Testing

@testable import NotProtonApp

@Suite("Steam permissions")
struct SteamPermissionsTests {

    private func signedBundle(in work: URL) throws -> URL {
        let app = work.appending(path: "Steam.app")
        let macos = app.appending(path: "Contents/MacOS")
        try FileManager.default.createDirectory(at: macos, withIntermediateDirectories: true)
        try FileManager.default.copyItem(at: URL(filePath: "/usr/bin/true"), to: macos.appending(path: "steam_osx"))
        try Data("""
            <?xml version="1.0" encoding="UTF-8"?>
            <plist version="1.0"><dict>
            <key>CFBundleExecutable</key><string>steam_osx</string>
            <key>CFBundleIdentifier</key><string>com.notproton.test.permissions</string>
            </dict></plist>
            """.utf8).write(to: app.appending(path: "Contents/Info.plist"))
        try Shell.check("/usr/bin/codesign", ["-f", "-s", "-", app.path(percentEncoded: false)])
        return app
    }

    private func resign(_ app: URL) throws {
        let plist = app.appending(path: "Contents/Info.plist")
        let text = try String(contentsOf: plist, encoding: .utf8)
            .replacingOccurrences(of: "</dict>", with: "<key>LSEnvironment</key><dict/></dict>")
        try Data(text.utf8).write(to: plist)
        try Shell.check("/usr/bin/codesign", ["-f", "-s", "-", app.path(percentEncoded: false)])
    }

    @Test("The reset covers every service Steam uses")
    func listCoversSteamsServices() {
        for service in ["Accessibility", "PostEvent", "ListenEvent", "ScreenCapture", "Microphone"] {
            #expect(SteamBundle.permissions.contains(service), "\(service) is not reset")
        }
    }

    @Test("Without a bundle id nothing is reset")
    func refusesEmptyBundle() {
        #expect(!SteamBundle.resetPermissions(bundle: ""))
    }

    @Test("A launcher that keeps its cdhash keeps its grants")
    func unchangedSkipsReset() throws {
        let work = try scratchDirectory("permissions")
        defer { try? FileManager.default.removeItem(at: work) }
        let app = try signedBundle(in: work)

        var resets = 0, failed = false
        SteamBundle.resettingPermissions(of: app, reset: { resets += 1; return true }, failed: &failed) {}

        #expect(resets == 0)
        #expect(!failed)
    }

    @Test("A re-sign resets, even when the step that re-signed then throws")
    func resignResetsOnThrow() throws {
        struct Late: Error {}
        let work = try scratchDirectory("permissions")
        defer { try? FileManager.default.removeItem(at: work) }
        let app = try signedBundle(in: work)

        var resets = 0, failed = false
        #expect(throws: Late.self) {
            try SteamBundle.resettingPermissions(of: app, reset: { resets += 1; return true }, failed: &failed) {
                try resign(app)
                throw Late()
            }
        }

        #expect(resets == 1)
        #expect(!failed)
    }

    @Test("A reset macOS refuses is reported")
    func failedResetIsReported() throws {
        let work = try scratchDirectory("permissions")
        defer { try? FileManager.default.removeItem(at: work) }
        let app = try signedBundle(in: work)

        var failed = false
        try SteamBundle.resettingPermissions(of: app, reset: { false }, failed: &failed) {
            try resign(app)
        }

        #expect(failed)
    }
}
