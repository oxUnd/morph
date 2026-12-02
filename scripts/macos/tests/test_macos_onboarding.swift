import AppKit

func runUntil(_ condition: () -> Bool, timeout: TimeInterval = 2) {
    let deadline = ProcessInfo.processInfo.systemUptime + timeout
    while !condition() && ProcessInfo.processInfo.systemUptime < deadline {
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.01))
    }
    precondition(condition(), "Onboarding did not reach the expected state")
}

func terminalSelectionTests(_ preferences: UserDefaults, terminals: [LauncherTerminal]) throws {
    let kitty = terminals[0]
    let iterm = terminals[1]
    let ghostty = terminals[2]
    precondition(preferredTerminal(in: terminals, identifier: nil) == kitty)
    precondition(preferredTerminal(in: terminals, identifier: "missing-terminal") == kitty)
    precondition(preferredTerminal(in: terminals, identifier: ghostty.bundleIdentifier) == ghostty)
    precondition(preferredTerminal(in: [iterm], identifier: ghostty.bundleIdentifier) == iterm)
    precondition(preferredTerminal(in: [], identifier: kitty.bundleIdentifier) == nil)

    let controller = LaunchWindow(loadConfigurationsOnStart: false, preferences: preferences)
    controller.environmentSetup.terminalApplications = terminals
    controller.environmentSetup.terminalApplication = kitty
    controller.environmentSetup.ready = true
    controller.refreshTerminalPicker()
    precondition(controller.terminalPicker.itemTitles == ["Kitty", "iTerm2", "Ghostty"])
    precondition(controller.terminalPicker.isEnabled)
    controller.terminalPicker.selectItem(at: 2)
    controller.terminalChanged(nil)
    precondition(controller.environmentSetup.terminalApplication == ghostty)
    precondition(controller.environmentSetup.terminalName == "Ghostty")
    precondition(controller.terminalPicker.toolTip == ghostty.applicationURL.path)
    precondition(preferences.string(forKey: "lastTerminal") == ghostty.bundleIdentifier)

    /* Saving freezes the selected terminal; a single installation needs no choice. */
    controller.setSaving(true)
    precondition(!controller.terminalPicker.isEnabled)
    controller.environmentSetup.selectTerminal(kitty)
    precondition(controller.environmentSetup.terminalApplication == ghostty)
    controller.setSaving(false)
    precondition(controller.terminalPicker.isEnabled)
    controller.environmentSetup.terminalApplications = [iterm]
    controller.environmentSetup.terminalApplication = iterm
    controller.refreshTerminalPicker()
    precondition(controller.terminalPicker.titleOfSelectedItem == "iTerm2")
    precondition(!controller.terminalPicker.isEnabled)
    controller.environmentSetup.terminalApplications = []
    controller.environmentSetup.terminalApplication = nil
    controller.refreshTerminalPicker()
    precondition(controller.terminalPicker.titleOfSelectedItem == "No supported terminal")
    precondition(!controller.terminalPicker.isEnabled)
    controller.pendingSession?.cancel()

    let workspace = URL(fileURLWithPath: "/tmp/workspace with spaces")
    let kittyArguments = try terminalArguments(workspace: workspace, handoffPath: "/tmp/handoff.sock", terminal: kitty)
    precondition(kittyArguments.starts(with: ["open", "-n", "-a", kitty.applicationURL.path]))
    precondition(kittyArguments.contains("--session"))
    let itermArguments = try terminalArguments(workspace: workspace, handoffPath: "/tmp/handoff.sock", terminal: iterm)
    precondition(itermArguments[0] == "osascript")
    precondition(itermArguments.contains { $0.contains("tell application id \"com.googlecode.iterm2\"") })
    let ghosttyArguments = try terminalArguments(workspace: workspace, handoffPath: "/tmp/handoff.sock", terminal: ghostty)
    precondition(ghosttyArguments.starts(with: ["open", "-n", "-a", ghostty.applicationURL.path]))
    precondition(ghosttyArguments.contains("--working-directory=" + workspace.path))
    precondition(ghosttyArguments.last?.contains("/tmp/handoff.sock") == true)
}

@main
struct OnboardingTests {
    static func main() throws {
        let app = NSApplication.shared
        app.setActivationPolicy(.prohibited)
        let suiteName = "com.morph.onboarding-tests." + UUID().uuidString
        let preferences = UserDefaults(suiteName: suiteName)!
        defer { preferences.removePersistentDomain(forName: suiteName) }
        let terminals = [
            LauncherTerminal(bundleIdentifier: "net.kovidgoyal.kitty", name: "Kitty",
                             applicationURL: URL(fileURLWithPath: "/tmp/Test Apps/kitty.app")),
            LauncherTerminal(bundleIdentifier: "com.googlecode.iterm2", name: "iTerm2",
                             applicationURL: URL(fileURLWithPath: "/tmp/Test Apps/iTerm.app")),
            LauncherTerminal(bundleIdentifier: "com.mitchellh.ghostty", name: "Ghostty",
                             applicationURL: URL(fileURLWithPath: "/tmp/Test Apps/Ghostty.app"))]
        try terminalSelectionTests(preferences, terminals: terminals)
        let reopenedPreferences = UserDefaults(suiteName: suiteName)!
        let controller = LaunchWindow(loadConfigurationsOnStart: false, preferences: reopenedPreferences)
        controller.environmentSetup.terminalApplications = terminals
        controller.environmentSetup.terminalApplication = preferredTerminal(in: terminals,
            identifier: reopenedPreferences.string(forKey: "lastTerminal"))
        let window = controller.window
        precondition(!controller.setupPage.isHidden)
        precondition(controller.sessionPage.isHidden)
        precondition(!controller.launchButton.isEnabled)
        precondition(controller.environmentSetup.pathsPanel.isHidden)
        precondition(controller.setupActions.frame.minY == 0)
        let originalFrame = window.frame
        window.orderFront(nil)

        /* A successful check keeps the completed page visible briefly. */
        controller.environmentSetup.ready = true
        controller.environmentChanged()
        precondition(controller.terminalPicker.titleOfSelectedItem == "Ghostty")
        precondition(!controller.showingSession)
        precondition(!controller.setupPage.isHidden)
        precondition(controller.pendingSession != nil)
        runUntil { controller.transitioning }
        precondition(window.frame == originalFrame)
        precondition(!controller.launchButton.isEnabled)
        runUntil { controller.showingSession && !controller.transitioning }
        precondition(controller.window === window)
        precondition(window.frame == originalFrame)
        precondition(controller.setupPage.isHidden)
        precondition(!controller.sessionPage.isHidden)
        precondition(controller.sessionPage.frame == controller.pageHost.bounds)
        precondition(controller.sessionActions.frame.minY == 0)
        precondition(controller.root.frame.minY >= controller.sessionActions.frame.maxY + 18)
        precondition(controller.sessionTitle.stringValue == "New Session")
        precondition(!controller.readyPill.isHidden)
        controller.snapshot = ConfigEnvironment(names: [], fingerprint: "onboarding-test")
        controller.updateLaunchButton()
        precondition(controller.launchButton.isEnabled)

        /* Details belong to the session page and do not rerun setup. */
        controller.toggleEnvironment(nil)
        precondition(!controller.environmentSetup.pathsPanel.isHidden)
        precondition(controller.showingSession)
        controller.toggleEnvironment(nil)
        precondition(controller.environmentSetup.pathsPanel.isHidden)

        /* A recheck returns to setup and cannot launch with a stale snapshot. */
        controller.environmentSetup.ready = false
        controller.environmentChanged()
        runUntil { !controller.showingSession && !controller.transitioning }
        precondition(!controller.setupPage.isHidden)
        precondition(controller.sessionPage.isHidden)
        precondition(controller.snapshot == nil)
        precondition(!controller.launchButton.isEnabled)

        /* Failed/restarted checks cancel a queued advance to the session page. */
        controller.environmentSetup.ready = true
        controller.environmentChanged()
        precondition(controller.pendingSession != nil)
        controller.environmentSetup.ready = false
        controller.environmentChanged()
        precondition(controller.pendingSession == nil)
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.5))
        precondition(!controller.showingSession)

        /* Configuration scanning and key inspection must finish before advancing. */
        controller.configurationsLoaded = false
        controller.environmentSetup.ready = true
        controller.scheduleSessionPage()
        precondition(controller.pendingSession == nil)
        controller.configurationsLoaded = true
        controller.inspectingCredentials = true
        controller.scheduleSessionPage()
        precondition(controller.pendingSession == nil)
        controller.inspectingCredentials = false
        controller.scheduleSessionPage()
        runUntil { controller.showingSession && !controller.transitioning }
        precondition(window.frame == originalFrame)

        /* Reduced motion fades in place and still hides the outgoing controls. */
        controller.presentPage(session: false, reduceMotion: true)
        precondition(controller.setupPage.frame.origin == .zero)
        runUntil { !controller.transitioning }
        precondition(controller.sessionPage.isHidden)
        controller.presentPage(session: true, reduceMotion: true)
        precondition(controller.sessionPage.frame.origin == .zero)
        runUntil { !controller.transitioning }
        precondition(controller.setupPage.isHidden)

        /* A recheck during an animation must win over its stale completion. */
        controller.presentPage(session: false)
        controller.presentPage(session: true)
        controller.environmentSetup.ready = false
        controller.environmentChanged()
        runUntil { !controller.transitioning }
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.4))
        precondition(!controller.showingSession)
        precondition(!controller.setupPage.isHidden)
        precondition(controller.sessionPage.isHidden)
        window.orderOut(nil)
        print("macOS onboarding tests passed")
    }
}
