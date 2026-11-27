import Foundation

enum RumbleSetting {
    static func isEnabled(marker: URL = SupportPaths.rumbleOff) -> Bool {
        !FileManager.default.fileExists(atPath: marker.path(percentEncoded: false))
    }

    static func set(_ enabled: Bool, marker: URL = SupportPaths.rumbleOff) throws {
        let path = marker.path(percentEncoded: false)
        try WriteRefused.catching(path) {
            if enabled {
                guard FileManager.default.fileExists(atPath: path) else { return }
                try FileManager.default.removeItem(at: marker)
            } else {
                try FileManager.default.createDirectory(
                    at: marker.deletingLastPathComponent(), withIntermediateDirectories: true
                )
                try Data().write(to: marker)
            }
        }
    }
}
