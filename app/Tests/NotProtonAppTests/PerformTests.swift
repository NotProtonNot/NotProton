import Foundation
import Testing

@testable import NotProtonApp

@MainActor
@Suite("Run bookkeeping")
struct PerformTests {

    private func quietStatus() -> SystemStatus {
        let status = SystemStatus()
        status.refreshAfterRun = { _ in }
        return status
    }

    @Test("A run ends carrying what its body said")
    func outcomeComesFromTheBody() async {
        let status = quietStatus()

        await status.perform(from: "Working") { _ in "Done." }

        #expect(status.outcome == "Done.")
        #expect(status.failure == nil)
    }

    @Test("A run with nothing to say leaves no outcome behind")
    func nothingToSayLeavesNoOutcome() async {
        let status = quietStatus()

        await status.perform(from: "Working") { _ in "Done." }
        await status.perform(from: "Working") { _ in nil }

        #expect(status.outcome == nil)
    }

    @Test("A run drops the failure the one before it left")
    func aRunClearsTheEarlierFailure() async {
        let status = quietStatus()
        status.setFailure("Old news.")

        await status.perform(from: "Working") { _ in "Done." }

        #expect(status.failure == nil)
        #expect(status.outcome == "Done.")
    }

    @Test("A body that throws ends the run as a failure and not as an outcome")
    func aThrownErrorIsRecorded() async {
        let status = quietStatus()
        await status.perform(from: "Working") { _ in "Done." }

        await status.perform(from: "Working") { _ in
            throw StepFailure(step: "Staging", detail: "disk full")
        }

        #expect(status.failure?.contains("disk full") == true)
        #expect(status.outcome == nil)
    }

    @Test("The opening label is on screen before the body starts")
    func theOpeningLabelIsUpFirst() async {
        let status = quietStatus()
        var seen: String?

        await status.perform(from: "Cloning") { _ in
            seen = status.activity
            return "Done."
        }

        #expect(seen == "Cloning")
    }

    @Test("A run counts as busy until it is over")
    func busyForTheWholeRun() async {
        let status = quietStatus()
        var busyMidRun = false

        await status.perform(from: "Working") { progress in
            progress("Halfway")
            busyMidRun = status.isBusy
            return "Done."
        }

        #expect(busyMidRun)
        #expect(!status.isBusy)
    }

    @Test("A run refreshes the status before it stops counting as busy")
    func refreshesBeforeTheRunEnds() async {
        let status = SystemStatus()
        var busyDuringRefresh: Bool?
        status.refreshAfterRun = { busyDuringRefresh = $0.isBusy }

        await status.perform(from: "Working") { _ in "Done." }

        #expect(busyDuringRefresh == true)
    }
}
