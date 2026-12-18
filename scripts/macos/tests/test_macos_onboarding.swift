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

func webServiceTests(_ preferences: UserDefaults) throws {
    let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
    let log = root.appendingPathComponent("log/fastcgi.log")
    let script = root.appendingPathComponent("service")
    try FileManager.default.createDirectory(at: log.deletingLastPathComponent(), withIntermediateDirectories: true)
    defer { try? FileManager.default.removeItem(at: root) }
    let fixture = """
    #!/bin/sh
    cd "$(dirname "$0")" || exit 2
    case "$1" in
        start) echo started >>log/fastcgi.log ;;
        status) ;;
        *) exit 2 ;;
    esac
    if [ ! -s log/fastcgi.log ]; then
        printf 'nginx stopped\\ncanvas stopped\\nfastcgi stopped\\n'
        exit 1
    fi
    printf 'nginx 999998\\ncanvas 999997\\nfastcgi 999996\\nhttp://127.0.0.1:18080 healthy /test release\\n'
    """
    try fixture.write(to: script, atomically: true, encoding: .utf8)
    try FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: script.path)
    let service = WebServicePanel(root: root)
    let controller = LaunchWindow(loadConfigurationsOnStart: false, preferences: preferences, webService: service)
    controller.mode.selectedSegment = 1
    controller.changeMode(nil)
    precondition(!controller.environmentSetup.ready && !controller.launchButton.isEnabled)
    precondition(controller.pageHost.isHidden && !service.view.isHidden)
    precondition(controller.validateMenuItem(NSMenuItem(title: "Quit",
        action: #selector(LaunchWindow.cancelLaunch(_:)), keyEquivalent: "q")))
    runUntil { service.status.state == .stopped }
    precondition(service.action.isEnabled && !service.log.isEnabled)
    service.action.performClick(nil)
    precondition(service.status.state == .starting && !service.action.isEnabled)
    runUntil { service.status.state == .running }
    precondition(service.address.stringValue == "http://127.0.0.1:18080")
    precondition(service.log.isEnabled && service.action.title == "Open Web")
    precondition(service.fastcgi.stringValue.contains("999996"))
    service.checkAgain()
    runUntil { service.refresh.isEnabled }
    let history = try String(contentsOf: log, encoding: .utf8)
    precondition(history == "started\n")
    controller.mode.selectedSegment = 0
    controller.changeMode(nil)
    precondition(service.view.isHidden && !controller.pageHost.isHidden)
    let malformed = "nginx 20\ncanvas 21\nfastcgi 22\nhttp://example.com:9000 healthy\n"
    precondition(WebServiceStatus.parse(Data(malformed.utf8), exitCode: 0).state == .unhealthy)
    precondition(WebServiceStatus.parse(Data("fastcgi 22\n".utf8), exitCode: 1).state == .unhealthy)
    precondition(WebServiceStatus.parse(Data(), exitCode: 1).state == .failed)
}

@main
struct OnboardingTests {
    static func main() throws {
        if try handleShellEnvironmentMode(CommandLine.arguments) { return }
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
        try webServiceTests(preferences)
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
