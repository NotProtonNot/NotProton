import Foundation
import Testing

@testable import NotProtonApp

@Suite("Off switches")
struct OffSwitchTests {

    @Test("On by default, off writes the marker the dylib checks, on removes it")
    func togglesMarker() throws {
        let work = try scratchDirectory("offswitch")
        defer { try? FileManager.default.removeItem(at: work) }
        let marker = work.appending(path: "notproton/rumble-off")

        #expect(OffSwitch.isEnabled(marker: marker))
        try OffSwitch.set(true, marker: marker)
        #expect(!FileManager.default.fileExists(atPath: marker.path(percentEncoded: false)))

        try OffSwitch.set(false, marker: marker)
        #expect(!OffSwitch.isEnabled(marker: marker))
        try OffSwitch.set(false, marker: marker)
        #expect(!OffSwitch.isEnabled(marker: marker))

        try OffSwitch.set(true, marker: marker)
        #expect(OffSwitch.isEnabled(marker: marker))
    }

    @Test("The markers are the ones loader.c looks for")
    func markerNames() throws {
        let loader = URL(filePath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent()
            .deletingLastPathComponent().deletingLastPathComponent()
            .appending(path: "dylib/core/loader.c")
        let source = try String(contentsOf: loader, encoding: .utf8)
        for marker in [SupportPaths.rumbleOff, SupportPaths.inputgenOff] {
            #expect(marker.path(percentEncoded: false)
                == SupportPaths.support.appending(path: marker.lastPathComponent).path(percentEncoded: false))
            #expect(source.contains("\"\(marker.lastPathComponent)\""), "\(marker.lastPathComponent) is not in loader.c")
        }
    }

    @Test("Each switch has its own marker")
    func separateMarkers() throws {
        let work = try scratchDirectory("offswitch")
        defer { try? FileManager.default.removeItem(at: work) }
        let rumble = work.appending(path: "rumble-off"), inputgen = work.appending(path: "inputgen-off")

        try OffSwitch.set(false, marker: inputgen)
        #expect(OffSwitch.isEnabled(marker: rumble))
        #expect(!OffSwitch.isEnabled(marker: inputgen))
    }
}
