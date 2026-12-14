// I Love Logs

import Foundation

enum AppLog {

    static var file: URL { SupportPaths.support.appending(path: "app.log") }

    private static let sizeLimit = 512 * 1024

    private static let queue = DispatchQueue(label: "notproton.applog")

    private nonisolated(unsafe) static var isOn = false

    nonisolated(unsafe) static var echo: FileHandle?

    static func start() {
        queue.async {
            isOn = true
            try? FileManager.default.createDirectory(at: SupportPaths.support, withIntermediateDirectories: true)
            append("--- NotProton \(AppVersion.bundled) started ---\n")
        }
    }

    static func note(_ message: String) {
        let line = "\(Date().ISO8601Format()) \(message)\n"
        try? echo?.write(contentsOf: Data(line.utf8))
        queue.async { append(line) }
    }

    static func note(_ snapshot: StatusSnapshot) {
        var lines = [
            "state steam=\(describe(snapshot.steam))",
            "state steamRunning=\(snapshot.steamRunning) updatesBlocked=\(snapshot.updateBlocked) rumble=\(snapshot.rumbleEnabled) inputgen=\(snapshot.inputgenEnabled)",
            "state runner=\(describe(snapshot.runner))",
            "state installContent=\(snapshot.installContent)",
        ]

        if snapshot.crossOver.isEmpty {
            lines.append("state crossOver=none found")
        }
        for install in snapshot.crossOver {
            lines.append(
                "state crossOver \(install.name) version=\(install.releaseVersion ?? "unreadable") "
                    + "support=\(describe(install.support))"
                    + (install.isManual ? " chosen" : "")
                    + " at=\(install.bundle.path(percentEncoded: false))"
            )
        }

        let payload = snapshot.payload
        lines.append(
            "state payload staged=\(payload.present)/\(payload.expected) "
                + "overlayShim=\(payload.overlayShimPresent) "
                + "pluginHost=\(payload.pluginHostPresent) "
                + "iconmaker=\(payload.iconmakerPresent) "
                + "appinfo=\(payload.appinfoPresent) "
                + "ownlaunch=\(payload.ownlaunchPresent) "
                + "signatures=\(payload.signatureDatabase ?? "none") "
                + "legacycompat=\(payload.legacyCompatPresent)/\(payload.legacyCompatExpected)"
        )
        for entry in payload.missing {
            lines.append("state payload missing \(entry.origin) \(entry.path)")
        }
        if let problem = payload.manifestProblem {
            lines.append("state payload manifest problem: \(problem)")
        }

        for line in lines { note(line) }
    }

    private static func describe(_ steam: SteamDeployment) -> String {
        switch steam {
        case .steamMissing: "no Steam.app"
        case .notInstalled: "not installed"
        case .installed(let version): "installed \(version ?? "version unknown")"
        case .outdated(let deployed, let bundled): "outdated deployed=\(deployed) bundled=\(bundled)"
        case .foreign(let insert): "foreign insert \(insert)"
        }
    }

    private static func describe(_ runner: RunnerState) -> String {
        switch runner {
        case .none: "not set up"
        case .ready(let builds): "ready \(builds.joined(separator: ", "))"
        case .unpatched(_, let problems):
            "unpatched: \(problems.joined(separator: ", "))"
        }
    }

    private static func describe(_ support: CrossOverSupport) -> String {
        switch support {
        case .supported(let build): "supported \(build.id)"
        case .unsupportedBuild(let version): "unsupported build \(version)"
        case .unreadable: "unreadable"
        }
    }

    private static func append(_ line: String) {
        guard isOn else { return }
        let fm = FileManager.default
        guard fm.fileExists(atPath: SupportPaths.support.path(percentEncoded: false)) else { return }

        let path = file.path(percentEncoded: false)
        if let size = (try? fm.attributesOfItem(atPath: path))?[.size] as? Int, size > sizeLimit {
            try? fm.removeItem(at: file)
        }

        guard let data = line.data(using: .utf8) else { return }
        guard let handle = try? FileHandle(forWritingTo: file) else {
            try? data.write(to: file)
            return
        }
        defer { try? handle.close() }
        _ = try? handle.seekToEnd()
        try? handle.write(contentsOf: data)
    }
}
