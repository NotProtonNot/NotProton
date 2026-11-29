import Foundation
import Testing

@testable import NotProtonApp

@Suite("Activation questions")
struct ActivationQuestionTests {

    @Test("An install that would build a tool asks before going ahead unactivated")
    func unactivatedInstallAsks() {
        #expect(
            SystemStatus.activationQuestion(.install, licensed: false, runner: .none)
                == .installUnlicensed
        )
    }

    @Test("An install asks nothing when the tool it would skip is already set up")
    func installWithToolAsksNothing() {
        #expect(
            SystemStatus.activationQuestion(
                .install, licensed: false, runner: .ready(builds: ["27.0.0.40921"])
            ) == nil
        )
    }

    @Test("An activated install goes straight ahead")
    func activatedInstallProceeds() {
        #expect(SystemStatus.activationQuestion(.install, licensed: true, runner: .none) == nil)
    }

    @Test("Setting up the tool asks whenever CrossOver is unactivated")
    func unactivatedToolAsks() {
        for runner in [RunnerState.none, .ready(builds: ["27.0.0.40921"])] {
            #expect(
                SystemStatus.activationQuestion(.compatibilityTool, licensed: false, runner: runner)
                    == .toolUnlicensed
            )
        }
    }

    @Test("Setting up the tool goes straight ahead when CrossOver is activated")
    func activatedToolProceeds() {
        #expect(
            SystemStatus.activationQuestion(.compatibilityTool, licensed: true, runner: .none)
                == nil
        )
    }

    @Test("An install that could not be checked is not treated as a refusal")
    func uncheckedProceeds() {
        #expect(SystemStatus.activationQuestion(.install, licensed: nil, runner: .none) == nil)
        #expect(
            SystemStatus.activationQuestion(.compatibilityTool, licensed: nil, runner: .none) == nil
        )
    }
}
