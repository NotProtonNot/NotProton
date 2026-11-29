import Foundation
import Testing

@testable import NotProtonApp

@Suite("App version")
struct AppVersionTests {

    @Test("The version is never empty")
    func versionIsNeverEmpty() {
        #expect(!AppVersion.bundled.isEmpty)
        #expect(!AppVersion.fallback.isEmpty)
    }
}
