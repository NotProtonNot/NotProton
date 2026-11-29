import Foundation
import Testing

@testable import NotProtonApp

@MainActor
@Suite("Run activity")
struct RunActivityTests {

    @Test("A run reports its progress")
    func reportsProgress() {
        let status = SystemStatus()
        let run = status.beginRun("cloning")

        status.report(run, "staging")

        #expect(status.activity == "staging")
        #expect(status.isBusy)
    }

    @Test("Nothing may start while a refresh or a run is in flight")
    func idleCoversBothKindsOfWork() {
        let status = SystemStatus()
        #expect(status.isIdle)

        status.isRefreshing = true
        #expect(!status.isIdle)

        status.isRefreshing = false
        let run = status.beginRun("cloning")
        #expect(!status.isIdle)

        status.report(run, "staging")
        #expect(!status.isIdle)

        status.endRun()
        #expect(status.isIdle)
    }

    @Test("A confirmation is remembered until it is answered")
    func pendingConfirmationSurvivesUntilCleared() {
        let status = SystemStatus()
        #expect(status.pendingConfirmation == nil)

        status.pendingConfirmation = .blockUpdates
        #expect(status.pendingConfirmation == .blockUpdates)

        status.pendingConfirmation = .replaceSteam
        #expect(status.pendingConfirmation == .replaceSteam)

        status.pendingConfirmation = nil
        #expect(status.pendingConfirmation == nil)
    }

    @Test("A finished run is not busy")
    func finishedRunIsIdle() {
        let status = SystemStatus()
        _ = status.beginRun("cloning")

        status.endRun()

        #expect(status.activity == nil)
        #expect(!status.isBusy)
    }

    @Test("A report that arrives after its run finished is ignored")
    func lateReportCannotResurrectActivity() {
        let status = SystemStatus()
        let run = status.beginRun("cloning")

        status.endRun()
        status.report(run, "finished")

        #expect(status.activity == nil)
        #expect(!status.isBusy)
    }

    @Test("A report from an earlier run cannot disturb the run after it")
    func staleReportDoesNotDisturbTheNextRun() {
        let status = SystemStatus()
        let first = status.beginRun("cloning")
        status.endRun()

        let second = status.beginRun("checking")
        status.report(first, "staging")

        #expect(status.activity == "checking")

        status.report(second, "downloading")
        #expect(status.activity == "downloading")
    }

    @Test("Every report of a run still counts, not just the first")
    func acceptsRepeatedReports() {
        let status = SystemStatus()
        let run = status.beginRun("cloning")

        for label in ["staging", "patching", "finished"] {
            status.report(run, label)
        }

        #expect(status.activity == "finished")
    }
}
