// Prefix rebuild feature, experimental, blah blah.

import Foundation

// What the Compatibility page shows while a rebuild runs. The raw values are what
// notproton-rebuild holds, which the dylib reads.
enum RebuildPhase: String {
    case settingUp = "setup"
    case copying = "copy"
    case finishing = "finish"
}

extension PrefixTools {
    @discardableResult
    static func recreate(
        _ prefix: WinePrefix,
        as tool: InstalledTool,
        runners: URL = SupportPaths.runners,
        now: Date = .now,
        keepBackup: Bool = true,
        compatTools: URL = SupportPaths.Steam.compatTools,
        progress: (RebuildPhase) -> Void = { _ in }
    ) throws -> URL? {
        try rebuild(
            prefix, runner: SupportPaths.clonedRoot(forBuild: tool.build, runners: runners),
            flavor: tool.tool.flavor, now: now, keepBackup: keepBackup, record: tool,
            template: { RebuildTemplate.prepare(for: prefix, tool: tool, compatTools: compatTools) },
            progress: progress
        )
    }

    @discardableResult
    static func recreate(
        _ prefix: WinePrefix,
        runner: URL,
        flavor: CompatTool.Flavor = .fex,
        now: Date = .now,
        keepBackup: Bool = true,
        template: RebuildTemplate? = nil
    ) throws -> URL? {
        try rebuild(prefix, runner: runner, flavor: flavor, now: now, keepBackup: keepBackup, template: { template })
    }

    private static func rebuild(
        _ prefix: WinePrefix, runner: URL, flavor: CompatTool.Flavor,
        now: Date, keepBackup: Bool, record: InstalledTool? = nil, template: () -> RebuildTemplate?,
        progress: (RebuildPhase) -> Void = { _ in }
    ) throws -> URL? {
        guard let claim = PrefixStore.claim(prefix) else {
            throw StepFailure(
                step: String(localized: "Recreate prefix"),
                detail: String(localized: "\(prefix.title) is running. Quit the game first.")
            )
        }
        defer { claim.release() }

        if let held = PrefixStore.backups(of: prefix).last,
            !FileManager.default.fileExists(
                atPath: prefix.pfx.appending(path: "user.reg").path(percentEncoded: false))
        {
            throw StepFailure(
                step: String(localized: "Recreate prefix"),
                detail: String(localized: "\(held.path(percentEncoded: false)) is left from a rebuild that did not finish and may hold the only copy of the saves. Move it somewhere safe, then try again.")
            )
        }

        let loader = loader(runner: runner, flavor: flavor)
        guard FileManager.default.isExecutableFile(atPath: loader.path(percentEncoded: false)) else {
            throw StepFailure(
                step: String(localized: "Recreate prefix"),
                detail: String(localized: "No compatibility tool at \(loader.path(percentEncoded: false)). Use Set Up Compatibility Tool first.")
            )
        }

        let fm = FileManager.default
        let fresh = prefix.root.appending(path: "pfx.rebuild")
        if fm.fileExists(atPath: fresh.path(percentEncoded: false)) {
            try fm.removeItem(at: fresh)
        }
        defer { try? fm.removeItem(at: fresh) }

        progress(.settingUp)
        if let template = template(), template.clone(into: fresh, compatdata: prefix.root.deletingLastPathComponent()) {
            layOutProfile(in: fresh)
        } else {
            try fm.createDirectory(at: fresh, withIntermediateDirectories: true)
            var environment = environment(prefix: prefix, runner: runner, flavor: flavor)
            environment["WINEPREFIX"] = fresh.path(percentEncoded: false)
            layOutProfile(in: fresh)
            _ = try Shell.check(loader.path(percentEncoded: false), ["wineboot", "--init"], environment: environment)
            // Its wineserver writes the fresh registry on exit, which would land on the carried user.reg
            _ = try? Shell.run(layout(runner: runner, flavor: flavor).server.path(percentEncoded: false), ["-w"], environment: environment)
        }

        progress(.copying)
        let carry = Carry(from: prefix.pfx, to: fresh)
        carry.userData()
        carry.strayFolders()
        if prefix.isShortcut {
            carry.installedPrograms()
            carry.machineSoftware()
        }

        if let first = carry.lost.first {
            AppLog.note("rebuild \(prefix.appID) refused, did not carry: \(carry.lost.joined(separator: ", "))")
            throw StepFailure(
                step: String(localized: "Recreate prefix"),
                detail: String(localized: "\(first) could not be copied out of the prefix. The prefix has been left as it was and nothing has been lost. Check free space and permissions, then try again.")
            )
        }

        progress(.finishing)
        let parked = fm.fileExists(atPath: prefix.pfx.path(percentEncoded: false))
        let previous = backupSlot(in: prefix.root, at: now)
        // compat_run.sh restores a pfx.replaced left by a crash between these renames
        let replaced = prefix.root.appending(path: "pfx.replaced.\(getpid())")
        if parked {
            try fm.moveItem(at: prefix.pfx, to: replaced)
        }
        do {
            try fm.moveItem(at: fresh, to: prefix.pfx)
        } catch {
            if parked { try? fm.moveItem(at: replaced, to: prefix.pfx) }
            throw error
        }
        if parked {
            try fm.moveItem(at: replaced, to: previous)
        }
        if let record { try writeBuildRecord(record, for: prefix) }
        guard parked else { return nil }
        guard keepBackup else {
            try? fm.removeItem(at: previous)
            return nil
        }
        return previous
    }

    @discardableResult
    static func backUp(_ prefix: WinePrefix, now: Date = .now) throws -> URL {
        guard let claim = PrefixStore.claim(prefix) else {
            throw StepFailure(
                step: String(localized: "Back up prefix"),
                detail: String(localized: "\(prefix.title) is running. Quit the game first.")
            )
        }
        defer { claim.release() }

        let fm = FileManager.default
        guard fm.fileExists(atPath: prefix.pfx.path(percentEncoded: false)) else {
            throw StepFailure(
                step: String(localized: "Back up prefix"),
                detail: String(localized: "\(prefix.title) does not appear to have a prefix to back up.")
            )
        }

        let slot = backupSlot(in: prefix.root, at: now)
        do {
            try fm.copyItem(at: prefix.pfx, to: slot)
        } catch {
            try? fm.removeItem(at: slot)
            throw error
        }
        return slot
    }

    private static func backupSlot(in root: URL, at now: Date) -> URL {
        let stamp = PrefixStore.backupClock().string(from: now)

        let fm = FileManager.default
        var slot = root.appending(path: "\(PrefixStore.backupPrefix)-\(stamp)")
        var next = 2
        while fm.fileExists(atPath: slot.path(percentEncoded: false)) {
            slot = root.appending(path: "\(PrefixStore.backupPrefix)-\(stamp)-\(next)")
            next += 1
        }
        return slot
    }

    private static func layOutProfile(in fresh: URL) {
        let fm = FileManager.default
        let users = fresh.appending(path: "drive_c/users")
        let profile = users.appending(path: "steamuser")
        try? fm.createDirectory(at: profile, withIntermediateDirectories: true)

        for folder in [
            "Documents", "Desktop", "Downloads", "Music", "Pictures", "Videos", "Templates",
            "AppData/Local", "AppData/Roaming",
        ] {
            try? fm.createDirectory(
                at: profile.appending(path: folder), withIntermediateDirectories: true)
        }

        for (legacy, target) in [
            ("Local Settings/Application Data", "../AppData/Local"),
            ("Application Data", "./AppData/Roaming"),
            ("My Documents", "./Documents"),
        ] {
            let link = profile.appending(path: legacy)
            try? fm.createDirectory(
                at: link.deletingLastPathComponent(), withIntermediateDirectories: true)
            try? fm.createSymbolicLink(
                atPath: link.path(percentEncoded: false), withDestinationPath: target)
        }
        try? fm.createSymbolicLink(
            atPath: users.appending(path: "crossover").path(percentEncoded: false),
            withDestinationPath: "steamuser")
    }
}

struct RebuildTemplate: Equatable, Sendable {
    let name: String
    let readySum: String

    init?(name: String, readySum: String) {
        guard SupportPaths.isPrefixTemplateName(name), readySum.wholeMatch(of: #/[0-9a-f]{64}/#) != nil
        else { return nil }
        self.name = name
        self.readySum = readySum
    }

    static func prepare(for prefix: WinePrefix, tool: InstalledTool, compatTools: URL) -> RebuildTemplate? {
        let run = compatTools.appending(path: tool.name).appending(path: "run").path(percentEncoded: false)
        guard FileManager.default.isExecutableFile(atPath: run) else { return nil }
        let environment = [
            "HOME": NSHomeDirectory(),
            "TMPDIR": ProcessInfo.processInfo.environment["TMPDIR"] ?? "/tmp",
            "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
            "STEAM_COMPAT_DATA_PATH": prefix.root.path(percentEncoded: false),
        ]
        guard let result = try? Shell.run(run, ["prepare-template"], environment: environment), result.succeeded else {
            AppLog.note("rebuild \(prefix.appID) has no template from \(tool.name)")
            return nil
        }
        let want = SupportPaths.prefixTemplateName(forBuild: tool.build, flavor: tool.tool.flavor)
        for line in result.stdout.split(separator: "\n") {
            let parts = line.split(separator: " ")
            guard parts.count == 3, parts[0] == "template" else { continue }
            guard parts[1] == want else {
                AppLog.note("rebuild \(prefix.appID) was offered the \(parts[1]) template, not \(want)")
                return nil
            }
            return RebuildTemplate(name: want, readySum: String(parts[2]))
        }
        return nil
    }

    // false means wineboot builds the prefix instead.
    func clone(into fresh: URL, compatdata: URL, wait: TimeInterval = 2) -> Bool {
        let fm = FileManager.default
        let lock = open(compatdata.appending(path: SupportPaths.prefixTemplateLock).path(percentEncoded: false),
                        O_RDWR | O_NOFOLLOW | O_CLOEXEC)
        guard lock >= 0 else { return refuse("no template lock") }
        defer { FileLock.release(lock) }
        var held = flock(lock, LOCK_EX | LOCK_NB) == 0
        let deadline = ProcessInfo.processInfo.systemUptime + wait
        while !held && errno == EWOULDBLOCK && ProcessInfo.processInfo.systemUptime < deadline {
            Thread.sleep(forTimeInterval: 0.05)
            held = flock(lock, LOCK_EX | LOCK_NB) == 0
        }
        guard held else { return refuse("templates are busy") }

        let cache = compatdata.appending(path: SupportPaths.prefixTemplateFolder)
        let slot = cache.appending(path: name)
        let pfx = slot.appending(path: "pfx"), ready = slot.appending(path: "ready")
        guard [cache, slot, pfx, ready].allSatisfy({
            (try? $0.resourceValues(forKeys: [.isSymbolicLinkKey]))?.isSymbolicLink == false
        }) else { return refuse("a link or a missing file in the template") }
        guard Digest.sha256IfPresent(ready) == readySum else { return refuse("the template changed") }
        let registry = (try? pfx.appending(path: "system.reg").resourceValues(forKeys: [.fileSizeKey]))?.fileSize
        guard (registry ?? 0) > 0 else { return refuse("the template has no registry") }
        do {
            try fm.copyItem(at: pfx, to: fresh)
        } catch {
            try? fm.removeItem(at: fresh)
            return refuse("copying it failed: \(error.localizedDescription)")
        }
        AppLog.note("rebuild cloned the prefix from the \(name) template")
        return true
    }

    private func refuse(_ why: String) -> Bool {
        AppLog.note("rebuild skipped the \(name) template, \(why)")
        return false
    }
}

private final class Carry {
    private let old: URL
    private let fresh: URL
    private let fm = FileManager.default

    private(set) var lost: [String] = []

    private var carried: Set<String> = []

    private var pendingLinks: [(from: URL, to: URL)] = []

    init(from old: URL, to fresh: URL) {
        self.old = old
        self.fresh = fresh
    }

    func userData() {
        let source = old.appending(path: "drive_c/users")
        let destination = fresh.appending(path: "drive_c/users")

        let profiles = realEntries(in: source).filter(directoryExists)
        for profile in profiles {
            merge(profile, into: landing(forProfile: profile, under: destination))
        }
        for link in pendingLinks { carryLinks(from: link.from, to: link.to) }
        carryLinks(from: source, to: destination)

        let registry = old.appending(path: "user.reg")
        guard fm.fileExists(atPath: registry.path(percentEncoded: false)) else { return }
        let landing = fresh.appending(path: "user.reg")
        try? fm.removeItem(at: landing)
        attempt(registry) { try fm.copyItem(at: registry, to: landing) }
    }

    func strayFolders() {
        strays(in: "drive_c")
    }

    func installedPrograms() {
        for folder in ["Program Files", "Program Files (x86)", "ProgramData"] {
            let source = old.appending(path: "drive_c/\(folder)")
            let destination = fresh.appending(path: "drive_c/\(folder)")
            if directoryExists(destination) { fill(destination, from: source) }
        }
    }

    private func fill(_ destination: URL, from source: URL) {
        guard directoryExists(source) else { return }
        var have: [String: URL] = [:]
        for entry in (try? fm.contentsOfDirectory(
            at: destination, includingPropertiesForKeys: nil, options: [])) ?? []
        {
            have[entry.lastPathComponent.lowercased()] = entry
        }
        var entries: [URL] = []
        attempt(source) {
            entries = try fm.contentsOfDirectory(
                at: source, includingPropertiesForKeys: [.isSymbolicLinkKey], options: [])
        }
        for entry in entries {
            guard let landing = have[entry.lastPathComponent.lowercased()] else {
                attempt(entry) {
                    try fm.copyItem(at: entry, to: destination.appending(path: entry.lastPathComponent))
                }
                continue
            }
            let link = (try? entry.resourceValues(forKeys: [.isSymbolicLinkKey]))?.isSymbolicLink == true
            let freshLink = (try? landing.resourceValues(forKeys: [.isSymbolicLinkKey]))?.isSymbolicLink == true
            if !link, !freshLink, directoryExists(entry), directoryExists(landing) {
                fill(landing, from: entry)
            }
        }
    }

    func machineSoftware() {
        let source = old.appending(path: "system.reg")
        let landing = fresh.appending(path: "system.reg")
        guard fm.fileExists(atPath: source.path(percentEncoded: false)) else { return }
        var was = "", now = ""
        attempt(source) { was = try String(contentsOf: source, encoding: .isoLatin1) }
        attempt(landing) { now = try String(contentsOf: landing, encoding: .isoLatin1) }
        guard lost.isEmpty else { return }

        let have = Set(Self.registryKeys(now).compactMap { Self.vendor(of: $0.name) })
        let missing = Self.registryKeys(was).filter { key in
            Self.vendor(of: key.name).map { !have.contains($0) } ?? false
        }
        guard !missing.isEmpty else { return }
        let text = (now.hasSuffix("\n") ? now : now + "\n") + "\n"
            + missing.map(\.text).joined(separator: "\n") + "\n"
        attempt(landing) { try text.write(to: landing, atomically: true, encoding: .isoLatin1) }
    }

    static func registryKeys(_ text: String) -> [(name: String, text: String)] {
        var keys: [(name: String, lines: [Substring])] = []
        for line in text.split(separator: "\n", omittingEmptySubsequences: false) {
            if line.hasPrefix("["), let close = line.lastIndex(of: "]") {
                keys.append((String(line[line.index(after: line.startIndex)..<close]), [line]))
            } else if !keys.isEmpty {
                keys[keys.count - 1].lines.append(line)
            }
        }
        return keys.map { key in
            var lines = key.lines
            while let last = lines.last, last.trimmingCharacters(in: .whitespaces).isEmpty {
                lines.removeLast()
            }
            return (key.name, lines.joined(separator: "\n"))
        }
    }

    static func vendor(of key: String) -> String? {
        let parts = key.lowercased().components(separatedBy: "\\\\")
        guard parts.count >= 2, parts[0] == "software" else { return nil }
        if parts[1] == "wow6432node" {
            return parts.count >= 3 ? parts[0...2].joined(separator: "\\") : nil
        }
        return parts[0...1].joined(separator: "\\")
    }

    private func strays(in folder: String) {
        let source = old.appending(path: folder)
        let destination = fresh.appending(path: folder)
        guard directoryExists(source) else { return }
        let template = Set(
            ((try? fm.contentsOfDirectory(atPath: destination.path(percentEncoded: false))) ?? [])
                .map { $0.lowercased() })
        var names: [String] = []
        attempt(source) {
            names = try fm.contentsOfDirectory(atPath: source.path(percentEncoded: false))
        }
        for name in names where !template.contains(name.lowercased()) {
            let stray = source.appending(path: name)
            attempt(stray) {
                try fm.copyItem(at: stray, to: destination.appending(path: name))
            }
        }
    }

    private func attempt(_ source: URL, _ work: () throws -> Void) {
        do { try work() } catch { lost.append(source.path(percentEncoded: false)) }
    }

    private func landing(forProfile profile: URL, under users: URL) -> URL {
        let name = profile.lastPathComponent
        let shared = name == "crossover" || name == "steamuser"
        return users.appending(path: shared ? "steamuser" : name)
    }

    private func merge(_ source: URL, into landing: URL) {
        if isBrokenLink(landing) { try? fm.removeItem(at: landing) }
        guard !escapes(landing) else {
            park(source, beside: landing)
            return
        }
        var landingIsDirectory: ObjCBool = false
        let occupied = fm.fileExists(
            atPath: landing.path(percentEncoded: false), isDirectory: &landingIsDirectory)

        guard directoryExists(source) else {
            if occupied {
                guard !landingIsDirectory.boolValue else {
                    park(source, beside: landing)
                    return
                }
                guard carried.insert(identity(of: landing)).inserted else {
                    park(source, beside: landing)
                    return
                }
                try? fm.removeItem(at: landing)
            } else {
                carried.insert(identity(of: landing))
            }
            attempt(source) { try fm.copyItem(at: source, to: landing) }
            return
        }
        if !occupied {
            attempt(source) {
                try fm.createDirectory(at: landing, withIntermediateDirectories: true)
            }
            carried.insert(identity(of: landing))
        } else if !landingIsDirectory.boolValue {
            park(source, beside: landing)
            return
        } else if carried.contains(identity(of: landing)) {
            park(source, beside: landing)
            return
        }
        for entry in realEntries(in: source) {
            merge(entry, into: landing.appending(path: entry.lastPathComponent))
        }
        pendingLinks.append((from: source, to: landing))
    }

    private func park(_ source: URL, beside landing: URL) {
        let parent = landing.deletingLastPathComponent()
        var name = landing.lastPathComponent + " BACKUP"
        var next = 2
        while fm.fileExists(atPath: parent.appending(path: name).path(percentEncoded: false)) {
            name = landing.lastPathComponent + " BACKUP \(next)"
            next += 1
        }
        attempt(source) { try fm.copyItem(at: source, to: parent.appending(path: name)) }
    }

    private func identity(of landing: URL) -> String {
        landing.deletingLastPathComponent().resolvingSymlinksInPath()
            .appending(path: landing.lastPathComponent).path(percentEncoded: false)
    }

    private func isBrokenLink(_ url: URL) -> Bool {
        let values = try? url.resourceValues(forKeys: [.isSymbolicLinkKey])
        guard values?.isSymbolicLink == true else { return false }
        return !fm.fileExists(atPath: url.path(percentEncoded: false))
    }

    private func escapes(_ landing: URL) -> Bool {
        let values = try? landing.resourceValues(forKeys: [.isSymbolicLinkKey])
        guard values?.isSymbolicLink == true else { return false }
        let inside = fresh.resolvingSymlinksInPath().pathComponents
        return !landing.resolvingSymlinksInPath().pathComponents.starts(with: inside)
    }

    private func directoryExists(_ url: URL) -> Bool {
        var isDirectory: ObjCBool = false
        let found = fm.fileExists(
            atPath: url.path(percentEncoded: false), isDirectory: &isDirectory)
        return found && isDirectory.boolValue
    }

    private func realEntries(in url: URL) -> [URL] {
        guard directoryExists(url) else { return [] }
        var found: [URL] = []
        attempt(url) {
            found = try fm.contentsOfDirectory(
                at: url,
                includingPropertiesForKeys: [.isDirectoryKey, .isSymbolicLinkKey],
                options: []
            )
        }
        return found
            .filter { entry in
                (try? entry.resourceValues(forKeys: [.isSymbolicLinkKey]))?.isSymbolicLink != true
            }
            .sorted { $0.lastPathComponent < $1.lastPathComponent }
    }

    private func carryLinks(from old: URL, to fresh: URL) {
        guard directoryExists(old) else { return }
        var entries: [URL] = []
        attempt(old) {
            entries = try fm.contentsOfDirectory(
                at: old, includingPropertiesForKeys: [.isSymbolicLinkKey], options: [])
        }
        for entry in entries {
            let values = try? entry.resourceValues(forKeys: [.isSymbolicLinkKey])
            guard values?.isSymbolicLink == true else { continue }
            let landing = fresh.appending(path: entry.lastPathComponent)
            guard !fm.fileExists(atPath: landing.path(percentEncoded: false)) else { continue }
            guard let points = try? fm.destinationOfSymbolicLink(
                atPath: entry.path(percentEncoded: false)) else { continue }
            attempt(entry) {
                try fm.createSymbolicLink(atPath: landing.path(percentEncoded: false),
                                          withDestinationPath: points)
            }
        }
    }
}
