import Foundation
import Testing

@testable import NotProtonApp

@MainActor
@Suite("License freshness")
struct LicenseFreshnessTests {

    private func scratch() -> URL {
        let dir = URL(filePath: NSTemporaryDirectory())
            .appending(path: "np-license-\(UUID().uuidString)")
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }

    private func snapshot(
        install: CrossOverInstall?, license: CrossOverLicense.Status?, bridge: URL
    ) -> StatusSnapshot {
        StatusSnapshot(
            steam: .steamMissing,
            steamRunning: false,
            updateBlocked: false,
            crossOver: install.map { [$0] } ?? [],
            crossOverLicense: install.flatMap { i in license.map { [i.id: $0] } } ?? [:],
            runner: .none,
            payload: PayloadInspector.inspect(bridge: bridge)
        )
    }

    @Test("A stale verdict is not what the next action reads")
    func staleVerdictIsReplaced() async throws {
        let root = scratch()
        defer { try? FileManager.default.removeItem(at: root) }

        let install = CrossOverInstall(
            bundle: root.appending(path: "CrossOver.app"),
            releaseVersion: "20260821",
            support: .supported(SupportedRunners.all[0])
        )
        let status = SystemStatus()
        status.snapshot = snapshot(
            install: install,
            license: CrossOverLicense.Status(
                licensed: true, detail: "CrossOver is activated.",
                diagnostic: "valid license in nowhere"
            ),
            bridge: root
        )

        let fresh = try #require(await status.checkLicense())

        #expect(!fresh.licensed, "the cached verdict was handed back instead of a new one")
        #expect(
            status.snapshot?.crossOverLicense[install.id]?.licensed == false,
            "the dialog would still report the verdict the check replaced"
        )
    }

    @Test("No usable install leaves nothing to check")
    func nothingToCheck() async {
        let root = scratch()
        defer { try? FileManager.default.removeItem(at: root) }

        let status = SystemStatus()
        status.snapshot = snapshot(
            install: CrossOverInstall(
                bundle: root.appending(path: "CrossOver.app"),
                releaseVersion: nil,
                support: .unreadable
            ),
            license: nil,
            bridge: root
        )

        #expect(await status.checkLicense() == nil)
    }
}
