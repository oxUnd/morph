import AppKit
import UniformTypeIdentifiers
import OSLog
import QuartzCore

func shellQuote(_ text: String) -> String {
    return "'" + text.replacingOccurrences(of: "'", with: "'\\''") + "'"
}

struct LauncherTerminal: Equatable {
    let bundleIdentifier: String
    let name: String
    let applicationURL: URL
}

func supportedTerminals() -> [LauncherTerminal] {
    return [("net.kovidgoyal.kitty", "Kitty"), ("com.googlecode.iterm2", "iTerm2"),
            ("com.mitchellh.ghostty", "Ghostty")].compactMap { identifier, name in
        NSWorkspace.shared.urlForApplication(withBundleIdentifier: identifier).map {
            LauncherTerminal(bundleIdentifier: identifier, name: name, applicationURL: $0)
        }
    }
}

func preferredTerminal(in terminals: [LauncherTerminal], identifier: String?) -> LauncherTerminal? {
    return terminals.first { $0.bundleIdentifier == identifier } ?? terminals.first
}

func terminalArguments(workspace: URL, handoffPath: String, terminal: LauncherTerminal) throws -> [String] {
    guard let launcher = Bundle.main.url(forResource: "launch-morph", withExtension: "sh") else {
        throw LauncherFailure(message: "The bundled launch script is missing.")
    }
    let command = "cd -- " + shellQuote(workspace.path) + " && exec " + shellQuote(launcher.path)
        + " --handoff " + shellQuote(handoffPath)
    switch terminal.bundleIdentifier {
    case "net.kovidgoyal.kitty":
        guard let configURL = Bundle.main.url(forResource: "macos-kitty", withExtension: "conf") else {
            throw LauncherFailure(message: "The bundled Kitty configuration is missing.")
        }
        let settings = try String(contentsOf: configURL, encoding: .utf8)
        var arguments = ["open", "-n", "-a", terminal.applicationURL.path, "--args", "--session", "none", "--title", "Morph"]
        for line in settings.split(separator: "\n") {
            let fields = line.split(maxSplits: 1, whereSeparator: { $0.isWhitespace })
            if fields.count == 2 && !fields[0].hasPrefix("#") {
                arguments += ["--override", String(fields[0]) + "=" + String(fields[1])]
            }
        }
        return arguments + ["--directory", workspace.path, "/bin/sh", "-c", command]
    case "com.googlecode.iterm2":
        let script = """
        on run argv
            tell application id "com.googlecode.iterm2"
                create window with default profile command (item 1 of argv)
                activate
            end tell
        end run
        """
        return ["osascript", "-e", script, "/bin/sh -c " + shellQuote(command)]
    default:
        return ["open", "-n", "-a", terminal.applicationURL.path, "--args",
            "--working-directory=" + workspace.path, "-e", "/bin/sh", "-c", command]
    }
}

func startTerminal(_ arguments: [String]) throws {
    let process = Process()
    process.executableURL = URL(fileURLWithPath: "/usr/bin/" + arguments[0])
    process.arguments = Array(arguments.dropFirst())
    process.standardError = FileHandle.nullDevice
    try process.run()
    let deadline = DispatchWorkItem { if process.isRunning { process.terminate() } }
    DispatchQueue.global().asyncAfter(deadline: .now() + 30, execute: deadline)
    process.waitUntilExit()
    deadline.cancel()
    guard process.terminationStatus == 0 else {
        throw LauncherFailure(message: "The terminal could not be started. Check its permissions and retry.")
    }
}

final class CredentialField: NSSecureTextField {
    override func becomeFirstResponder() -> Bool {
        let accepted = super.becomeFirstResponder()
        if accepted, let row = superview {
            row.scrollToVisible(row.bounds.insetBy(dx: -6, dy: -6))
        }
        return accepted
    }
}

final class LaunchWindow: NSObject, NSWindowDelegate, NSTextFieldDelegate, NSMenuItemValidation, NSApplicationDelegate {
    let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 560, height: 300),
        styleMask: [.titled, .closable, .miniaturizable], backing: .buffered, defer: false)
    let root = NSStackView()
    let setupRoot = NSStackView()
    let setupActions = NSStackView()
    let sessionActions = NSStackView()
    let pageHost = NSView()
    let setupPage = NSView()
    let sessionPage = NSView()
    let header = NSStackView()
    let mode = NSSegmentedControl(labels: ["Terminal", "Web Service"], trackingMode: .selectOne,
                                  target: nil, action: nil)
    let webService: WebServicePanel
    var showingWeb: Bool { mode.selectedSegment == 1 }
    let environmentSetup: EnvironmentSetup
    let preferences: UserDefaults
    let configs = NSPopUpButton()
    let terminalPicker = NSPopUpButton()
    let workspace = NSPathControl()
    let status = NSTextField(wrappingLabelWithString: "Loading configurations…")
    let credentialSummary = NSTextField(labelWithString: "")
    let credentialScroll = NSScrollView()
    let credentialDetails = NSView()
    let configurationMenu = NSPopUpButton(frame: .zero, pullsDown: true)
    let sessionTitle = NSTextField(labelWithString: "Quick Setup")
    let sessionSubtitle = NSTextField(labelWithString: "Preparing your environment.")
    let readyBadge = NSButton(title: "✓  Ready  ⌄", target: nil, action: nil)
    let readyPill = NSStackView()
    var statusIsError = false
    var deletingConfiguration = false
    var editor: ConfigurationEditor?
    var openingEditor = false
    var savePanel: NSSavePanel?
    let change = NSButton(title: "Choose…", target: nil, action: nil)
    let setupCancel = NSButton(title: "Cancel", target: nil, action: nil)
    let launchButton = NSButton(title: "Start Session", target: nil, action: nil)
    let credentialsToggle = NSButton()
    let credentialTitle = NSButton(title: "API Keys", target: nil, action: nil)
    let retry = NSButton()
    let progress = NSProgressIndicator()
    var detailsHeight: NSLayoutConstraint?
    var fieldsContentHeight: CGFloat = 0
    var credentialsExpanded = false
    var missingNames: [String] = []
    var configURLs: [URL] = []
    var directory = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Work")
    var fields: [String: NSSecureTextField] = [:]
    var snapshot: ConfigEnvironment?
    var requestID = UUID()
    var saving = false
    var activeHandoff: CredentialHandoff?
    var filePanel: NSOpenPanel?
    var picking = false
    var showingSession = false
    var transitioning = false
    var configurationsLoaded = false
    var inspectingCredentials = false
    var pendingSession: DispatchWorkItem?
    var presentationGeneration = UUID()
    var resizeTimer: Timer?
    let panelLog = Logger(subsystem: "com.morph.terminal-launcher", category: "file-picker")
    let credentialQueue = DispatchQueue(label: "com.morph.launcher.credentials", qos: .userInitiated)

    var selectedConfig: URL? {
        guard configURLs.indices.contains(configs.indexOfSelectedItem) else { return nil }
        return configURLs[configs.indexOfSelectedItem]
    }

    init(loadConfigurationsOnStart: Bool = true, preferences: UserDefaults = .standard,
         webService: WebServicePanel = WebServicePanel()) {
        self.webService = webService
        self.preferences = preferences
        environmentSetup = EnvironmentSetup(preferences: preferences)
        super.init()
        window.title = "Morph"
        window.delegate = self
        window.isReleasedWhenClosed = false
        window.isOpaque = true
        window.backgroundColor = .windowBackgroundColor
        window.autorecalculatesKeyViewLoop = true
        guard let content = window.contentView else { return }

        for (page, body) in [(setupPage, setupRoot), (sessionPage, root)] {
            body.orientation = .vertical
            body.clipsToBounds = false
            body.distribution = .fill
            body.alignment = .leading
            body.spacing = 18
            body.detachesHiddenViews = true
            body.translatesAutoresizingMaskIntoConstraints = false
            page.addSubview(body)
            page.autoresizingMask = [.width, .height]
            pageHost.addSubview(page)
            NSLayoutConstraint.activate([
                body.leadingAnchor.constraint(equalTo: page.leadingAnchor, constant: 24),
                body.topAnchor.constraint(equalTo: page.topAnchor),
                body.widthAnchor.constraint(equalToConstant: 512)])
        }
        sessionPage.isHidden = true
        pageHost.wantsLayer = true
        pageHost.clipsToBounds = true
        pageHost.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(pageHost)
        credentialDetails.clipsToBounds = false

        let icon = NSImageView()
        icon.image = NSApplication.shared.applicationIconImage
        icon.imageScaling = .scaleProportionallyUpOrDown
        icon.widthAnchor.constraint(equalToConstant: 40).isActive = true
        icon.heightAnchor.constraint(equalToConstant: 40).isActive = true
        let title = sessionTitle
        title.font = .systemFont(ofSize: 19, weight: .semibold)
        let subtitle = sessionSubtitle
        subtitle.textColor = .secondaryLabelColor
        let heading = stack([title, subtitle], orientation: .vertical, spacing: 3)
        heading.alignment = .leading
        readyBadge.font = .systemFont(ofSize: 12, weight: .medium)
        readyBadge.isBordered = false
        readyBadge.contentTintColor = .systemGreen
        readyBadge.target = self
        readyBadge.action = #selector(toggleEnvironment(_:))
        readyBadge.setAccessibilityLabel("Show environment paths")
        readyPill.addArrangedSubview(readyBadge)
        readyPill.edgeInsets = NSEdgeInsets(top: 4, left: 9, bottom: 4, right: 9)
        readyPill.wantsLayer = true
        readyPill.layer?.backgroundColor = NSColor.systemGreen.withAlphaComponent(0.10).cgColor
        readyPill.layer?.cornerRadius = 12
        readyPill.isHidden = true
        readyBadge.setContentCompressionResistancePriority(.required, for: .horizontal)
        for child in [icon, heading, NSView(), readyPill] { header.addArrangedSubview(child) }
        header.orientation = .horizontal
        header.spacing = 12
        header.alignment = .centerY
        header.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(header)
        mode.selectedSegment = 0
        mode.target = self
        mode.action = #selector(changeMode(_:))
        mode.setAccessibilityLabel("Launcher mode")
        for index in 0..<mode.segmentCount { mode.setWidth(115, forSegment: index) }
        mode.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(mode)
        let service = webService.view
        service.isHidden = true
        service.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(service)
        NSLayoutConstraint.activate([
            mode.centerXAnchor.constraint(equalTo: content.centerXAnchor),
            mode.topAnchor.constraint(equalTo: content.topAnchor, constant: 12),
            service.leadingAnchor.constraint(equalTo: header.leadingAnchor),
            service.widthAnchor.constraint(equalTo: header.widthAnchor),
            service.topAnchor.constraint(equalTo: header.topAnchor),
            service.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -24),
            header.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 24),
            header.topAnchor.constraint(equalTo: mode.bottomAnchor, constant: 22),
            header.widthAnchor.constraint(equalToConstant: 512),
            pageHost.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            pageHost.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            pageHost.topAnchor.constraint(equalTo: header.bottomAnchor, constant: 18),
            pageHost.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -24)])
        setupRoot.addArrangedSubview(environmentSetup.view)
        environmentSetup.view.widthAnchor.constraint(equalTo: setupRoot.widthAnchor).isActive = true
        setupCancel.target = self
        setupCancel.action = #selector(cancelLaunch(_:))
        setupCancel.bezelStyle = .rounded
        setupCancel.keyEquivalent = "\u{1b}"
        addActions([NSView(), setupCancel], to: setupPage, bar: setupActions)
        addFullWidth(environmentSetup.pathsPanel)
        environmentSetup.onChange = { [weak self] in
            self?.environmentChanged()
        }

        configs.target = self
        configs.action = #selector(configChanged(_:))
        configs.setAccessibilityLabel("Configuration")
        configs.setContentHuggingPriority(.defaultLow, for: .horizontal)
        configs.isEnabled = false
        configs.addItem(withTitle: "Loading…")
        terminalPicker.target = self
        terminalPicker.action = #selector(terminalChanged(_:))
        terminalPicker.setAccessibilityLabel("Terminal")
        terminalPicker.setContentHuggingPriority(.defaultLow, for: .horizontal)
        refreshTerminalPicker()
        workspace.pathStyle = .standard
        workspace.isEditable = false
        workspace.setAccessibilityLabel("Workspace")
        workspace.setContentHuggingPriority(.defaultLow, for: .horizontal)
        workspace.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        change.target = self
        change.action = #selector(chooseWorkspace(_:))
        change.bezelStyle = .rounded
        change.setAccessibilityLabel("Choose workspace folder")
        change.widthAnchor.constraint(greaterThanOrEqualToConstant: 80).isActive = true
        configurationMenu.addItem(withTitle: "•••")
        configurationMenu.setAccessibilityLabel("Configuration actions")
        configurationMenu.bezelStyle = .rounded
        for (title, action) in [("Choose Configuration…", #selector(chooseConfig(_:))),
                                ("New Configuration…", #selector(newConfiguration(_:))),
                                ("Edit Configuration…", #selector(editConfiguration(_:))),
                                ("Move Configuration to Trash…", #selector(deleteConfiguration(_:)))] {
            let item = NSMenuItem(title: title, action: action, keyEquivalent: "")
            item.target = self
            configurationMenu.menu?.addItem(item)
        }
        let configurationRow = stack([configs, configurationMenu], orientation: .horizontal, spacing: 8)
        let workspaceRow = stack([workspace, change], orientation: .horizontal, spacing: 8)
        let form = NSGridView(views: [[formLabel("Configuration"), configurationRow],
                                      [formLabel("Workspace"), workspaceRow],
                                      [formLabel("Terminal"), terminalPicker]])
        form.clipsToBounds = false
        form.rowSpacing = 12
        form.columnSpacing = 12
        form.yPlacement = .center
        form.rowAlignment = .firstBaseline
        form.column(at: 0).xPlacement = .leading
        form.column(at: 1).xPlacement = .fill
        form.column(at: 0).width = 92
        form.column(at: 1).width = 408
        addFullWidth(form)

        let divider = NSBox()
        divider.boxType = .separator
        divider.heightAnchor.constraint(equalToConstant: 1).isActive = true
        addFullWidth(divider)

        credentialsToggle.bezelStyle = .disclosure
        credentialsToggle.setButtonType(.onOff)
        credentialsToggle.title = ""
        credentialsToggle.isEnabled = false
        credentialsToggle.target = self
        credentialsToggle.action = #selector(toggleCredentials(_:))
        credentialsToggle.setAccessibilityLabel("Show API keys")
        credentialsToggle.widthAnchor.constraint(equalToConstant: 16).isActive = true
        credentialTitle.isBordered = false
        credentialTitle.isEnabled = false
        credentialTitle.font = .systemFont(ofSize: NSFont.systemFontSize, weight: .medium)
        credentialTitle.target = self
        credentialTitle.action = #selector(toggleCredentials(_:))
        credentialSummary.textColor = .secondaryLabelColor
        credentialSummary.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        retry.image = NSImage(systemSymbolName: "arrow.clockwise", accessibilityDescription: "Check saved keys")
        retry.isBordered = false
        retry.target = self
        retry.action = #selector(checkAgain(_:))
        retry.toolTip = "Check saved keys"
        retry.setAccessibilityLabel("Check saved keys")
        retry.widthAnchor.constraint(equalToConstant: 22).isActive = true
        progress.style = .spinning
        progress.controlSize = .small
        progress.isDisplayedWhenStopped = false
        progress.widthAnchor.constraint(equalToConstant: 16).isActive = true
        progress.heightAnchor.constraint(equalToConstant: 16).isActive = true
        let disclosure = stack([credentialsToggle, credentialTitle, credentialSummary, NSView(), progress, retry],
                               orientation: .horizontal, spacing: 6)
        disclosure.alignment = .centerY
        addFullWidth(disclosure)
        root.setCustomSpacing(8, after: disclosure)

        status.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        status.textColor = .secondaryLabelColor
        status.preferredMaxLayoutWidth = 512
        status.setContentHuggingPriority(.required, for: .vertical)
        addFullWidth(status)
        credentialScroll.hasVerticalScroller = true
        credentialScroll.autohidesScrollers = true
        credentialScroll.borderType = .noBorder
        credentialScroll.drawsBackground = false
        credentialScroll.contentView.drawsBackground = false
        detailsHeight = credentialDetails.heightAnchor.constraint(equalToConstant: 0)
        detailsHeight?.isActive = true
        addFullWidth(credentialDetails)
        credentialDetails.isHidden = true

        let cancel = NSButton(title: "Cancel", target: self, action: #selector(cancelLaunch(_:)))
        cancel.bezelStyle = .rounded
        cancel.keyEquivalent = "\u{1b}"
        launchButton.bezelStyle = .rounded
        launchButton.keyEquivalent = "\r"
        launchButton.widthAnchor.constraint(greaterThanOrEqualToConstant: 112).isActive = true
        launchButton.target = self
        launchButton.action = #selector(launch(_:))
        addActions([NSView(), cancel, launchButton], to: sessionPage, bar: sessionActions)
        refreshWorkspace()
        updateLaunchButton()
        fitWindow()
        window.center()
        window.initialFirstResponder = setupCancel
        if loadConfigurationsOnStart { loadConfigurations() }
        else { configurationsLoaded = true }
    }

    func stack(_ views: [NSView], orientation: NSUserInterfaceLayoutOrientation, spacing: CGFloat) -> NSStackView {
        let result = NSStackView(views: views)
        result.orientation = orientation
        result.clipsToBounds = false
        result.distribution = .fill
        result.alignment = orientation == .vertical ? .leading : .centerY
        result.spacing = spacing
        return result
    }

    func addFullWidth(_ view: NSView) {
        root.addArrangedSubview(view)
        view.widthAnchor.constraint(equalTo: root.widthAnchor).isActive = true
    }

    func addActions(_ controls: [NSView], to page: NSView, bar: NSStackView) {
        for control in controls { bar.addArrangedSubview(control) }
        bar.orientation = .horizontal
        bar.alignment = .centerY
        bar.spacing = 8
        bar.clipsToBounds = false
        bar.translatesAutoresizingMaskIntoConstraints = false
        page.addSubview(bar)
        NSLayoutConstraint.activate([
            bar.leadingAnchor.constraint(equalTo: page.leadingAnchor, constant: 24),
            bar.widthAnchor.constraint(equalToConstant: 512),
            bar.bottomAnchor.constraint(equalTo: page.bottomAnchor)])
    }

    @objc func changeMode(_ sender: Any?) {
        header.isHidden = showingWeb
        pageHost.isHidden = showingWeb
        webService.view.isHidden = !showingWeb
        webService.setVisible(showingWeb, environment: environmentSetup.resolvedEnvironment?.values)
        launchButton.keyEquivalent = showingWeb ? "" : "\r"
        updateLaunchButton()
        fitWindow()
        window.recalculateKeyViewLoop()
        window.makeFirstResponder(mode)
        NSAccessibility.post(element: window, notification: .layoutChanged)
    }

    @objc func toggleEnvironment(_ sender: Any?) {
        environmentSetup.expanded.toggle()
        updateEnvironmentDisclosure()
        fitWindow()
    }

    func updateEnvironmentDisclosure() {
        environmentSetup.pathsPanel.isHidden = !environmentSetup.ready || !environmentSetup.expanded
        readyBadge.title = environmentSetup.expanded ? "✓  Ready  ⌃" : "✓  Ready  ⌄"
        readyBadge.setAccessibilityLabel(environmentSetup.expanded ? "Hide environment paths" : "Show environment paths")
    }

    func environmentChanged() {
        webService.environment = environmentSetup.resolvedEnvironment?.values
        refreshTerminalPicker()
        updateEnvironmentDisclosure()
        if !environmentSetup.ready {
            pendingSession?.cancel()
            pendingSession = nil
            requestID = UUID()
            snapshot = nil
            inspectingCredentials = false
            progress.stopAnimation(nil)
            presentPage(session: false)
        } else if configurationsLoaded && snapshot == nil && !inspectingCredentials {
            refreshCredentials(preservingInputs: true)
        }
        updateLaunchButton()
        fitWindow()
        scheduleSessionPage()
    }

    func refreshTerminalPicker() {
        terminalPicker.removeAllItems()
        let terminals = environmentSetup.terminalApplications
        terminalPicker.addItems(withTitles: terminals.map { $0.name })
        if let selected = environmentSetup.terminalApplication,
           let index = terminals.firstIndex(of: selected) {
            terminalPicker.selectItem(at: index)
        }
        if terminals.isEmpty { terminalPicker.addItem(withTitle: "No supported terminal") }
        terminalPicker.toolTip = environmentSetup.terminalApplication?.applicationURL.path
        terminalPicker.isEnabled = environmentSetup.ready && !saving && terminals.count > 1
    }

    @objc func terminalChanged(_ sender: Any?) {
        guard !saving, environmentSetup.ready,
              environmentSetup.terminalApplications.indices.contains(terminalPicker.indexOfSelectedItem) else { return }
        environmentSetup.selectTerminal(environmentSetup.terminalApplications[terminalPicker.indexOfSelectedItem])
    }

    func scheduleSessionPage() {
        guard environmentSetup.ready, configurationsLoaded, !inspectingCredentials,
              !showingSession, pendingSession == nil else { return }
        let work = DispatchWorkItem { [weak self] in
            guard let self = self else { return }
            self.pendingSession = nil
            guard self.environmentSetup.ready, !self.inspectingCredentials else { return }
            self.presentPage(session: true)
        }
        pendingSession = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.35, execute: work)
    }

    func presentPage(session: Bool,
                     reduceMotion: Bool = NSWorkspace.shared.accessibilityDisplayShouldReduceMotion) {
        guard showingSession != session else { return }
        let generation = UUID()
        presentationGeneration = generation
        showingSession = session
        transitioning = true
        updateLaunchButton()
        if !showingWeb { window.makeFirstResponder(nil) }
        let incoming = session ? sessionPage : setupPage
        let outgoing = session ? setupPage : sessionPage
        let direction: CGFloat = session ? 1 : -1
        incoming.isHidden = false
        incoming.frame = pageHost.bounds.offsetBy(dx: reduceMotion ? 0 : direction * pageHost.bounds.width, dy: 0)
        incoming.alphaValue = reduceMotion ? 0 : 1
        NSAnimationContext.runAnimationGroup { context in
            context.duration = window.isVisible ? (reduceMotion ? 0.15 : 0.28) : 0
            context.timingFunction = CAMediaTimingFunction(name: .easeInEaseOut)
            incoming.animator().setFrameOrigin(.zero)
            incoming.animator().alphaValue = 1
            if reduceMotion { outgoing.animator().alphaValue = 0 }
            else { outgoing.animator().setFrameOrigin(NSPoint(x: -direction * self.pageHost.bounds.width, y: 0)) }
        } completionHandler: { [weak self] in
            guard let self = self, self.presentationGeneration == generation else { return }
            outgoing.isHidden = true
            outgoing.alphaValue = 1
            self.transitioning = false
            self.sessionTitle.stringValue = session ? "New Session" : "Quick Setup"
            self.sessionSubtitle.stringValue = session ? "Choose a configuration and workspace." : "Preparing your environment."
            self.readyPill.isHidden = !session
            self.updateLaunchButton()
            self.fitWindow()
            self.window.recalculateKeyViewLoop()
            let firstResponder = session ? self.configs : self.setupCancel
            self.window.initialFirstResponder = firstResponder
            if !self.showingWeb && self.window.isKeyWindow { self.window.makeFirstResponder(firstResponder) }
            NSAccessibility.post(element: self.window, notification: .layoutChanged)
        }
    }

    func formLabel(_ title: String) -> NSTextField {
        let label = NSTextField(labelWithString: title)
        label.alignment = .left
        label.lineBreakMode = .byTruncatingMiddle
        label.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        return label
    }

    func fitWindow() {
        guard !transitioning else { return }
        root.layoutSubtreeIfNeeded()
        setupRoot.layoutSubtreeIfNeeded()
        let height = showingWeb ? 370 : max(396, ceil(max(root.fittingSize.height, setupRoot.fittingSize.height))
            + ceil(max(setupActions.fittingSize.height, sessionActions.fittingSize.height))
            + ceil(header.fittingSize.height) + 120)
        guard height > 48 && height < 1600 else { return }
        let previous = window.frame
        var frame = window.frameRect(forContentRect: NSRect(x: 0, y: 0, width: 560, height: height))
        frame.origin = NSPoint(x: previous.minX, y: previous.maxY - frame.height)
        if previous.size != frame.size {
            animateWindowFrame(to: frame)
        }
        layoutPages()
    }

    func layoutPages() {
        window.contentView?.layoutSubtreeIfNeeded()
        pageHost.layoutSubtreeIfNeeded()
        let visible = showingSession ? sessionPage : setupPage
        visible.frame = pageHost.bounds
        let hidden = showingSession ? setupPage : sessionPage
        hidden.frame = pageHost.bounds.offsetBy(dx: showingSession ? -pageHost.bounds.width : pageHost.bounds.width, dy: 0)
    }

    func animateWindowFrame(to target: NSRect) {
        resizeTimer?.invalidate()
        resizeTimer = nil
        guard window.isVisible else {
            window.setFrame(target, display: false)
            return
        }
        let start = window.frame
        let begin = CACurrentMediaTime()
        let duration = 0.22
        let timer = Timer(timeInterval: 1.0 / 60.0, repeats: true) { [weak self] timer in
            guard let self = self, self.resizeTimer === timer else {
                timer.invalidate()
                return
            }
            let elapsed = CACurrentMediaTime() - begin
            let linear = min(1, max(0, elapsed / duration))
            let progress = linear * linear * (3 - 2 * linear)
            let height = start.height + (target.height - start.height) * progress
            let width = start.width + (target.width - start.width) * progress
            let x = start.minX + (target.minX - start.minX) * progress
            let y = target.maxY - height
            self.window.setFrame(NSRect(x: x, y: y, width: width, height: height), display: true)
            self.layoutPages()
            if linear >= 1 {
                timer.invalidate()
                self.resizeTimer = nil
                self.window.setFrame(target, display: true)
                self.layoutPages()
            }
        }
        resizeTimer = timer
        RunLoop.main.add(timer, forMode: .common)
    }

    func showStatus(_ message: String, isError: Bool = false) {
        statusIsError = isError
        status.stringValue = message
        updateStatusVisibility()
        status.textColor = isError ? .systemRed : .secondaryLabelColor
        fitWindow()
    }

    func updateStatusVisibility() {
        status.isHidden = !statusIsError && snapshot != nil && missingNames.isEmpty && !credentialsExpanded && !saving
    }

    func loadConfigurations() {
        let remembered = preferences.string(forKey: "lastConfiguration")
        credentialQueue.async {
            let folder = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent(".morph")
            var urls = ((try? FileManager.default.contentsOfDirectory(at: folder,
                includingPropertiesForKeys: [.isRegularFileKey])) ?? [])
                .filter { $0.pathExtension == "toml" && (try? $0.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true }
                .sorted { $0.lastPathComponent < $1.lastPathComponent }
            var preferred = urls.first(where: { $0.lastPathComponent == "config.toml" })
            if let remembered = remembered {
                let url = URL(fileURLWithPath: remembered)
                if FileManager.default.isReadableFile(atPath: url.path), url.pathExtension == "toml" {
                    if !urls.contains(url) { urls.append(url) }
                    preferred = url
                }
            }
            let loaded = urls
            let defaultSelection = preferred
            DispatchQueue.main.async {
                let current = self.selectedConfig
                self.configURLs = loaded + self.configURLs.filter { !loaded.contains($0) }
                self.refreshConfigs(selecting: current ?? defaultSelection)
                self.configs.isEnabled = !self.saving
                self.configurationsLoaded = true
                if current == nil || (self.environmentSetup.ready && self.snapshot == nil && !self.inspectingCredentials) {
                    self.refreshCredentials(preservingInputs: current != nil)
                }
                self.scheduleSessionPage()
            }
        }
    }

    func refreshConfigs(selecting preferred: URL?) {
        configs.removeAllItems()
        configs.addItems(withTitles: configURLs.map { $0.lastPathComponent })
        if let url = preferred, let index = configURLs.firstIndex(of: url) {
            configs.selectItem(at: index)
        }
        if configURLs.isEmpty { configs.addItem(withTitle: "Choose a .toml file…") }
        configs.toolTip = selectedConfig?.path
    }

    func refreshWorkspace() {
        workspace.url = directory
        workspace.toolTip = directory.path
    }

    func updateLaunchButton() {
        launchButton.isEnabled = !showingWeb && showingSession && !transitioning && environmentSetup.ready && environmentSetup.terminalApplication != nil && !environmentSetup.preview && !saving && editor == nil && !openingEditor && !deletingConfiguration && snapshot != nil && missingNames.allSatisfy { name in
            guard let field = fields[name] else { return false }
            return !field.stringValue.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
        }
        launchButton.title = fields.values.contains(where: { !$0.stringValue.isEmpty }) ? "Save & Start" : "Start Session"
    }

    func setCredentialsExpanded(_ expanded: Bool) {
        credentialsExpanded = expanded
        updateStatusVisibility()
        credentialsToggle.state = expanded ? .on : .off
        credentialsToggle.setAccessibilityLabel(expanded ? "Hide API keys" : "Show API keys")
        credentialDetails.isHidden = !expanded
        detailsHeight?.constant = expanded ? fieldsContentHeight : 0
        root.setCustomSpacing(expanded ? 12 : 0, after: status)
        fitWindow()
    }

    @objc func toggleCredentials(_ sender: Any?) { setCredentialsExpanded(!credentialsExpanded) }

    func renderFields(_ names: [String], drafts: [String: String] = [:]) {
        fields.removeAll()
        credentialScroll.documentView = nil
        for view in credentialDetails.subviews { view.removeFromSuperview() }
        var rows: [[NSView]] = []
        for name in names {
            let label = NSTextField(wrappingLabelWithString: name)
            label.font = .monospacedSystemFont(ofSize: NSFont.smallSystemFontSize, weight: .medium)
            label.lineBreakMode = .byCharWrapping
            label.setContentCompressionResistancePriority(.required, for: .vertical)
            label.toolTip = name
            let field = CredentialField()
            field.placeholderString = missingNames.contains(name) ? "API key" : "Saved in Keychain"
            field.stringValue = drafts[name] ?? ""
            field.bezelStyle = .roundedBezel
            field.font = .systemFont(ofSize: NSFont.systemFontSize)
            field.setAccessibilityLabel(name)
            field.setAccessibilityTitleUIElement(label)
            field.toolTip = missingNames.contains(name) ? name : "Leave blank to keep the saved key."
            field.delegate = self
            let row = stack([label, field], orientation: .vertical, spacing: 5)
            row.alignment = .leading
            row.clipsToBounds = false
            label.widthAnchor.constraint(equalToConstant: 480).isActive = true
            field.widthAnchor.constraint(equalTo: row.widthAnchor).isActive = true
            rows.append([row])
            fields[name] = field
        }
        if rows.isEmpty {
            credentialScroll.documentView = nil
            fieldsContentHeight = 0
            detailsHeight?.constant = 0
            fitWindow()
            return
        }
        let grid = NSGridView(views: rows)
        grid.clipsToBounds = false
        grid.rowSpacing = 12
        grid.yPlacement = .top
        grid.column(at: 0).xPlacement = .fill
        grid.column(at: 0).width = 480
        let gridHeight = ceil(grid.fittingSize.height)
        let available = max(96, (window.screen?.visibleFrame.height ?? 800) - 360)
        let maximum = min(280, available)
        if gridHeight + 12 <= maximum {
            credentialDetails.addSubview(grid)
            grid.translatesAutoresizingMaskIntoConstraints = false
            NSLayoutConstraint.activate([
                grid.leadingAnchor.constraint(equalTo: credentialDetails.leadingAnchor, constant: 12),
                grid.trailingAnchor.constraint(equalTo: credentialDetails.trailingAnchor, constant: -20),
                grid.topAnchor.constraint(equalTo: credentialDetails.topAnchor, constant: 6),
                grid.heightAnchor.constraint(equalToConstant: gridHeight)])
            fieldsContentHeight = gridHeight + 12
        } else {
            let document = NSView(frame: NSRect(x: 0, y: 0, width: 512, height: gridHeight + 16))
            grid.frame = NSRect(x: 12, y: 8, width: 480, height: gridHeight)
            document.addSubview(grid)
            credentialScroll.hasHorizontalScroller = false
            credentialScroll.autohidesScrollers = true
            credentialScroll.documentView = document
            credentialScroll.contentInsets = NSEdgeInsetsZero
            credentialDetails.addSubview(credentialScroll)
            credentialScroll.translatesAutoresizingMaskIntoConstraints = false
            NSLayoutConstraint.activate([
                credentialScroll.leadingAnchor.constraint(equalTo: credentialDetails.leadingAnchor),
                credentialScroll.trailingAnchor.constraint(equalTo: credentialDetails.trailingAnchor),
                credentialScroll.topAnchor.constraint(equalTo: credentialDetails.topAnchor),
                credentialScroll.bottomAnchor.constraint(equalTo: credentialDetails.bottomAnchor)])
            fieldsContentHeight = maximum
            document.scroll(NSPoint(x: 0, y: document.bounds.height))
        }
        detailsHeight?.constant = credentialsExpanded ? fieldsContentHeight : 0
        window.recalculateKeyViewLoop()
        fitWindow()
    }

    func refreshCredentials(preservingInputs: Bool = false) {
        let drafts = preservingInputs ? fields.mapValues { $0.stringValue } : [:]
        let identifier = UUID()
        requestID = identifier
        inspectingCredentials = false
        snapshot = nil
        missingNames = []
        credentialSummary.stringValue = ""
        credentialsToggle.isEnabled = false
        credentialTitle.isEnabled = false
        setCredentialsExpanded(false)
        renderFields([])
        updateLaunchButton()
        guard environmentSetup.ready else {
            showStatus("")
            status.isHidden = true
            return
        }
        guard !environmentSetup.preview else {
            showStatus("Preview · session launch is disabled.")
            return
        }
        guard let config = selectedConfig else {
            showStatus("Choose a configuration to continue.")
            return
        }
        preferences.set(config.path, forKey: "lastConfiguration")
        configs.toolTip = config.path
        showStatus("Checking saved API keys…")
        progress.startAnimation(nil)
        inspectingCredentials = true
        retry.isEnabled = false
        let inspectionEnvironment = environmentSetup.resolvedEnvironment?.values ?? ProcessInfo.processInfo.environment
        let inspectionPython = environmentSetup.pythonPath
        credentialQueue.async {
            let result = Result { () -> (ConfigEnvironment, [String]) in
                let environment = try inspectConfiguration(config, environment: inspectionEnvironment, python: inspectionPython, cancellation: self.environmentSetup.shellCancellation)
                return (environment, try missingCredentials(environment.names, vault: SystemCredentialVault()))
            }
            DispatchQueue.main.async {
                guard self.requestID == identifier else { return }
                self.inspectingCredentials = false
                self.progress.stopAnimation(nil)
                self.retry.isEnabled = true
                switch result {
                case .success(let (environment, missing)):
                    self.snapshot = environment
                    self.missingNames = missing
                    self.credentialsToggle.isEnabled = !environment.names.isEmpty
                    self.credentialTitle.isEnabled = !environment.names.isEmpty
                    self.credentialSummary.stringValue = environment.names.isEmpty ? "Not required"
                        : missing.isEmpty ? "✓  \(environment.names.count) saved" : "\(missing.count) required"
                    self.renderFields(missing + environment.names.filter { !missing.contains($0) }, drafts: drafts)
                    self.setCredentialsExpanded(!missing.isEmpty)
                    self.showStatus(environment.names.isEmpty ? "No additional API keys are needed."
                        : missing.isEmpty ? "Ready to start. Leave saved key fields blank to keep them."
                        : "Add the missing keys once. They are saved securely in Keychain.")
                case .failure(let error):
                    self.showStatus(error.localizedDescription, isError: true)
                }
                self.updateLaunchButton()
                self.scheduleSessionPage()
            }
        }
    }

    @objc func configChanged(_ sender: Any?) { refreshCredentials() }
    @objc func checkAgain(_ sender: Any?) { refreshCredentials(preservingInputs: true) }
    func controlTextDidChange(_ notification: Notification) { updateLaunchButton() }

    func installMenuBar() {
        let bar = NSMenu()
        func menu(_ title: String) -> NSMenu {
            let item = NSMenuItem()
            item.title = title
            let submenu = NSMenu(title: title)
            item.submenu = submenu
            bar.addItem(item)
            return submenu
        }
        func item(_ menu: NSMenu, _ title: String, _ action: Selector, _ key: String = "",
                  modifiers: NSEvent.ModifierFlags = .command, target: AnyObject? = nil) {
            let entry = NSMenuItem(title: title, action: action, keyEquivalent: key)
            entry.keyEquivalentModifierMask = modifiers
            entry.target = target
            menu.addItem(entry)
        }
        let application = menu("Morph")
        item(application, "About Morph", #selector(NSApplication.orderFrontStandardAboutPanel(_:)), target: NSApp)
        application.addItem(.separator())
        let servicesItem = NSMenuItem(title: "Services", action: nil, keyEquivalent: "")
        let services = NSMenu(title: "Services")
        servicesItem.submenu = services
        application.addItem(servicesItem)
        NSApp.servicesMenu = services
        application.addItem(.separator())
        item(application, "Hide Morph", #selector(NSApplication.hide(_:)), "h", target: NSApp)
        item(application, "Hide Others", #selector(NSApplication.hideOtherApplications(_:)), "h",
             modifiers: [.command, .option], target: NSApp)
        item(application, "Show All", #selector(NSApplication.unhideAllApplications(_:)), target: NSApp)
        application.addItem(.separator())
        item(application, "Quit Morph", #selector(cancelLaunch(_:)), "q", target: self)
        let file = menu("File")
        item(file, "New Configuration…", #selector(newConfiguration(_:)), "n", target: self)
        item(file, "Edit Configuration…", #selector(editConfiguration(_:)), target: self)
        item(file, "Save", #selector(saveConfiguration(_:)), "s", target: self)
        item(file, "Choose Configuration…", #selector(chooseConfig(_:)), "o", target: self)
        item(file, "Choose Workspace…", #selector(chooseWorkspace(_:)), "o", modifiers: [.command, .shift], target: self)
        file.addItem(.separator())
        item(file, "Close Window", #selector(NSWindow.performClose(_:)), "w")
        let edit = menu("Edit")
        item(edit, "Undo", Selector(("undo:")), "z")
        item(edit, "Redo", Selector(("redo:")), "z", modifiers: [.command, .shift])
        edit.addItem(.separator())
        item(edit, "Cut", #selector(NSText.cut(_:)), "x")
        item(edit, "Copy", #selector(NSText.copy(_:)), "c")
        item(edit, "Paste", #selector(NSText.paste(_:)), "v")
        item(edit, "Select All", #selector(NSText.selectAll(_:)), "a")
        let windows = menu("Window")
        item(windows, "Minimize", #selector(NSWindow.performMiniaturize(_:)), "m")
        windows.addItem(.separator())
        item(windows, "Bring All to Front", #selector(NSApplication.arrangeInFront(_:)), target: NSApp)
        NSApp.windowsMenu = windows
        NSApp.mainMenu = bar
    }

    func validateMenuItem(_ menuItem: NSMenuItem) -> Bool {
        if menuItem.action == #selector(cancelLaunch(_:)) { return true }
        if showingWeb && editor == nil { return false }
        if menuItem.action == #selector(saveConfiguration(_:)) { return editor != nil && editor?.isSaving == false }
        if menuItem.action == #selector(deleteConfiguration(_:)) {
            return selectedConfig != nil && !saving && !picking && !openingEditor && editor == nil && !deletingConfiguration
        }
        if menuItem.action == #selector(newConfiguration(_:)) || menuItem.action == #selector(editConfiguration(_:)) {
            return !saving && !picking && !openingEditor
                && (menuItem.action != #selector(editConfiguration(_:)) || selectedConfig != nil)
        }
        if menuItem.action == #selector(chooseConfig(_:)) || menuItem.action == #selector(chooseWorkspace(_:)) {
            return !saving && !picking
        }
        return true
    }

    @objc func chooseConfig(_ sender: Any?) { showFilePanel(choosingDirectory: false) }
    @objc func chooseWorkspace(_ sender: Any?) { showFilePanel(choosingDirectory: true) }

    func showFilePanel(choosingDirectory: Bool) {
        guard !saving, !picking, window.attachedSheet == nil else { return }
        picking = true
        let started = DispatchTime.now().uptimeNanoseconds
        DispatchQueue.main.async {
            let reused = self.filePanel != nil
            let panel = self.filePanel ?? NSOpenPanel()
            self.filePanel = panel
            let creationMS = Double(DispatchTime.now().uptimeNanoseconds - started) / 1_000_000
            self.panelLog.info("File panel ready: reused=\(reused, privacy: .public), elapsed_ms=\(creationMS, privacy: .public)")
            panel.canChooseFiles = !choosingDirectory
            panel.canChooseDirectories = choosingDirectory
            panel.canCreateDirectories = choosingDirectory
            panel.allowsMultipleSelection = false
            panel.allowedContentTypes = choosingDirectory ? [.folder] : [UTType(filenameExtension: "toml") ?? .plainText]
            panel.title = choosingDirectory ? "Choose Workspace" : "Choose Configuration"
            panel.message = choosingDirectory ? "Choose the folder where Morph will work." : "Choose a TOML configuration file."
            panel.prompt = choosingDirectory ? "Choose" : "Open"
            panel.directoryURL = choosingDirectory ? self.directory
                : self.selectedConfig?.deletingLastPathComponent()
                    ?? FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent(".morph")
            panel.beginSheetModal(for: self.window) { response in
                let selected = response == .OK ? panel.url : nil
                panel.orderOut(nil)
                self.picking = false
                if let url = selected {
                    if choosingDirectory {
                        self.directory = url
                        self.refreshWorkspace()
                    } else {
                        if !self.configURLs.contains(url) { self.configURLs.append(url) }
                        self.refreshConfigs(selecting: url)
                        self.refreshCredentials()
                    }
                }
            }
            let requestMS = Double(DispatchTime.now().uptimeNanoseconds - started) / 1_000_000
            self.panelLog.info("File sheet presentation requested: elapsed_ms=\(requestMS, privacy: .public)")
        }
    }

    func setSaving(_ value: Bool) {
        saving = value
        mode.isEnabled = !value
        environmentSetup.busy = value
        readyBadge.isEnabled = !value
        if value { progress.startAnimation(nil) } else { progress.stopAnimation(nil) }
        for control in [configs, configurationMenu, change, retry] { control.isEnabled = !value }
        terminalPicker.isEnabled = !value && environmentSetup.ready && environmentSetup.terminalApplications.count > 1
        for field in fields.values { field.isEnabled = !value }
        updateLaunchButton()
    }

    @objc func launch(_ sender: Any?) {
        guard !showingWeb, showingSession, !transitioning, environmentSetup.ready, !environmentSetup.preview, !saving, editor == nil, !openingEditor, let config = selectedConfig, let expected = snapshot else { return }
        guard let terminal = environmentSetup.terminalApplication else {
            showStatus("Choose an installed terminal before starting.", isError: true)
            return
        }
        let placeholder = UUID().uuidString
        let arguments: [String]
        do { arguments = try terminalArguments(workspace: directory, handoffPath: placeholder, terminal: terminal) }
        catch { showStatus(error.localizedDescription, isError: true); return }
        guard let binary = environmentSetup.morphPath, let resolved = environmentSetup.resolvedEnvironment,
              let python = environmentSetup.pythonPath else {
            showStatus("The Morph executable could not be found.", isError: true)
            return
        }
        let workspacePath = directory.path
        let inputs = fields.mapValues { $0.stringValue }
        setSaving(true)
        showStatus("Starting Morph…")
        credentialQueue.async {
            let result = Result {
                var isDirectory: ObjCBool = false
                guard FileManager.default.fileExists(atPath: workspacePath, isDirectory: &isDirectory), isDirectory.boolValue else {
                    throw LauncherFailure(message: "Choose an existing workspace folder before starting.")
                }
                guard try inspectConfiguration(config, environment: resolved.values, python: python, cancellation: self.environmentSetup.shellCancellation) == expected else {
                    throw LauncherFailure(message: "The configuration changed. Click Check again before launching.")
                }
                let values = try prepareCredentials(expected.names, inputs: inputs, vault: SystemCredentialVault())
                let envelope = LaunchEnvelope(binary: binary,
                    arguments: ["-c", config.path, "-w", workspacePath],
                    fingerprint: expected.fingerprint, environment: values,
                    processEnvironment: resolved.values, python: python)
                let handoff = try CredentialHandoff()
                defer { handoff.cancel() }
                DispatchQueue.main.async { self.activeHandoff = handoff }
                try startTerminal(arguments.map { $0.replacingOccurrences(of: placeholder, with: handoff.path) })
                try handoff.deliver(envelope)
            }
            DispatchQueue.main.async {
                self.activeHandoff = nil
                self.setSaving(false)
                switch result {
                case .success:
                    self.preferences.set(terminal.bundleIdentifier, forKey: "lastTerminal")
                    NSApplication.shared.terminate(nil)
                case .failure(let error):
                    self.showStatus(error.localizedDescription, isError: true)
                    self.snapshot = nil
                    self.updateLaunchButton()
                }
            }
        }
    }

    @objc func saveConfiguration(_ sender: Any?) { editor?.saveDocument(sender) }

    func closeEditorThen(_ action: @escaping () -> Void) {
        if let current = editor { current.requestClose { closed in if closed { action() } } }
        else { action() }
    }

    @objc func newConfiguration(_ sender: Any?) {
        guard !saving, !picking, !openingEditor else { return }
        closeEditorThen { self.presentNewConfiguration() }
    }

    func presentNewConfiguration() {
        guard window.attachedSheet == nil else { return }
        let folder = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent(".morph")
        do { try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true) }
        catch { showStatus(error.localizedDescription, isError: true); return }
        let panel = NSSavePanel()
        savePanel = panel
        picking = true
        panel.title = "New Configuration"
        panel.prompt = "Create"
        panel.allowedContentTypes = [UTType(filenameExtension: "toml") ?? .plainText]
        panel.canCreateDirectories = true
        panel.directoryURL = folder
        panel.nameFieldStringValue = FileManager.default.fileExists(atPath: folder.appendingPathComponent("config.toml").path)
            ? "new-config.toml" : "config.toml"
        panel.beginSheetModal(for: window) { response in
            let destination = response == .OK ? panel.url : nil
            panel.orderOut(nil)
            self.savePanel = nil
            self.picking = false
            guard let url = destination else { return }
            guard let template = Bundle.main.url(forResource: "starter-config", withExtension: "toml") else {
                self.showStatus("The starter template is missing. Rebuild Morph.app.", isError: true)
                return
            }
            do { try createInitialConfiguration(at: url, template: template) }
            catch { self.showStatus(error.localizedDescription, isError: true); return }
            self.openEditor(url)
        }
    }

    @objc func editConfiguration(_ sender: Any?) {
        guard !saving, !picking, !openingEditor, let url = selectedConfig else { return }
        if let current = editor, current.url == url.resolvingSymlinksInPath() { current.show(); return }
        closeEditorThen { self.openEditor(url) }
    }

    func selectConfiguration(_ url: URL) {
        if !configURLs.contains(url) { configURLs.append(url) }
        refreshConfigs(selecting: url)
        refreshCredentials(preservingInputs: true)
    }

    func openEditor(_ source: URL) {
        openingEditor = true
        updateLaunchButton()
        let url = source.resolvingSymlinksInPath()
        credentialQueue.async {
            let result = Result { try readConfigurationText(url) }
            DispatchQueue.main.async {
                self.openingEditor = false
                switch result {
                case .success(let text):
                    self.selectConfiguration(url)
                    let document = ConfigurationEditor(url: url, text: text,
                        inspectionEnvironment: self.environmentSetup.resolvedEnvironment?.values ?? ProcessInfo.processInfo.environment,
                        inspectionPython: self.environmentSetup.pythonPath,
                        inspectionCancellation: self.environmentSetup.shellCancellation, onSaved: { [weak self = self] saved in
                        self?.selectConfiguration(saved)
                    }, onClosed: { [weak self = self] in
                        self?.editor = nil
                        self?.updateLaunchButton()
                        self?.window.makeKeyAndOrderFront(nil)
                    })
                    self.editor = document
                    document.show()
                case .failure(let error): self.showStatus(error.localizedDescription, isError: true)
                }
                self.updateLaunchButton()
            }
        }
    }

    @objc func deleteConfiguration(_ sender: Any?) {
        guard !saving, !picking, !openingEditor, !deletingConfiguration,
              editor == nil, window.attachedSheet == nil, let url = selectedConfig else { return }
        let alert = NSAlert()
        alert.messageText = "Move “\(url.lastPathComponent)” to Trash?"
        alert.informativeText = "You can restore this configuration from Trash. Saved API keys will be kept.\n\n" + url.path
        alert.addButton(withTitle: "Move to Trash")
        alert.addButton(withTitle: "Cancel").keyEquivalent = "\r"
        alert.buttons.first?.keyEquivalent = ""
        alert.beginSheetModal(for: window) { response in
            alert.window.orderOut(nil)
            guard response == .alertFirstButtonReturn else { return }
            self.deletingConfiguration = true
            self.setSaving(true)
            self.requestID = UUID()
            self.credentialQueue.async {
                let result = Result { try FileManager.default.trashItem(at: url, resultingItemURL: nil) }
                DispatchQueue.main.async {
                    self.deletingConfiguration = false
                    self.setSaving(false)
                    switch result {
                    case .success:
                        self.configURLs.removeAll { $0 == url }
                        if self.preferences.string(forKey: "lastConfiguration") == url.path {
                            self.preferences.removeObject(forKey: "lastConfiguration")
                        }
                        self.refreshConfigs(selecting: nil)
                        self.refreshCredentials()
                    case .failure(let error):
                        self.refreshCredentials(preservingInputs: true)
                        self.showStatus(error.localizedDescription, isError: true)
                    }
                }
            }
        }
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard !openingEditor, !deletingConfiguration else { return .terminateCancel }
        guard let current = editor else { return .terminateNow }
        if current.isSaving { return .terminateCancel }
        DispatchQueue.main.async {
            current.requestClose { closed in sender.reply(toApplicationShouldTerminate: closed) }
        }
        return .terminateLater
    }

    func applicationWillTerminate(_ notification: Notification) {
        pendingSession?.cancel()
        webService.setVisible(false)
        environmentSetup.shellCancellation.cancel()
        activeHandoff?.cancel()
    }

    @objc func cancelLaunch(_ sender: Any?) {
        activeHandoff?.cancel()
        NSApplication.shared.terminate(nil)
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        activeHandoff?.cancel()
        NSApplication.shared.terminate(nil)
        return false
    }
}

final class EnvironmentSetup: NSObject {
    let preferences: UserDefaults
    let view = NSStackView()
    let summary = NSTextField(labelWithString: "Checking your environment…")
    let steps = NSView()
    let taskCard = NSStackView()
    let pathsPanel = NSStackView()
    var expanded = false
    let previewLabel = NSTextField(labelWithString: "Preview · installation is simulated")
    let detail = NSTextField(wrappingLabelWithString: "")
    let install = NSButton(title: "Install", target: nil, action: nil)
    let retry = NSButton(title: "Check Again", target: nil, action: nil)
    let preview = CommandLine.arguments.contains("--preview-setup")
    var resolvedEnvironment: LauncherEnvironment?
    var homebrewPath: String?
    var morphPath: String?
    var terminalApplications: [LauncherTerminal] = []
    var terminalApplication: LauncherTerminal?
    var pythonPath: String?
    var busy = false
    let shellCancellation = ShellProbeCancellation()
    var terminalName = "Kitty"
    var previewStep = 0
    var ready = false
    var checking = false
    var command: String?
    var onChange: (() -> Void)?

    init(preferences: UserDefaults = .standard) {
        self.preferences = preferences
        super.init()
        view.orientation = .vertical
        view.alignment = .leading
        view.spacing = 12
        summary.font = .systemFont(ofSize: 12, weight: .semibold)
        detail.font = .systemFont(ofSize: 11)
        detail.textColor = .secondaryLabelColor
        detail.preferredMaxLayoutWidth = 210
        detail.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        summary.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        install.bezelStyle = .rounded
        install.controlSize = .small
        install.bezelColor = .controlAccentColor
        install.contentTintColor = .white
        install.target = self
        install.action = #selector(installDependencies(_:))
        retry.bezelStyle = .rounded
        retry.controlSize = .small
        retry.target = self
        retry.action = #selector(check(_:))
        for button in [install, retry] {
            button.setContentCompressionResistancePriority(.required, for: .horizontal)
        }
        let copy = NSStackView(views: [summary, detail])
        copy.orientation = .vertical
        copy.alignment = .leading
        copy.spacing = 3
        taskCard.orientation = .horizontal
        taskCard.alignment = .centerY
        taskCard.spacing = 8
        taskCard.edgeInsets = NSEdgeInsets(top: 12, left: 12, bottom: 12, right: 12)
        taskCard.wantsLayer = true
        taskCard.layer?.backgroundColor = NSColor.controlAccentColor.withAlphaComponent(0.07).cgColor
        taskCard.layer?.cornerRadius = 8
        for child in [copy, NSView(), install, retry] { taskCard.addArrangedSubview(child) }
        previewLabel.font = .systemFont(ofSize: 10)
        previewLabel.textColor = .tertiaryLabelColor
        previewLabel.isHidden = !preview
        pathsPanel.orientation = .vertical
        pathsPanel.alignment = .leading
        pathsPanel.spacing = 10
        pathsPanel.edgeInsets = NSEdgeInsets(top: 12, left: 12, bottom: 12, right: 12)
        pathsPanel.wantsLayer = true
        pathsPanel.layer?.backgroundColor = NSColor.controlBackgroundColor.cgColor
        pathsPanel.layer?.cornerRadius = 8
        pathsPanel.isHidden = true
        for child in [steps, taskCard, previewLabel] { view.addArrangedSubview(child) }
        view.detachesHiddenViews = true
        steps.widthAnchor.constraint(equalTo: view.widthAnchor).isActive = true
        steps.heightAnchor.constraint(equalToConstant: 48).isActive = true
        taskCard.widthAnchor.constraint(equalTo: view.widthAnchor).isActive = true
        install.isEnabled = false
        retry.isEnabled = false
        renderSteps([false, false, false, false], checking: true)
    }

    func renderPaths(_ entries: [(String, String?)]) {
        for child in pathsPanel.arrangedSubviews {
            pathsPanel.removeArrangedSubview(child)
            child.removeFromSuperview()
        }
        let title = NSTextField(labelWithString: "Environment")
        title.font = .systemFont(ofSize: 12, weight: .semibold)
        let refresh = NSButton(title: "Check Again", target: self, action: #selector(check(_:)))
        refresh.bezelStyle = .rounded
        refresh.controlSize = .small
        let header = NSStackView(views: [title, NSView(), refresh])
        pathsPanel.addArrangedSubview(header)
        header.widthAnchor.constraint(equalTo: pathsPanel.widthAnchor, constant: -24).isActive = true
        for (name, path) in entries {
            let checkmark = NSTextField(labelWithString: "✓")
            checkmark.textColor = .systemGreen
            let label = NSTextField(labelWithString: name)
            label.font = .systemFont(ofSize: 11, weight: .medium)
            label.widthAnchor.constraint(equalToConstant: 68).isActive = true
            let value = NSTextField(wrappingLabelWithString: path ?? "Not found")
            value.font = .monospacedSystemFont(ofSize: 11, weight: .regular)
            value.textColor = .secondaryLabelColor
            value.isSelectable = true
            value.lineBreakMode = .byCharWrapping
            value.preferredMaxLayoutWidth = 360
            value.toolTip = path
            value.setAccessibilityLabel(name + " path")
            value.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
            value.setContentHuggingPriority(.defaultLow, for: .horizontal)
            let row = NSStackView(views: [checkmark, label, value])
            row.alignment = .firstBaseline
            row.spacing = 8
            pathsPanel.addArrangedSubview(row)
            row.widthAnchor.constraint(equalTo: pathsPanel.widthAnchor, constant: -24).isActive = true
        }
    }

    func renderEnvironmentPaths() {
        renderPaths([("Homebrew", preview ? "Simulated" : homebrewPath),
                     ("Morph", preview ? "Simulated" : morphPath),
                     (terminalName, preview ? "Simulated" : terminalApplication?.applicationURL.path),
                     ("Python", preview ? "Simulated" : pythonPath),
                     ("Shell", preview ? "Simulated" : resolvedEnvironment?.shell)])
    }

    func selectTerminal(_ terminal: LauncherTerminal) {
        guard ready, !busy, terminalApplications.contains(terminal) else { return }
        terminalApplication = terminal
        terminalName = terminal.name
        preferences.set(terminal.bundleIdentifier, forKey: "lastTerminal")
        renderSteps([true, true, true, true])
        renderEnvironmentPaths()
        onChange?()
    }

    func renderSteps(_ satisfied: [Bool], checking: Bool = false) {
        for child in steps.subviews { child.removeFromSuperview() }
        let columns = NSStackView()
        columns.orientation = .horizontal
        columns.distribution = .fillEqually
        columns.spacing = 0
        columns.translatesAutoresizingMaskIntoConstraints = false
        steps.addSubview(columns)
        NSLayoutConstraint.activate([
            columns.leadingAnchor.constraint(equalTo: steps.leadingAnchor),
            columns.trailingAnchor.constraint(equalTo: steps.trailingAnchor),
            columns.topAnchor.constraint(equalTo: steps.topAnchor),
            columns.bottomAnchor.constraint(equalTo: steps.bottomAnchor)])
        let current = satisfied.firstIndex(of: false)
        var previousBadge: NSView?
        for (index, title) in ["Homebrew", "Morph", terminalName, "Python"].enumerated() {
            let done = satisfied[index]
            let active = !checking && current == index
            let color: NSColor = done ? .systemGreen : active ? .controlAccentColor : .tertiaryLabelColor
            let badge = NSView()
            badge.wantsLayer = true
            badge.layer?.backgroundColor = (done || active ? color : NSColor.quaternaryLabelColor).cgColor
            badge.layer?.cornerRadius = 11
            badge.widthAnchor.constraint(equalToConstant: 22).isActive = true
            badge.heightAnchor.constraint(equalToConstant: 22).isActive = true
            let number = NSTextField(labelWithString: done ? "✓" : String(index + 1))
            number.font = .systemFont(ofSize: 12, weight: .semibold)
            number.textColor = done || active ? .white : .secondaryLabelColor
            number.translatesAutoresizingMaskIntoConstraints = false
            badge.addSubview(number)
            NSLayoutConstraint.activate([
                number.centerXAnchor.constraint(equalTo: badge.centerXAnchor),
                number.centerYAnchor.constraint(equalTo: badge.centerYAnchor)])
            let name = NSTextField(labelWithString: title)
            name.font = .systemFont(ofSize: 11, weight: active ? .semibold : .regular)
            name.textColor = active ? .controlAccentColor : .secondaryLabelColor
            let column = NSStackView(views: [badge, name])
            column.orientation = .vertical
            column.spacing = 6
            column.alignment = .centerX
            columns.addArrangedSubview(column)
            if let previous = previousBadge {
                let line = NSView()
                line.translatesAutoresizingMaskIntoConstraints = false
                line.wantsLayer = true
                line.layer?.backgroundColor = (satisfied[index - 1] ? NSColor.systemGreen : NSColor.separatorColor).cgColor
                steps.addSubview(line, positioned: .below, relativeTo: columns)
                NSLayoutConstraint.activate([
                    line.leadingAnchor.constraint(equalTo: previous.trailingAnchor),
                    line.trailingAnchor.constraint(equalTo: badge.leadingAnchor),
                    line.centerYAnchor.constraint(equalTo: badge.centerYAnchor),
                    line.heightAnchor.constraint(equalToConstant: 1)])
            }
            previousBadge = badge
        }
    }

    @objc func check(_ sender: Any?) {
        guard !checking, !busy else { return }
        if preview && sender != nil { previewStep = min(previewStep + 1, 4) }
        let simulatedStep = previewStep
        let terminalIdentifier = terminalApplication?.bundleIdentifier ?? preferences.string(forKey: "lastTerminal")
        checking = true
        ready = false
        install.isEnabled = false
        retry.isEnabled = false
        summary.stringValue = "Loading your shell environment…"
        summary.textColor = .labelColor
        steps.isHidden = false
        taskCard.isHidden = false
        pathsPanel.isHidden = true
        detail.isHidden = false
        detail.stringValue = "Checking in the background…"
        onChange?()
        DispatchQueue.global(qos: .userInitiated).async {
            let resolved: LauncherEnvironment
            do {
                resolved = self.preview ? LauncherEnvironment(shell: launcherDefaultShell(), values: ProcessInfo.processInfo.environment)
                    : try resolveLauncherEnvironment(cancellation: self.shellCancellation)
            } catch {
                DispatchQueue.main.async {
                    self.checking = false
                    self.resolvedEnvironment = nil
                    self.morphPath = nil
                    self.pythonPath = nil
                    self.summary.stringValue = "Could not load the shell environment"
                    self.summary.textColor = .systemRed
                    self.detail.stringValue = error.localizedDescription
                    self.install.isHidden = true
                    self.retry.isHidden = false
                    self.retry.isEnabled = true
                    self.onChange?()
                }
                return
            }
            let brew = launcherExecutable("brew", environment: resolved.values)
            let morph = morphExecutable(environment: resolved.values)
            let python = !self.preview && brew != nil
                ? launcherPythonExecutable(environment: resolved.values, cancellation: self.shellCancellation) : nil
            let terminals = supportedTerminals()
            let terminal = preferredTerminal(in: terminals, identifier: terminalIdentifier)
            let satisfied = self.preview ? (0..<4).map { $0 < simulatedStep }
                : [brew != nil, morph != nil, terminal != nil, python != nil]
            let current = satisfied.firstIndex(of: false)
            let formula = Bundle.main.object(forInfoDictionaryKey: "MorphHomebrewFormula") as? String ?? "oxund/morph/morph"
            let arguments: [String]
            switch current {
            case 1: arguments = [brew ?? "brew", "install", formula]
            case 2: arguments = [brew ?? "brew", "install", "--cask", "kitty"]
            case 3: arguments = [brew ?? "brew", "install", "python@3.14"]
            default: arguments = []
            }
            let installCommand = arguments.map(shellQuote).joined(separator: " ")
            let command: String
            if current == 1 && formula == "oxund/morph/morph" {
                let brewCommand = shellQuote(brew ?? "brew")
                command = brewCommand + " tap oxund/morph && "
                    + "if " + brewCommand + " help trust >/dev/null 2>&1; then "
                    + brewCommand + " trust --formula oxund/morph/morph; "
                    + "else true; fi && " + installCommand
            } else {
                command = installCommand
            }
            DispatchQueue.main.async {
                self.checking = false
                self.ready = current == nil
                self.resolvedEnvironment = resolved
                self.homebrewPath = brew
                self.morphPath = morph
                self.terminalApplications = terminals
                self.terminalApplication = terminal
                self.pythonPath = python
                self.command = arguments.isEmpty ? nil : command
                self.summary.stringValue = current.map { ["Install Homebrew", "Install Morph", "Install Kitty", "Install Python"][$0] } ?? "Environment ready"
                self.summary.textColor = self.ready ? .systemGreen : .labelColor
                self.terminalName = self.preview && !satisfied[2] ? "Kitty" : (terminal?.name ?? "Kitty")
                self.renderSteps(satisfied)
                self.renderEnvironmentPaths()
                self.taskCard.isHidden = false
                self.steps.isHidden = false
                self.detail.isHidden = false
                self.install.isHidden = self.ready
                self.retry.isHidden = self.ready && !self.preview
                let explanations = ["Required to install Morph and Kitty.",
                    "Trust the Morph Homebrew formula, then install Morph.",
                    "A terminal for your Morph sessions.",
                    "Required to read configuration files."]
                self.detail.stringValue = current.map { explanations[$0] } ?? "Continue to choose a configuration and workspace."
                self.taskCard.toolTip = command.isEmpty ? "Install Homebrew from brew.sh" : command
                self.install.title = current == 0 ? "Install Homebrew…" : current == 2 ? "Install Kitty…" : current == 3 ? "Install Python…" : "Install Morph…"
                self.install.attributedTitle = NSAttributedString(string: self.install.title, attributes: [
                    .foregroundColor: NSColor.white,
                    .font: NSFont.systemFont(ofSize: NSFont.smallSystemFontSize)])
                self.retry.title = "Check Again"
                self.install.isEnabled = !self.ready
                self.retry.isEnabled = !self.ready || self.preview
                self.onChange?()
            }
        }
    }

    @objc func installDependencies(_ sender: Any?) {
        if preview { check(sender); return }
        guard let command = command else {
            NSWorkspace.shared.open(URL(string: "https://brew.sh")!)
            return
        }
        install.isEnabled = false
        detail.stringValue = "Finish installation in Terminal, then click Check Again.\n" + command
        let script = "on run argv\ntell application \"Terminal\"\nactivate\ndo script (item 1 of argv)\nend tell\nend run"
        DispatchQueue.global(qos: .userInitiated).async {
            do {
                try startTerminal(["osascript", "-e", script, command])
                return
            } catch {}
            DispatchQueue.main.async {
                self.detail.stringValue = "Could not open Terminal. Run this command, then check again:\n" + command
                self.install.isEnabled = true
                self.onChange?()
            }
        }
    }
}

#if !MORPH_LAUNCHER_TEST
@main
struct MorphLauncher {
    static func main() {
        let arguments = CommandLine.arguments
        do { if try handleShellEnvironmentMode(arguments) { return } }
        catch { exit(1) }
        if arguments.count > 1 && arguments[1] == "--run" {
            do {
                guard arguments.count == 4, arguments[2] == "--handoff" else {
                    throw LauncherFailure(message: "Reopen Morph.app to create a new launch request.")
                }
                try runMorph(handoffPath: arguments[3])
            }
            catch {
                let message = "Morph: " + error.localizedDescription + "\n"
                FileHandle.standardError.write(Data(message.utf8))
                exit(1)
            }
        }
        let app = NSApplication.shared
        app.setActivationPolicy(.regular)
        app.finishLaunching()
        app.activate(ignoringOtherApps: true)
        let controller = LaunchWindow()
        app.delegate = controller
        controller.installMenuBar()
        DispatchQueue.main.async {
            controller.window.makeKeyAndOrderFront(nil)
            app.activate(ignoringOtherApps: true)
            controller.environmentSetup.check(nil)
        }
        withExtendedLifetime(controller) { app.run() }
    }
}
#endif
