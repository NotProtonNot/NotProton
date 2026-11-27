import Foundation
import Testing

@testable import NotProtonApp

@Suite("Rumble switch")
struct RumbleSettingTests {

    @Test("On by default, off writes the marker the dylib checks, on removes it")
    func togglesMarker() throws {
        let work = try scratchDirectory("rumble")
        defer { try? FileManager.default.removeItem(at: work) }
        let marker = work.appending(path: "notproton/rumble-off")

        #expect(RumbleSetting.isEnabled(marker: marker))
        try RumbleSetting.set(true, marker: marker)
        #expect(!FileManager.default.fileExists(atPath: marker.path(percentEncoded: false)))

        try RumbleSetting.set(false, marker: marker)
        #expect(!RumbleSetting.isEnabled(marker: marker))
        try RumbleSetting.set(false, marker: marker)
        #expect(!RumbleSetting.isEnabled(marker: marker))

        try RumbleSetting.set(true, marker: marker)
        #expect(RumbleSetting.isEnabled(marker: marker))
    }

    @Test("The marker's name is the one the dylib looks for")
    func markerName() throws {
        #expect(SupportPaths.rumbleOff.lastPathComponent == "rumble-off")
        #expect(SupportPaths.rumbleOff.path(percentEncoded: false)
            == SupportPaths.support.appending(path: "rumble-off").path(percentEncoded: false))
    }
}
