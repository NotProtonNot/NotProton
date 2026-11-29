import Foundation
import Testing

@testable import NotProtonApp

@Suite("Failure reports")
struct FailureReportTests {

    private func bundlePath() throws -> String {
        let app = URL.temporaryDirectory.appending(path: "np-report-\(UUID().uuidString)/Steam.app")
        try FileManager.default.createDirectory(
            at: app.appending(path: "Contents"), withIntermediateDirectories: true
        )
        try Data().write(to: app.appending(path: "Contents/Info.plist"))
        return app.path(percentEncoded: false)
    }

    @Test("Nothing refused is no report at all")
    func emptyIsNil() {
        #expect(FailureReport([]) == nil)
    }

    @Test("Refusals that agree offer the remedy they agree on")
    func agreementOffersTheRemedy() throws {
        let report = try #require(
            FailureReport([
                WriteRefused(path: try bundlePath()),
                WriteRefused(path: try bundlePath()),
            ])
        )

        #expect(report.remedy == .appManagement)
    }

    @Test("Refusals that disagree offer no remedy")
    func disagreementOffersNothing() throws {
        let report = try #require(
            FailureReport([
                WriteRefused(path: try bundlePath()),
                WriteRefused(path: "/Users/nobody/compatdata/1649240"),
            ])
        )

        #expect(report.remedy == nil)
        #expect(report.settingsPane == nil)
    }

    @Test("One failure that is not a refusal withdraws the remedy")
    func anUnrelatedFailureWithdrawsIt() throws {
        let report = try #require(
            FailureReport([
                WriteRefused(path: try bundlePath()),
                StepFailure(step: "Delete prefix", detail: "Portal is running. Quit the game first."),
            ])
        )

        #expect(report.remedy == nil)
    }

    @Test("Repeated reasons are said once")
    func repeatedReasonsCollapse() throws {
        let report = try #require(
            FailureReport((1...3).map { _ in WriteRefused(path: "/Users/nobody/prefix") })
        )

        #expect(
            report.message == "Could not write files. Check permissions, make sure your user owns the folder."
        )
    }

    @Test("A path owned by another account is not blamed on App Management")
    func otherAccountBeatsAppManagement() throws {
        #expect(Remedy(forPath: "/usr/bin") == .otherAccount)
        #expect(Remedy(forPath: "/usr/bin").settingsPane == nil)
    }

    @Test("A bundle this account owns still asks for App Management")
    func ownedBundleAsksForAppManagement() throws {
        let root = URL.temporaryDirectory.appending(path: "np-remedy-\(UUID().uuidString)")
        let app = root.appending(path: "Steam.app")
        let inside = app.appending(path: "Contents/MacOS")
        try FileManager.default.createDirectory(at: inside, withIntermediateDirectories: true)
        try Data("{}".utf8).write(to: app.appending(path: "Contents/Info.plist"))
        defer { try? FileManager.default.removeItem(at: root) }

        #expect(Remedy(forPath: inside.path(percentEncoded: false)) == .appManagement)
    }

    @Test("Distinct reasons are all kept")
    func distinctReasonsSurvive() throws {
        let report = try #require(
            FailureReport([
                StepFailure(step: "Delete prefix", detail: "Portal is running."),
                StepFailure(step: "Delete prefix", detail: "Half-Life is running."),
            ])
        )

        #expect(report.message.contains("Portal is running."))
        #expect(report.message.contains("Half-Life is running."))
    }
}
