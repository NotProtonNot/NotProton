import Foundation
import Testing

@testable import NotProtonApp

@Suite("Preparing an installed build")
struct RunnerPrepareTests {

    private static let rosetta = SupportedRunners.all.first { $0.id == "27.0.0.40921" }!
    private static let fex = SupportedRunners.all.first { $0.flavor == "fex" }!
    private static let release = SupportedRunners.all.first { $0.id == "26.3.0.39832" }!
    private static let preview41069 = SupportedRunners.all.first { $0.id == "27.0.0.41069" }!
    private static let fex41069 = SupportedRunners.all.first { $0.id == "27.0.0.41069-fex" }!

    private static let licensed = CrossOverLicense.Status(
        licensed: true, detail: "CrossOver is activated.", diagnostic: "test"
    )
    private static let unlicensed = CrossOverLicense.Status(
        licensed: false, detail: CrossOverLicense.notActivated, diagnostic: "test"
    )

    private static let runScript = Data("#!/bin/sh\n".utf8)

    private final class Calls: @unchecked Sendable {
        var staged: [String] = []
        var patched: [String] = []
    }

    private func makeRunners(cloning builds: [RunnerBuild]) throws -> URL {
        let runners = FileManager.default.temporaryDirectory
            .appending(path: "np-prepare-\(UUID().uuidString)")
        for build in builds {
            try FileManager.default.createDirectory(
                at: SupportPaths.clonedRoot(forBuild: build.id, runners: runners)
                    .appending(path: "lib/wine"),
                withIntermediateDirectories: true
            )
        }
        return runners
    }

    private static func writeStaged(for build: RunnerBuild, into bridge: URL) throws {
        for arch in build.patchedNtdll.keys {
            try atomicReplace(
                NtdllPatcher.stagedCopy(of: arch, build: build.id, in: bridge),
                with: Data("\(build.id) \(arch.rawValue)".utf8), step: "test"
            )
        }
    }

    private static func staged(_ build: RunnerBuild, in bridge: URL) -> [WineArch: Data] {
        var found: [WineArch: Data] = [:]
        for arch in WineArch.allCases {
            let copy = NtdllPatcher.stagedCopy(of: arch, build: build.id, in: bridge)
            if let data = try? Data(contentsOf: copy) { found[arch] = data }
        }
        return found
    }

    private func prepare(
        _ build: RunnerBuild,
        runners: URL,
        calls: Calls,
        license: CrossOverLicense.Status = licensed,
        failPatch: Bool = false
    ) throws -> RunnerSetup.Outcome {
        try RunnerSetup.prepare(
            build,
            runners: runners,
            bridge: runners.appending(path: "bridge"),
            toolList: runners.appending(path: "tools"),
            compatTools: runners.appending(path: "compatibilitytools.d"),
            runScript: {
                let script = runners.appending(path: "payload-run")
                try Self.runScript.write(to: script)
                return script
            },
            license: { _ in license },
            verify: { _, _ in },
            stage: { build, _, bridge in
                calls.staged.append(build.id)
                try Self.writeStaged(for: build, into: bridge)
                return []
            },
            patch: { build, _, _ in
                calls.patched.append(build.id)
                if failPatch { throw StepFailure(step: "test", detail: "patch failed") }
                return RunnerPatcher.Outcome()
            }
        )
    }

    private func toolList(_ runners: URL) -> String? {
        try? String(contentsOf: runners.appending(path: "tools"), encoding: .utf8)
    }

    @Test("Every set-up build is listed as its own tools")
    func listsEveryBuild() throws {
        let runners = try makeRunners(cloning: [Self.release, Self.fex])
        defer { try? FileManager.default.removeItem(at: runners) }

        let calls = Calls()
        let outcome = try prepare(Self.release, runners: runners, calls: calls)

        #expect(outcome.toolsChanged)
        #expect(calls.staged == [Self.release.id])
        #expect(calls.patched == [Self.release.id])
        #expect(toolList(runners) == CompatToolList.contents(
            SupportedRunners.tools(for: [Self.release, Self.fex])
        ))
        #expect(toolList(runners)?.hasPrefix("notproton-fex\t27.0.0.40921-fex\tfex\t") == true)

        let again = try prepare(Self.release, runners: runners, calls: calls)
        #expect(!again.toolsChanged)
    }

    @Test("Every listed tool gets a run script")
    func writesMissingRunScripts() throws {
        let runners = try makeRunners(cloning: [Self.release, Self.fex])
        defer { try? FileManager.default.removeItem(at: runners) }

        _ = try prepare(Self.release, runners: runners, calls: Calls())

        let tools = CompatToolList.installed(runners: runners, file: runners.appending(path: "tools"))
        #expect(tools.count > 1)
        for tool in tools {
            let run = runners.appending(path: "compatibilitytools.d/\(tool.name)/run")
            #expect(try Data(contentsOf: run) == Self.runScript)
            #expect(FileManager.default.isExecutableFile(atPath: run.path))
        }
    }

    @Test("A tool's existing run script is left alone")
    func keepsExistingRunScript() throws {
        let runners = try makeRunners(cloning: [Self.release])
        defer { try? FileManager.default.removeItem(at: runners) }
        let tool = SupportedRunners.tools(for: [Self.release])[0].name
        let run = runners.appending(path: "compatibilitytools.d/\(tool)/run")
        let old = Data("#!/bin/sh\nexec runners/current\n".utf8)
        try atomicReplace(run, with: old, step: "test")

        _ = try prepare(Self.release, runners: runners, calls: Calls())

        #expect(try Data(contentsOf: run) == old)
    }

    @Test("Preparing one build leaves another build's staged copies alone")
    func keepsOtherBuildsStaged() throws {
        let runners = try makeRunners(cloning: [Self.rosetta, Self.fex])
        defer { try? FileManager.default.removeItem(at: runners) }
        let bridge = runners.appending(path: "bridge")
        try Self.writeStaged(for: Self.rosetta, into: bridge)
        let before = Self.staged(Self.rosetta, in: bridge)

        _ = try prepare(Self.fex, runners: runners, calls: Calls())

        #expect(Self.staged(Self.rosetta, in: bridge) == before)
        #expect(Self.staged(Self.fex, in: bridge).count == Self.fex.patchedNtdll.count)
    }

    @Test("A failed patch leaves the tool list as it was")
    func failedPatchKeepsList() throws {
        let runners = try makeRunners(cloning: [Self.fex])
        defer { try? FileManager.default.removeItem(at: runners) }

        #expect(throws: StepFailure.self) {
            try prepare(Self.fex, runners: runners, calls: Calls(), failPatch: true)
        }
        #expect(toolList(runners) == nil)
    }

    @Test("Copies and links left by the single-build layout are cleared")
    func clearsLegacyLayout() throws {
        let runners = try makeRunners(cloning: [Self.fex])
        defer { try? FileManager.default.removeItem(at: runners) }
        let bridge = runners.appending(path: "bridge")
        let legacy = bridge.appending(path: "wine/x86_64-windows/ntdll.dll")
        let gone = NtdllPatcher.stagedCopy(of: .x86_64Windows, build: Self.rosetta.id, in: bridge)
        for file in [legacy, gone] {
            try atomicReplace(file, with: Data("old".utf8), step: "test")
        }
        try FileManager.default.createSymbolicLink(
            atPath: runners.appending(path: "current").path(percentEncoded: false),
            withDestinationPath: "crossover-\(Self.fex.id)/CrossOver"
        )

        _ = try prepare(Self.fex, runners: runners, calls: Calls())

        let fm = FileManager.default
        #expect(!fm.fileExists(atPath: legacy.deletingLastPathComponent().path(percentEncoded: false)))
        #expect(!fm.fileExists(atPath: gone.path(percentEncoded: false)))
        #expect((try? fm.destinationOfSymbolicLink(
            atPath: runners.appending(path: "current").path(percentEncoded: false))) == nil)
        #expect(Self.staged(Self.fex, in: bridge).count == Self.fex.patchedNtdll.count)
    }

    @Test("With nothing set up and no list yet, no list is written")
    func writesNoEmptyList() throws {
        let runners = try makeRunners(cloning: [])
        defer { try? FileManager.default.removeItem(at: runners) }
        let file = runners.appending(path: "support/tools")

        let changed = try CompatToolList.sync(
            runners: runners, bridge: runners.appending(path: "bridge"), file: file,
            compatTools: runners.appending(path: "compatibilitytools.d")
        )

        #expect(!changed)
        #expect(!FileManager.default.fileExists(
            atPath: file.deletingLastPathComponent().path(percentEncoded: false)))
    }

    private func sync(_ runners: URL) throws {
        try CompatToolList.sync(
            runners: runners, bridge: runners.appending(path: "bridge"), file: runners.appending(path: "tools"),
            compatTools: runners.appending(path: "compatibilitytools.d")
        )
    }

    private func holder(_ runners: URL) -> String? {
        toolList(runners)?.split(separator: "\n").map { $0.split(separator: "\t") }
            .first { $0.first == "notproton" }.map { String($0[1]) }
    }

    @Test("A 1.0 install keeps the legacy name on the build runners/current pointed at")
    func legacyNameFollowsCurrent() throws {
        let runners = try makeRunners(cloning: [Self.rosetta, Self.fex])
        defer { try? FileManager.default.removeItem(at: runners) }
        let current = runners.appending(path: "current").path(percentEncoded: false)
        try FileManager.default.createSymbolicLink(
            atPath: current, withDestinationPath: "crossover-\(Self.rosetta.id)/CrossOver"
        )

        try sync(runners)
        #expect(holder(runners) == Self.rosetta.id)
        #expect((try? FileManager.default.destinationOfSymbolicLink(atPath: current)) == nil)

        try sync(runners)
        #expect(holder(runners) == Self.rosetta.id)
        #expect(toolList(runners)?.contains("notproton-fex\t\(Self.fex.id)\tfex\t") == true)
    }

    @Test("Without FEX support a 1.0 FEX install keeps its legacy name")
    func legacyFEXNameSurvivesWithoutFEX() throws {
        let runners = try makeRunners(cloning: [Self.fex])
        defer { try? FileManager.default.removeItem(at: runners) }
        try FileManager.default.createSymbolicLink(
            atPath: runners.appending(path: "current").path(percentEncoded: false),
            withDestinationPath: "crossover-\(Self.fex.id)/CrossOver"
        )
        let sync = {
            try CompatToolList.sync(
                runners: runners, bridge: runners.appending(path: "bridge"), file: runners.appending(path: "tools"),
                compatTools: runners.appending(path: "compatibilitytools.d"), fexAvailable: false
            )
        }

        try sync()
        #expect(holder(runners) == Self.fex.id)
        try sync()
        #expect(holder(runners) == Self.fex.id)
    }

    @Test("Setting up a second Preview leaves the legacy name where it is")
    func secondPreviewRenamesNothing() throws {
        let runners = try makeRunners(cloning: [Self.fex])
        defer { try? FileManager.default.removeItem(at: runners) }
        try FileManager.default.createSymbolicLink(
            atPath: runners.appending(path: "current").path(percentEncoded: false),
            withDestinationPath: "crossover-\(Self.fex.id)/CrossOver"
        )
        try sync(runners)
        #expect(holder(runners) == Self.fex.id)

        try FileManager.default.createDirectory(
            at: SupportPaths.clonedRoot(forBuild: Self.rosetta.id, runners: runners).appending(path: "lib/wine"),
            withIntermediateDirectories: true
        )
        try sync(runners)
        #expect(holder(runners) == Self.fex.id)
        #expect(toolList(runners)?.contains("notproton-preview\t\(Self.rosetta.id)\t") == true)
        #expect(toolList(runners)?.contains("notproton-fex-rosetta\t\(Self.fex.id)\t") == true)
    }

    @Test("A fresh install gives the legacy name to nobody")
    func freshInstallHasNoLegacyName() throws {
        let runners = try makeRunners(cloning: [Self.preview41069, Self.fex41069])
        defer { try? FileManager.default.removeItem(at: runners) }

        try sync(runners)
        #expect(holder(runners) == nil)
        #expect(toolList(runners)?.hasPrefix("notproton-fex-41069\t\(Self.fex41069.id)\tfex\t") == true)
        #expect(toolList(runners)?.contains("notproton-preview-41069\t\(Self.preview41069.id)\t") == true)
    }

    @Test("A 1.0.3 install keeps the legacy name on 41069")
    func legacyNameFollows41069() throws {
        let runners = try makeRunners(cloning: [Self.preview41069, Self.fex41069])
        defer { try? FileManager.default.removeItem(at: runners) }
        try FileManager.default.createSymbolicLink(
            atPath: runners.appending(path: "current").path(percentEncoded: false),
            withDestinationPath: "crossover-\(Self.preview41069.id)/CrossOver"
        )

        try sync(runners)
        #expect(holder(runners) == Self.preview41069.id)
        try sync(runners)
        #expect(holder(runners) == Self.preview41069.id)
        #expect(toolList(runners)?.contains("notproton-fex-41069\t\(Self.fex41069.id)\tfex\t") == true)
    }

    @Test("A Preview listed under its own name does not take the legacy name later")
    func ownNameSticks() throws {
        let runners = try makeRunners(cloning: [Self.rosetta, Self.fex])
        defer { try? FileManager.default.removeItem(at: runners) }
        try CompatToolList.contents(SupportedRunners.tools(for: [Self.rosetta, Self.fex], legacy: .nobody))
            .write(to: runners.appending(path: "tools"), atomically: true, encoding: .utf8)

        try sync(runners)
        #expect(holder(runners) == nil)
    }

    @Test("The single-build layout stays while Steam still runs a tool that reads it")
    func keepsLegacyLayoutForOldRunScript() throws {
        let runners = try makeRunners(cloning: [Self.fex])
        defer { try? FileManager.default.removeItem(at: runners) }
        let bridge = runners.appending(path: "bridge")
        let legacy = bridge.appending(path: "wine/x86_64-windows/ntdll.dll")
        try atomicReplace(legacy, with: Data("old".utf8), step: "test")
        let current = runners.appending(path: "current").path(percentEncoded: false)
        try FileManager.default.createSymbolicLink(
            atPath: current, withDestinationPath: "crossover-\(Self.fex.id)/CrossOver"
        )
        let run = runners.appending(path: "compatibilitytools.d/notproton/run")
        try atomicReplace(
            run, with: Data("CX_ROOT=\"$HOME/Library/Application Support/notproton/runners/current\"\n".utf8),
            step: "test"
        )

        _ = try prepare(Self.fex, runners: runners, calls: Calls())

        let fm = FileManager.default
        #expect(fm.fileExists(atPath: legacy.path(percentEncoded: false)))
        #expect((try? fm.destinationOfSymbolicLink(atPath: current)) != nil)

        try atomicReplace(run, with: Data("CX_ROOT=\"$np_support/runners/crossover-$np_build\"\n".utf8), step: "test")
        _ = try prepare(Self.fex, runners: runners, calls: Calls())
        #expect(!fm.fileExists(atPath: legacy.path(percentEncoded: false)))
        #expect((try? fm.destinationOfSymbolicLink(atPath: current)) == nil)
    }

    @Test("A build with no clone is refused without touching anything")
    func refusesMissingClone() throws {
        let runners = try makeRunners(cloning: [Self.rosetta])
        defer { try? FileManager.default.removeItem(at: runners) }

        let calls = Calls()
        let failure = try #require(throws: StepFailure.self) {
            try prepare(Self.fex, runners: runners, calls: calls)
        }

        #expect(failure.detail.contains("has not been set up"))
        #expect(calls.staged.isEmpty)
        #expect(toolList(runners) == nil)
    }

    @Test("Preparing is refused when CrossOver is not activated")
    func refusesUnlicensed() throws {
        let runners = try makeRunners(cloning: [Self.rosetta, Self.fex])
        defer { try? FileManager.default.removeItem(at: runners) }

        let calls = Calls()
        #expect(throws: StepFailure.self) {
            try prepare(Self.fex, runners: runners, calls: calls, license: Self.unlicensed)
        }

        #expect(calls.staged.isEmpty)
        #expect(toolList(runners) == nil)
    }

    @Test("Installed builds are supported clones that still have their payload")
    func installedBuildsListing() throws {
        let runners = try makeRunners(cloning: [Self.rosetta, Self.fex])
        defer { try? FileManager.default.removeItem(at: runners) }

        try FileManager.default.createDirectory(
            at: SupportPaths.clonedRoot(forBuild: "1.0.0.1", runners: runners)
                .appending(path: "lib/wine"),
            withIntermediateDirectories: true
        )
        try FileManager.default.removeItem(
            at: SupportPaths.clonedRoot(forBuild: Self.fex.id, runners: runners)
        )

        #expect(RunnerStore.installedBuilds(in: runners) == [Self.rosetta])
    }
}
