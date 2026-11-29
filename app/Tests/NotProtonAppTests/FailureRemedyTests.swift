import Foundation
import Testing

@testable import NotProtonApp

@MainActor
@Suite("Failure remedies")
struct FailureRemedyTests {

    private func bundle(named name: String = "Inner") throws -> URL {
        let root = URL.temporaryDirectory.appending(path: "np-remedy-\(UUID().uuidString)")
        let app = root.appending(path: name)
        try FileManager.default.createDirectory(
            at: app.appending(path: "Contents"), withIntermediateDirectories: true
        )
        try Data().write(to: app.appending(path: "Contents/Info.plist"))
        return app
    }

    private func plainDirectory() throws -> URL {
        let root = URL.temporaryDirectory.appending(path: "np-remedy-\(UUID().uuidString)")
        try FileManager.default.createDirectory(
            at: root.appending(path: "compatdata/1649240"), withIntermediateDirectories: true
        )
        return root.appending(path: "compatdata/1649240")
    }

    @Test("A refusal inside a bundle offers the settings pane")
    func insideABundleOffersThePane() throws {
        let target = try bundle().appending(path: "Contents/MacOS/notproton.dylib")
        let status = SystemStatus()

        status.setFailure(WriteRefused(path: target.path(percentEncoded: false)))

        #expect(status.failureRemedy == .appManagement)
        #expect(status.failure?.contains("App Management") == true)
    }

    @Test("A refusal of a bundle itself offers the settings pane")
    func theBundleItselfOffersThePane() throws {
        let status = SystemStatus()

        status.setFailure(WriteRefused(path: try bundle().path(percentEncoded: false)))

        #expect(status.failureRemedy == .appManagement)
    }

    @Test("A refusal outside a bundle asks about ownership instead")
    func outsideABundleAsksAboutOwnership() throws {
        let target = try plainDirectory()
        let status = SystemStatus()

        status.setFailure(WriteRefused(path: target.path(percentEncoded: false)))

        #expect(
            status.failureRemedy == .ownership,
            "a prefix the user owns was sent to a permission that cannot write it"
        )
        #expect(status.failureRemedy?.settingsPane == nil)
        #expect(status.failure?.contains("App Management") == false)
    }

    @Test("A plain message does not offer the settings pane")
    func plainFailureOffersNothing() throws {
        let status = SystemStatus()
        status.setFailure(WriteRefused(path: try bundle().path(percentEncoded: false)))

        status.setFailure("No supported copy of CrossOver found.")

        #expect(
            status.failureRemedy == nil,
            "the button outlived the permission failure it belonged to"
        )
    }

    @Test("Clearing a failure clears its remedy")
    func clearingDropsTheRemedy() throws {
        let status = SystemStatus()
        status.setFailure(WriteRefused(path: try bundle().path(percentEncoded: false)))

        status.clearFailure()

        #expect(status.failure == nil)
        #expect(status.failureRemedy == nil)
    }

    @Test("The settings pane is a URL that names the App Management list")
    func settingsPaneParses() throws {
        let pane = try #require(Remedy.appManagement.settingsPane)

        #expect(pane.scheme == "x-apple.systempreferences")
        #expect(pane.query == "Privacy_AppBundles")
    }
}
