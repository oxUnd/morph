import AppKit

func runUntil(_ condition: () -> Bool, timeout: TimeInterval = 2, line: UInt = #line) {
    let deadline = ProcessInfo.processInfo.systemUptime + timeout
    while !condition() && ProcessInfo.processInfo.systemUptime < deadline {
        RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.01))
    }
    precondition(condition(), "Onboarding did not reach the expected state", line: line)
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

final class ServiceVault: CredentialVault {
    var values = ["SHARED": "shared-test", "TERMINAL_ONLY": "private-test"]
    func storedNames() throws -> Set<String> { Set(values.keys) }
    func load() throws -> [String: String] { values }
    func save(_ values: [String: String]) throws { self.values = values }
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
        start)
            [ "$2" = --credentials-stdin ] || exit 2
            data=$(cat)
            case "$data" in *TERMINAL_ONLY*|*private-test*) exit 2 ;; esac
            case "$data" in *shared-test*) ;; *) exit 2 ;; esac
            case "$data" in *web-test*) ;; *) exit 2 ;; esac
            echo started >>log/fastcgi.log ;;
        stop) rm -f log/fastcgi.log ;;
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
    let terminal = root.appendingPathComponent("terminal.toml")
    let web = root.appendingPathComponent("config.toml")
    try "api_key_env='SHARED'\n[other]\napi_key_env='TERMINAL_ONLY'".write(
        to: terminal, atomically: true, encoding: .utf8)
    try "api_key_env='SHARED'\n[other]\napi_key_env='WEB_ONLY'".write(
        to: web, atomically: true, encoding: .utf8)
    let service = WebServicePanel(root: root)
    let vault = ServiceVault()
    let controller = LaunchWindow(loadConfigurationsOnStart: false, preferences: preferences,
                                  webService: service, vault: vault)
    controller.configURLs = [terminal]
    controller.refreshConfigs(selecting: terminal)
    service.setVisible(true)
    defer { service.setVisible(false) }
    controller.refreshCredentials()
    precondition(!controller.environmentSetup.ready && !controller.launchButton.isEnabled)
    precondition(!controller.pageHost.isHidden && !service.view.isHidden)
    precondition(controller.validateMenuItem(NSMenuItem(title: "Quit",
        action: #selector(LaunchWindow.cancelLaunch(_:)), keyEquivalent: "q")))
    runUntil { service.status.state == .stopped && !controller.inspectingCredentials }
    precondition(controller.fields.keys.sorted() == ["SHARED", "TERMINAL_ONLY", "WEB_ONLY"])
    precondition(controller.missingNames == ["WEB_ONLY"])
    precondition(service.action.isEnabled && !service.log.isEnabled && service.stop.isHidden)
    controller.fields["WEB_ONLY"]?.stringValue = "web-test"
    controller.saveKeys(nil)
    runUntil { !controller.saving && !controller.inspectingCredentials }
    precondition(vault.values["WEB_ONLY"] == "web-test" && controller.missingNames.isEmpty)
    service.action.performClick(nil)
    runUntil { service.status.state == .running }
    precondition(service.address.stringValue == "http://127.0.0.1:18080")
    precondition(service.log.isEnabled && service.action.title == "Open Web")
    precondition(!service.stop.isHidden && service.stop.isEnabled)
    precondition(service.fastcgi.stringValue.contains("999996"))
    controller.window.orderFront(nil)
    runUntil { controller.resizeTimer == nil }
    let compact = controller.window.frame
    let title = controller.credentialTitle
    func checkAnchor() -> CGFloat {
        let point = title.convert(NSPoint.zero, to: nil)
        return controller.window.convertPoint(toScreen: point).y
    }
    let anchor = checkAnchor()
    controller.setCredentialsExpanded(true)
    RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.08))
    precondition(abs(checkAnchor() - anchor) <= 1)
    if !NSWorkspace.shared.accessibilityDisplayShouldReduceMotion {
        precondition(controller.viewportHeight.constant > 0 &&
                     controller.viewportHeight.constant < controller.fieldsContentHeight)
    }
    controller.setCredentialsExpanded(false)
    controller.setCredentialsExpanded(true)
    runUntil { controller.resizeTimer == nil }
    precondition(abs(checkAnchor() - anchor) <= 1)
    precondition(controller.window.frame.height > compact.height && !controller.credentialDetails.isHidden)
    controller.setCredentialsExpanded(false)
    RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.08))
    precondition(abs(checkAnchor() - anchor) <= 1)
    runUntil { controller.resizeTimer == nil }
    precondition(controller.window.frame == compact && controller.credentialDetails.isHidden)
    let hitArea = service.indicator.superview!
    hitArea.updateTrackingAreas()
    let details = service.popover.contentViewController!.view
    func track(_ view: NSView, inside: Bool) {
        let event = NSEvent.enterExitEvent(with: inside ? .mouseEntered : .mouseExited,
            location: .zero, modifierFlags: [], timestamp: 0, windowNumber: view.window!.windowNumber,
            context: nil, eventNumber: 0, trackingNumber: 0, userData: nil)!
        if inside { view.mouseEntered(with: event) } else { view.mouseExited(with: event) }
    }
    precondition(hitArea.trackingAreas.contains { $0.options.contains(.mouseEnteredAndExited) })
    track(hitArea, inside: true)
    runUntil { service.popover.isShown }
    track(hitArea, inside: false)
    track(details, inside: true)
    RunLoop.main.run(until: Date(timeIntervalSinceNow: 0.42))
    precondition(service.popover.isShown && service.stop.window === details.window)
    track(details, inside: false)
    runUntil { !service.popover.isShown }
    service.showDetails(service.indicator)
    runUntil { service.popover.isShown }
    details.layoutSubtreeIfNeeded()
    precondition(service.configPath.stringValue == web.path && service.configPath.isSelectable)
    precondition(service.editConfig.window === details.window && service.editConfig.isEnabled)
    for control in [service.configPath, service.editConfig, service.stop, service.log] {
        precondition(details.bounds.contains(control.convert(control.bounds, to: details)))
    }
    let originalTerminal = try readConfigurationText(terminal)
    controller.fields["SHARED"]?.stringValue = "draft-key"
    service.editConfig.performClick(nil)
    runUntil { controller.editor != nil && !service.popover.isShown }
    let editor = controller.editor!
    precondition(editor.scope == .web && editor.url == web.resolvingSymlinksInPath())
    precondition(editor.useButton.title == "Save & Close" && editor.textView.string.contains("WEB_ONLY"))
    precondition(controller.selectedConfig == terminal && controller.configURLs == [terminal])
    editor.textView.string = "api_key_env='WEB_UPDATED'"
    service.editConfig.performClick(nil)
    precondition(controller.editor === editor && editor.isEdited)
    editor.useButton.performClick(nil)
    runUntil { controller.editor == nil && !controller.inspectingCredentials }
    let savedWeb = try readConfigurationText(web)
    let unchangedTerminal = try readConfigurationText(terminal)
    precondition(savedWeb == "api_key_env='WEB_UPDATED'" && unchangedTerminal == originalTerminal)
    precondition(controller.selectedConfig == terminal && controller.configURLs == [terminal])
    precondition(preferences.string(forKey: "lastConfiguration") == terminal.path)
    precondition(controller.webSnapshot?.names == ["WEB_UPDATED"])
    precondition(controller.fields["WEB_UPDATED"] != nil && controller.fields["WEB_ONLY"] == nil)
    precondition(controller.fields["SHARED"]?.stringValue == "draft-key")
    precondition(service.status.state == .running && vault.values["SHARED"] == "shared-test")
    controller.fields["SHARED"]?.stringValue = ""
    controller.window.orderOut(nil)
    let history = try String(contentsOf: log, encoding: .utf8)
    precondition(history == "started\n")
    service.checkAgain()
    service.run(.stop)
    runUntil { service.status.state == .stopped }
    precondition(service.action.title == "Start Web" && service.stop.isHidden)
    try "api_key_env='CHANGED'".write(to: web, atomically: true, encoding: .utf8)
    service.action.performClick(nil)
    runUntil { !controller.saving }
    precondition(controller.statusIsError && service.status.state == .stopped)
    precondition(!FileManager.default.fileExists(atPath: log.path))
    let malformed = "nginx 20\ncanvas 21\nfastcgi 22\nhttp://example.com:9000 healthy\n"
    precondition(WebServiceStatus.parse(Data(malformed.utf8), exitCode: 0).state == .unhealthy)
    precondition(WebServiceStatus.parse(Data("fastcgi 22\n".utf8), exitCode: 1).state == .unhealthy)
    precondition(WebServiceStatus.parse(Data(), exitCode: 1).state == .failed)
}

func newWebConfigTests(_ preferences: UserDefaults) throws {
    let files = FileManager.default
    let folder = files.temporaryDirectory.appendingPathComponent(UUID().uuidString)
    defer { try? files.removeItem(at: folder) }
    let service = WebServicePanel(root: folder.appendingPathComponent("web"))
    let controller = LaunchWindow(loadConfigurationsOnStart: false, preferences: preferences,
                                  webService: service, vault: ServiceVault())
    let remembered = preferences.string(forKey: "lastConfiguration")
    let file = service.configURL
    service.editConfig.performClick(nil)
    runUntil { controller.editor != nil }
    let draft = controller.editor!
    precondition(!files.fileExists(atPath: file.path) && !draft.isEdited)
    precondition(draft.textView.string.contains("OPENAI_API_KEY"))
    draft.window.performClose(nil)
    runUntil { controller.editor == nil }
    precondition(!files.fileExists(atPath: file.path))
    service.editConfig.performClick(nil)
    runUntil { controller.editor != nil }
    let editor = controller.editor!
    editor.saveButton.performClick(nil)
    runUntil { !editor.isSaving && !controller.inspectingCredentials }
    let saved = try readConfigurationText(file)
    let attributes = try files.attributesOfItem(atPath: file.path)
    precondition(saved == editor.textView.string && !editor.isEdited)
    precondition((attributes[.posixPermissions] as? NSNumber)?.intValue == 0o600)
    precondition(controller.webSnapshot?.names == ["OPENAI_API_KEY"])
    precondition(controller.selectedConfig == nil && controller.configURLs.isEmpty)
    precondition(preferences.string(forKey: "lastConfiguration") == remembered)
    editor.window.performClose(nil)
    runUntil { controller.editor == nil }
    try files.removeItem(at: file)
    service.editConfig.performClick(nil)
    runUntil { controller.editor != nil }
    let conflict = controller.editor!
    try "external=true".write(to: file, atomically: true, encoding: .utf8)
    conflict.saveButton.performClick(nil)
    runUntil { !conflict.isSaving }
    let preserved = try readConfigurationText(file)
    precondition(preserved == "external=true" && conflict.status.textColor == .systemRed)
    precondition(conflict.status.stringValue.contains("already exists"))
    conflict.window.performClose(nil)
    controller.window.orderOut(nil)
    print("Web configuration editor passed: path, selection, keys, draft creation and conflicts.")
}

func webSetupTests(_ preferences: UserDefaults, terminal: LauncherTerminal) throws {
    let files = FileManager.default
    let root = files.temporaryDirectory.appendingPathComponent(UUID().uuidString)
    try files.createDirectory(at: root, withIntermediateDirectories: true)
    defer { try? files.removeItem(at: root) }
    let brew = root.appendingPathComponent("test brew's command")
    let calls = root.appendingPathComponent("calls")
    let script = """
    #!/bin/sh
    printf '%s\\n' "$*" >> "$CALLS"
    if [ "$1" = help ]; then exit "$HELP"; fi
    if [ "$1" = trust ]; then exit "$TRUST"; fi
    """
    try script.write(to: brew, atomically: true, encoding: .utf8)
    try files.setAttributes([.posixPermissions: 0o700], ofItemAtPath: brew.path)
    func run(_ command: String, help: Int = 0, trust: Int = 0) throws -> String {
        try "".write(to: calls, atomically: true, encoding: .utf8)
        let (_, code) = try captureLauncherProbe(arguments: ["--execute-probe", "/bin/sh", "-c", command],
            environment: ["CALLS": calls.path, "HELP": String(help), "TRUST": String(trust)], timeout: 3)
        precondition(code == Int32(trust))
        return try String(contentsOf: calls, encoding: .utf8)
    }

    let setup = EnvironmentSetup(preferences: preferences, webRoot: root)
    setup.homebrewPath = brew.path
    setup.terminalApplication = terminal
    setup.pythonPath = "/tmp/python"
    setup.showNextStep()
    precondition(setup.install.title == "Install Morph & Web…" && !setup.skipWeb.isHidden)
    let both = "oxund/morph/morph oxund/morph/morph-fastcgi"
    let prefix = "tap oxund/morph\nhelp trust\n"
    let combined = try run(setup.command!)
    precondition(combined == prefix + "trust --formula \(both)\ninstall \(both)\n")
    let blocked = try run(setup.command!, trust: 3)
    precondition(blocked == prefix + "trust --formula \(both)\n")
    setup.skipWeb.performClick(nil)
    precondition(!setup.ready && setup.skipWeb.isHidden)
    let cli = try run(setup.command!)
    precondition(cli == prefix + "trust --formula oxund/morph/morph\ninstall oxund/morph/morph\n")
    setup.morphPath = "/tmp/morph"
    setup.showNextStep()
    precondition(setup.ready && setup.command == nil)
    preferences.removeObject(forKey: "skipWebSetup")
    setup.showNextStep()
    precondition(!setup.ready && setup.install.title == "Install Web…" && !setup.skipWeb.isHidden)
    let webOnly = try run(setup.command!)
    precondition(webOnly == prefix + "trust --formula oxund/morph/morph-fastcgi\ninstall oxund/morph/morph-fastcgi\n")
    let older = try run(setup.command!, help: 1)
    precondition(older == prefix + "install oxund/morph/morph-fastcgi\n")
    setup.skipWeb.performClick(nil)
    precondition(setup.ready && preferences.bool(forKey: "skipWebSetup"))
    let controller = root.appendingPathComponent("service")
    try files.createSymbolicLink(at: controller, withDestinationURL: brew)
    setup.webPath = webController(root: root, environment: ["PATH": root.path])
    precondition(setup.webPath == controller.path)
    setup.showNextStep()
    precondition(setup.ready && setup.install.isHidden && !preferences.bool(forKey: "skipWebSetup"))
    setup.morphPath = nil
    setup.showNextStep()
    precondition(setup.install.title == "Install Morph…" && !setup.command!.contains("fastcgi"))
    let custom = SetupStep.morph.installation(brew: brew.path, formula: "other/tap/cli", includeWeb: true)
    let customCalls = try run(custom.command!)
    precondition(customCalls == "install other/tap/cli\n")

    let config = root.appendingPathComponent("nginx.conf")
    try " listen 127.0.0.1:5173;".write(to: config, atomically: true, encoding: .utf8)
    precondition(WebServiceStatus.externalAddress(config)?.port == 5173)
    for invalid in ["listen 127.0.0.1:65536;", "# listen 127.0.0.1:5173;", "listen example.com:8080;"] {
        try invalid.write(to: config, atomically: true, encoding: .utf8)
        precondition(WebServiceStatus.externalAddress(config) == nil)
    }
    try Data().write(to: root.appendingPathComponent("web.db"))
    precondition(WebServiceStatus.externalStatus(root: root) == nil)
    try files.removeItem(at: controller)
    let external = try WebServiceStatus.check(root: root, environment: [:], operation: .start)
    precondition(external.state == .external && external.address == nil)
    print("Web setup passed: combined install, Web only, trust, skip, custom formula and existing services.")
}

func packageUpdateTests() throws {
    let tagged = #"  url "https://github.com/oxUnd/morph/archive/refs/tags/v0.5.3.tar.gz""#
    precondition(MorphPackage.release(in: tagged) == "0.5.3")
    precondition(MorphPackage.release(in: #"  version "0.5.3.2""#) == "0.5.3.2")
    precondition(MorphPackage.release(in: "invalid\n  resource x\n  version \"1.2.3\"") == nil)
    let files = FileManager.default
    let root = files.temporaryDirectory.appendingPathComponent(UUID().uuidString).resolvingSymlinksInPath()
    let bin = root.appendingPathComponent("bin")
    let opt = root.appendingPathComponent("opt")
    for dir in [bin, opt] { try files.createDirectory(at: dir, withIntermediateDirectories: true) }
    defer { try? files.removeItem(at: root) }
    let brew = bin.appendingPathComponent("brew")
    let calls = root.appendingPathComponent("calls")
    let script = """
    #!/bin/sh
    cd "$(dirname "$0")/.." || exit 1
    if [ "$1" = --prefix ]; then pwd -P; exit 0; fi
    echo "$*" >>calls
    if [ "$1" = upgrade ]; then ln -sfn ../0.5.10 opt/morph; fi
    """
    try script.write(to: brew, atomically: true, encoding: .utf8)
    try files.setAttributes([.posixPermissions: 0o700], ofItemAtPath: brew.path)
    let updates = HomebrewUpdates(environment: ["PATH": bin.path + ":/usr/bin:/bin"], webRoot: root)
    precondition(updates.localVersion(.web, prefix: root, latest: "0.5.3").installed == nil)
    for version in ["0.5.9", "0.5.10"] {
        let directory = root.appendingPathComponent(version)
        try files.createDirectory(at: directory, withIntermediateDirectories: true)
        try #"{"source":{"tap":"oxund/morph"}}"#.write(to: directory.appendingPathComponent("INSTALL_RECEIPT.json"),
                                                       atomically: true, encoding: .utf8)
    }
    try files.createSymbolicLink(atPath: opt.appendingPathComponent("morph").path,
                                 withDestinationPath: "../0.5.9")
    let update = updates.localVersion(.cli, prefix: root, latest: "0.5.10")
    precondition(update.outdated && update.installed == "0.5.9")
    let conflict = bin.appendingPathComponent("morph")
    try "local".write(to: conflict, atomically: true, encoding: .utf8)
    do {
        try updates.upgrade(update)
        preconditionFailure("A conflicting local command must not be overwritten")
    } catch { precondition(!files.fileExists(atPath: calls.path)) }
    try files.removeItem(at: conflict)
    try files.createSymbolicLink(atPath: opt.appendingPathComponent("morph-fastcgi").path,
                                 withDestinationPath: "../0.5.9")
    let web = root.appendingPathComponent("0.5.9/morph-web")
    try """
        #!/bin/sh
        echo 'nginx 999998'
        echo 'canvas 999997'
        echo 'fastcgi 999996'
        echo 'http://127.0.0.1:38271 healthy'
        """.write(to: web, atomically: true, encoding: .utf8)
    try files.setAttributes([.posixPermissions: 0o700], ofItemAtPath: web.path)
    try files.createSymbolicLink(at: bin.appendingPathComponent("morph-web"), withDestinationURL: web)
    let webUpdate = updates.localVersion(.web, prefix: root, latest: "0.5.10")
    precondition(webUpdate.outdated && !webUpdate.local && !webUpdate.linkConflict)
    do {
        try updates.upgrade(webUpdate)
        preconditionFailure("Running services must not be upgraded")
    } catch {
        precondition(error.localizedDescription.contains("Stop Web") && !files.fileExists(atPath: calls.path))
    }
    try updates.upgrade(update)
    let history = try String(contentsOf: calls, encoding: .utf8)
    precondition(history == "update\nupgrade --formula oxund/morph/morph\n")
    precondition(!updates.localVersion(.cli, prefix: root, latest: "0.5.10").outdated)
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
        try webSetupTests(preferences, terminal: terminals[0])
        try packageUpdateTests()
        try webServiceTests(preferences)
        try newWebConfigTests(preferences)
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
        precondition(controller.pageHost.frame.minY > controller.shared.frame.maxY)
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
        runUntil { controller.resizeTimer == nil }
        precondition(controller.window === window && window.frame.maxY == originalFrame.maxY)
        let compactFrame = window.frame
        precondition(controller.setupPage.isHidden)
        precondition(!controller.sessionPage.isHidden)
        precondition(controller.sessionPage.frame == controller.pageHost.bounds)
        precondition(controller.pageHost.frame.minY > controller.shared.frame.maxY)
        precondition(controller.webService.view.superview === controller.actions)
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
        runUntil { controller.resizeTimer == nil }
        precondition(window.frame == compactFrame)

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
