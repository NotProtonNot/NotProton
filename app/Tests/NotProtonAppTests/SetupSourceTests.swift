import Foundation
import Testing

@testable import NotProtonApp

@MainActor
@Suite("Choosing which CrossOver to set up from")
struct SetupSourceTests {

    private func install(_ name: String, _ build: RunnerBuild) -> CrossOverInstall {
        CrossOverInstall(
            bundle: URL(filePath: "/Applications/\(name).app"),
            releaseVersion: build.releaseVersion,
            support: .supported(build)
        )
    }

    private func status(runner: RunnerState, installs: [CrossOverInstall]) -> SystemStatus {
        let status = SystemStatus()
        status.snapshot = StatusSnapshot(
            steam: .steamMissing,
            steamRunning: false,
            updateBlocked: false,
            crossOver: installs,
            crossOverLicense: [:],
            runner: runner,
            payload: PayloadInspector.inspect(bridge: FileManager.default.temporaryDirectory, builds: [])
        )
        return status
    }

    @Test("A recopy comes from the install a set-up build was cloned from")
    func prefersInstalledBuild() {
        let rosetta = install("CrossOver", SupportedRunners.all[0])
        let fex = install("CrossOver FEX", SupportedRunners.all[1])

        let status = status(
            runner: .ready(builds: [SupportedRunners.all[1].id]),
            installs: [rosetta, fex]
        )

        #expect(status.setupSource?.id == fex.id)
    }

    @Test("With no tool set up, the preferred install is used")
    func fallsBackToPreferred() {
        let rosetta = install("CrossOver", SupportedRunners.all[0])
        let fex = install("CrossOver FEX", SupportedRunners.all[1])

        let status = status(runner: .none, installs: [rosetta, fex])

        #expect(status.setupSource?.id == rosetta.id)
        #expect(status.usableCrossOvers.map(\.id) == [rosetta.id, fex.id])
    }

    @Test("An install matching a set-up build can repair it")
    func repairSourceMatchesInstalledBuild() {
        let rosetta = install("CrossOver", SupportedRunners.all[0])
        let status = status(
            runner: .ready(builds: [SupportedRunners.all[0].id]),
            installs: [rosetta]
        )
        status.snapshot?.installedRunners = [SupportedRunners.all[0]]

        #expect(status.repairSource?.id == rosetta.id)
    }

    @Test("An install offering another build cannot repair a set-up one")
    func repairSourceIsNilWhenBuildDiffers() {
        let rosetta = install("CrossOver", SupportedRunners.all[0])
        let status = status(
            runner: .ready(builds: [SupportedRunners.all[1].id]),
            installs: [rosetta]
        )
        status.snapshot?.installedRunners = [SupportedRunners.all[1]]

        #expect(status.repairSource == nil)
        #expect(status.setupSource?.id == rosetta.id)
    }

    @Test("With every build on disk, a repair comes from the set-up build's install")
    func repairSourceWithEveryBuildCopied() {
        let rosetta = install("CrossOver", SupportedRunners.all[0])
        let fex = install("CrossOver FEX", SupportedRunners.all[1])
        let status = status(
            runner: .ready(builds: [SupportedRunners.all[1].id]),
            installs: [rosetta, fex]
        )
        status.snapshot?.installedRunners = SupportedRunners.all

        #expect(status.repairSource?.id == fex.id)
    }

    @Test("With nothing set up there is no repair source")
    func noRepairSourceBeforeFirstSetUp() {
        let rosetta = install("CrossOver", SupportedRunners.all[0])
        let status = status(runner: .none, installs: [rosetta])

        #expect(status.repairSource == nil)
        #expect(status.setupSource?.id == rosetta.id)
    }
}
