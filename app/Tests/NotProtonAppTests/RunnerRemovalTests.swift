import Foundation
import Testing

@testable import NotProtonApp

@Suite("Removing an installed build")
struct RunnerRemovalTests {

    private static let rosetta = SupportedRunners.all.first { $0.flavor == nil }!
    private static let fex = SupportedRunners.all.first { $0.flavor == "fex" }!

    private func makeRunners(cloning builds: [String]) throws -> URL {
        let runners = FileManager.default.temporaryDirectory
            .appending(path: "np-remove-\(UUID().uuidString)")
        for build in builds {
            try FileManager.default.createDirectory(
                at: SupportPaths.clonedRoot(forBuild: build, runners: runners)
                    .appending(path: "lib/wine"),
                withIntermediateDirectories: true
            )
        }
        return runners
    }

    private func remove(
        _ build: String, runners: URL, libraries: [SteamLibrary] = [], running: Bool = false
    ) throws -> Bool {
        try RunnerInstaller.removeClone(
            forBuild: build, runners: runners,
            bridge: runners.appending(path: "bridge"), toolList: runners.appending(path: "tools"),
            compatTools: runners.appending(path: "compatibilitytools.d"),
            libraries: libraries,
            running: { _ in running }
        )
    }

    @Test("Removing a build leaves nothing of it in the runners folder")
    func removalLeavesNothing() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id, Self.fex.id])
        defer { try? FileManager.default.removeItem(at: runners) }
        let fm = FileManager.default
        let leftover = runners.appending(path: ".crossover-\(Self.rosetta.id).removing/CrossOver")
        try fm.createDirectory(at: leftover, withIntermediateDirectories: true)

        _ = try remove(Self.rosetta.id, runners: runners)

        let left = try fm.contentsOfDirectory(atPath: runners.path(percentEncoded: false))
            .filter { $0.contains(Self.rosetta.id) }
        #expect(left.isEmpty)
        #expect(RunnerStore.clonedBuilds(in: runners) == [Self.fex.id])
    }

    @Test("Removing a build takes its variant runners and their scratch, and no other build's")
    func removalTakesOwnVariants() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id, Self.fex.id])
        defer { try? FileManager.default.removeItem(at: runners) }
        let fm = FileManager.default
        let own = ["crossover-\(Self.rosetta.id)+dxmt/CrossOver", ".crossover-\(Self.rosetta.id)+dxmt.new"]
        let other = ["crossover-\(Self.fex.id)+dxmt/CrossOver"]
        for path in own + other {
            try fm.createDirectory(at: runners.appending(path: path), withIntermediateDirectories: true)
        }
        try Data().write(to: runners.appending(path: ".crossover-\(Self.rosetta.id)+dxmt.lock"))

        _ = try remove(Self.rosetta.id, runners: runners)

        let left = try fm.contentsOfDirectory(atPath: runners.path(percentEncoded: false))
        #expect(left.filter { $0.contains("\(Self.rosetta.id)+") }.isEmpty)
        #expect(left.contains("crossover-\(Self.fex.id)+dxmt"))
        #expect(RunnerStore.clonedBuilds(in: runners) == [Self.fex.id])
    }

    @Test("A build whose variant runner is in use is not removed")
    func removalWaitsForVariant() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id])
        defer { try? FileManager.default.removeItem(at: runners) }
        let variant = runners.appending(path: "crossover-\(Self.rosetta.id)+dxmt")
        try FileManager.default.createDirectory(
            at: variant.appending(path: "CrossOver"), withIntermediateDirectories: true)

        #expect(throws: (any Error).self) {
            try RunnerInstaller.removeClone(
                forBuild: Self.rosetta.id, runners: runners,
                bridge: runners.appending(path: "bridge"), toolList: runners.appending(path: "tools"),
                compatTools: runners.appending(path: "compatibilitytools.d"),
                libraries: [],
                running: { $0.lastPathComponent == variant.lastPathComponent }
            )
        }
        #expect(RunnerInstaller.hasClone(forBuild: Self.rosetta.id, runners: runners))
    }

    @Test("Removing a build also clears what an earlier failed removal of another build left")
    func removalClearsOtherLeftovers() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id])
        defer { try? FileManager.default.removeItem(at: runners) }
        let fm = FileManager.default
        let leftover = runners.appending(path: ".crossover-\(Self.fex.id).removing/CrossOver")
        try fm.createDirectory(at: leftover, withIntermediateDirectories: true)

        _ = try remove(Self.rosetta.id, runners: runners)

        #expect(try fm.contentsOfDirectory(atPath: runners.path(percentEncoded: false))
            .filter { $0.hasSuffix(".removing") }.isEmpty)
    }

    @Test("A removal whose tool list cannot be written puts the build back")
    func failedSyncRestoresBuild() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id, Self.fex.id])
        defer { try? FileManager.default.removeItem(at: runners) }
        let fm = FileManager.default
        try fm.createDirectory(at: runners.appending(path: "tools/blocked"), withIntermediateDirectories: true)
        let staged = runners.appending(path: "bridge/wine/\(Self.rosetta.id)/x86_64-windows/ntdll.dll")
        try fm.createDirectory(at: staged.deletingLastPathComponent(), withIntermediateDirectories: true)
        try Data("patched".utf8).write(to: staged)

        #expect(throws: (any Error).self) { try remove(Self.rosetta.id, runners: runners) }
        #expect(fm.fileExists(atPath: staged.path(percentEncoded: false)))

        #expect(RunnerStore.clonedBuilds(in: runners) == [Self.fex.id, Self.rosetta.id].sorted())
        #expect(RunnerInstaller.hasClone(forBuild: Self.rosetta.id, runners: runners))
        #expect(try fm.contentsOfDirectory(atPath: runners.path(percentEncoded: false))
            .filter { $0.hasSuffix(".removing") }.isEmpty)
    }

    @Test("Removing a build deletes its prefix templates in every library and keeps the others")
    func removesThatBuildsTemplates() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id, Self.fex.id])
        defer { try? FileManager.default.removeItem(at: runners) }
        let fm = FileManager.default
        let libraries = ["internal", "external"].map {
            SteamLibrary(root: runners.appending(path: "libraries/\($0)"))
        }
        for library in libraries {
            for build in [Self.rosetta.id, Self.fex.id] {
                for template in SupportPaths.prefixTemplates(forBuild: build, in: library) {
                    try fm.createDirectory(
                        at: template.appending(path: "pfx/drive_c"), withIntermediateDirectories: true)
                }
            }
        }

        _ = try remove(Self.rosetta.id, runners: runners, libraries: libraries)

        for library in libraries {
            let left = try fm.contentsOfDirectory(
                atPath: library.compatdata.appending(path: SupportPaths.prefixTemplateFolder)
                    .path(percentEncoded: false)
            ).sorted()
            #expect(left == SupportPaths.prefixTemplates(forBuild: Self.fex.id, in: library)
                .map(\.lastPathComponent).sorted())
        }
    }

    @Test("Removing a build also clears templates left by builds removed while their drive was away")
    func removesTemplatesOfBuildsAlreadyGone() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id, Self.fex.id])
        defer { try? FileManager.default.removeItem(at: runners) }
        let fm = FileManager.default
        let library = SteamLibrary(root: runners.appending(path: "libraries/external"))
        let gone = SupportPaths.prefixTemplates(forBuild: "26.3.0.39832", in: library)
        for template in gone {
            try fm.createDirectory(at: template.appending(path: "pfx"), withIntermediateDirectories: true)
        }

        _ = try remove(Self.rosetta.id, runners: runners, libraries: [library])

        for template in gone { #expect(!fm.fileExists(atPath: template.path(percentEncoded: false))) }
    }

    @Test("A template is named by the build and the unix arch, under notproton-template")
    func templateNamesMatchTheScript() throws {
        let library = SteamLibrary(root: URL(filePath: "/L"))
        let repo = URL(filePath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent()
            .deletingLastPathComponent().deletingLastPathComponent()
        let script = try String(contentsOf: repo.appending(path: "dylib/feats/compat_run.sh"), encoding: .utf8)
        let expression = try #require(script.firstMatch(of: #/runner_id="([^"]+)"/#)).1
        let cache = script.split(separator: "\n").first { $0.contains("template_cache=\"") }
        #expect(cache?.contains("$(dirname \"$STEAM_COMPAT_DATA_PATH\")/\(SupportPaths.prefixTemplateFolder)\"") == true)
        let template = script.split(separator: "\n").first { $0.contains("template_dir=\"") }
        #expect(template?.contains("template_dir=\"$template_cache/$runner_id$np_variant_key\"") == true)
        #expect(script.contains("np_variant_key=${np_v_stem##*/crossover-\"$np_build\"}"))
        let names = ["x86_64-unix", "aarch64-unix"].map { arch in
            expression.replacingOccurrences(of: "$np_build", with: "27.0.0.40921-fex")
                .replacingOccurrences(of: "${wine_unix##*/}", with: arch)
        }
        #expect(SupportPaths.prefixTemplates(forBuild: "27.0.0.40921-fex", in: library).map(\.path)
            == names.map { library.compatdata.appending(path: SupportPaths.prefixTemplateFolder).appending(path: $0).path })
    }

    @Test("A build with a game still running on it is not removed")
    func keepsRunningBuild() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id])
        defer { try? FileManager.default.removeItem(at: runners) }

        #expect(throws: StepFailure.self) { try remove(Self.rosetta.id, runners: runners, running: true) }
        #expect(RunnerInstaller.hasClone(forBuild: Self.rosetta.id, runners: runners))
    }

    @Test("A process runs from a clone only when its executable sits inside it")
    func readsRunningExecutables() throws {
        let dir = FileManager.default.temporaryDirectory.appending(path: "np-ps-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: dir) }
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        let ps = dir.appending(path: "ps")
        try """
            #!/bin/sh
            echo "/launchd"
            echo "/R/crossover-26.3.0.39832/CrossOver/CrossOver-Hosted Application/wineserver"
            """.write(to: ps, atomically: true, encoding: .utf8)
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: ps.path(percentEncoded: false))
        let path = ps.path(percentEncoded: false)

        #expect(RunnerInstaller.isRunning(from: URL(filePath: "/R/crossover-26.3.0.39832"), ps: path))
        #expect(!RunnerInstaller.isRunning(from: URL(filePath: "/R/crossover-26.3.0"), ps: path))
        #expect(!RunnerInstaller.isRunning(from: URL(filePath: "/R/crossover-27.0.0.40921"), ps: path))
        #expect(RunnerInstaller.isRunning(from: URL(filePath: "/R/x"), ps: "/nonexistent/ps"))
    }

    @Test("Any build can be removed, and its tools and staged copies go with it")
    func removesBuild() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id, Self.fex.id])
        defer { try? FileManager.default.removeItem(at: runners) }
        let bridge = runners.appending(path: "bridge")
        let staged = NtdllPatcher.stagedCopy(of: .x86_64Windows, build: Self.fex.id, in: bridge)
        try atomicReplace(staged, with: Data("fex".utf8), step: "test")

        #expect(try remove(Self.fex.id, runners: runners))

        #expect(!RunnerInstaller.hasClone(forBuild: Self.fex.id, runners: runners))
        #expect(RunnerInstaller.hasClone(forBuild: Self.rosetta.id, runners: runners))
        #expect(!FileManager.default.fileExists(atPath: staged.path(percentEncoded: false)))
        let list = try String(contentsOf: runners.appending(path: "tools"), encoding: .utf8)
        #expect(list == CompatToolList.contents(SupportedRunners.tools(for: [Self.rosetta])))

        #expect(try remove(Self.rosetta.id, runners: runners))
        #expect(try String(contentsOf: runners.appending(path: "tools"), encoding: .utf8).isEmpty)
    }

    @Test("A build with no clone reports rather than succeeding quietly")
    func refusesMissingBuild() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id])
        defer { try? FileManager.default.removeItem(at: runners) }

        #expect(throws: StepFailure.self) {
            try remove(Self.fex.id, runners: runners)
        }
    }

    @Test("A supported build whose payload never finished copying is listed as damaged")
    func damagedCloneIsListed() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id])
        defer { try? FileManager.default.removeItem(at: runners) }

        try FileManager.default.createDirectory(
            at: SupportPaths.clonedRoot(forBuild: Self.fex.id, runners: runners),
            withIntermediateDirectories: true
        )

        #expect(RunnerStore.damagedClones(in: runners) == [Self.fex.id])
        #expect(RunnerStore.orphanedClones(in: runners).isEmpty)
        #expect(RunnerStore.installedBuilds(in: runners).map(\.id) == [Self.rosetta.id])
    }

    @Test("Every clone on disk lands in exactly one of the three lists")
    func cloneListsPartition() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id, "1.2.3.4567"])
        defer { try? FileManager.default.removeItem(at: runners) }

        try FileManager.default.createDirectory(
            at: SupportPaths.clonedRoot(forBuild: Self.fex.id, runners: runners),
            withIntermediateDirectories: true
        )

        let installed = RunnerStore.installedBuilds(in: runners).map(\.id)
        let damaged   = RunnerStore.damagedClones(in: runners)
        let orphaned  = RunnerStore.orphanedClones(in: runners)
        let all       = installed + damaged + orphaned

        #expect(Set(all) == Set(RunnerStore.clonedBuilds(in: runners)))
        #expect(all.count == Set(all).count)
    }

    @Test("Clones of unsupported versions are listed apart from installed builds")
    func orphanedClonesAreFound() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id, "1.2.3.4567"])
        defer { try? FileManager.default.removeItem(at: runners) }

        #expect(RunnerStore.orphanedClones(in: runners) == ["1.2.3.4567"])
        #expect(RunnerStore.installedBuilds(in: runners).map(\.id) == [Self.rosetta.id])
    }

    @Test("An orphaned clone can be removed")
    func removesOrphanedClone() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id, "1.2.3.4567"])
        defer { try? FileManager.default.removeItem(at: runners) }

        _ = try remove("1.2.3.4567", runners: runners)

        #expect(RunnerStore.orphanedClones(in: runners).isEmpty)
        #expect(RunnerInstaller.hasClone(forBuild: Self.rosetta.id, runners: runners))
    }

    @Test("A clone's size counts the bytes it occupies")
    func measuresCloneSize() throws {
        let runners = try makeRunners(cloning: [Self.rosetta.id])
        defer { try? FileManager.default.removeItem(at: runners) }
        let file = SupportPaths.clonedRoot(forBuild: Self.rosetta.id, runners: runners)
            .appending(path: "lib/wine/blob")
        try Data(repeating: 0, count: 64 * 1024).write(to: file)

        #expect(RunnerStore.cloneSize(forBuild: Self.rosetta.id, runners: runners) >= 64 * 1024)
    }
}
