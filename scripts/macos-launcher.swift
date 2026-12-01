import AppKit
import UniformTypeIdentifiers
import OSLog

func shellQuote(_ text: String) -> String {
    return "'" + text.replacingOccurrences(of: "'", with: "'\\''") + "'"
}

func terminalArguments(workspace: URL, handoffPath: String) throws -> [String] {
    guard let launcher = Bundle.main.url(forResource: "launch-morph", withExtension: "sh") else {
        throw LauncherFailure(message: "The bundled launch script is missing.")
    }
    let command = "cd -- " + shellQuote(workspace.path) + " && exec " + shellQuote(launcher.path)
        + " --handoff " + shellQuote(handoffPath)
    let identifiers = ["net.kovidgoyal.kitty", "com.googlecode.iterm2", "com.mitchellh.ghostty"]
    guard let terminal = identifiers.compactMap({ id in
        NSWorkspace.shared.urlForApplication(withBundleIdentifier: id).map { (id, $0) }
    }).first else {
        throw LauncherFailure(message: "Install Kitty, iTerm2, or Ghostty, then open Morph again.")
    }
    switch terminal.0 {
    case "net.kovidgoyal.kitty":
        guard let configURL = Bundle.main.url(forResource: "macos-kitty", withExtension: "conf") else {
            throw LauncherFailure(message: "The bundled Kitty configuration is missing.")
        }
        let settings = try String(contentsOf: configURL, encoding: .utf8)
        var arguments = ["open", "-n", "-a", terminal.1.path, "--args", "--session", "none", "--title", "Morph"]
        for line in settings.split(separator: "\n") {
            let fields = line.split(maxSplits: 1, whereSeparator: { $0.isWhitespace })
            if fields.count == 2 && !fields[0].hasPrefix("#") {
                arguments += ["--override", String(fields[0]) + "=" + String(fields[1])]
            }
        }
        return arguments + ["--directory", workspace.path, "/bin/zsh", "-lic", command]
    case "com.googlecode.iterm2":
        let script = """
        on run argv
            tell application id "com.googlecode.iterm2"
                create window with default profile command (item 1 of argv)
                activate
            end tell
        end run
        """
        return ["osascript", "-e", script, "/bin/zsh -lic " + shellQuote(command)]
    default:
        return ["open", "-n", "-a", terminal.1.path, "--args",
            "--working-directory=" + workspace.path, "-e", "/bin/zsh", "-lic", command]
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
    let configs = NSPopUpButton()
    let workspace = NSPathControl()
    let status = NSTextField(wrappingLabelWithString: "Loading configurations…")
    let credentialSummary = NSTextField(labelWithString: "")
    let credentialScroll = NSScrollView()
    let credentialDetails = NSView()
    let browse = NSButton(title: "Choose…", target: nil, action: nil)
    let newConfig = NSButton(title: "New…", target: nil, action: nil)
    let editConfig = NSButton(title: "Edit…", target: nil, action: nil)
    let deleteConfig = NSButton(title: "Delete…", target: nil, action: nil)
    var deletingConfiguration = false
    var editor: ConfigurationEditor?
    var openingEditor = false
    var savePanel: NSSavePanel?
    let change = NSButton(title: "Choose…", target: nil, action: nil)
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
    let panelLog = Logger(subsystem: "com.morph.terminal-launcher", category: "file-picker")
    let credentialQueue = DispatchQueue(label: "com.morph.launcher.credentials", qos: .userInitiated)

    var selectedConfig: URL? {
        guard configURLs.indices.contains(configs.indexOfSelectedItem) else { return nil }
        return configURLs[configs.indexOfSelectedItem]
    }

    override init() {
        super.init()
        window.title = "Morph"
        window.delegate = self
        window.isReleasedWhenClosed = false
        window.isOpaque = true
        window.backgroundColor = .windowBackgroundColor
        window.autorecalculatesKeyViewLoop = true
        guard let content = window.contentView else { return }

        root.orientation = .vertical
        root.clipsToBounds = false
        credentialDetails.clipsToBounds = false
        root.distribution = .fill
        root.alignment = .leading
        root.spacing = 18
        root.detachesHiddenViews = false
        root.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(root)
        NSLayoutConstraint.activate([
            root.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 24),
            root.topAnchor.constraint(equalTo: content.topAnchor, constant: 24),
            root.widthAnchor.constraint(equalToConstant: 512)])

        let icon = NSImageView()
        icon.image = NSApplication.shared.applicationIconImage
        icon.imageScaling = .scaleProportionallyUpOrDown
        icon.widthAnchor.constraint(equalToConstant: 40).isActive = true
        icon.heightAnchor.constraint(equalToConstant: 40).isActive = true
        let title = NSTextField(labelWithString: "New Session")
        title.font = .systemFont(ofSize: 19, weight: .semibold)
        let subtitle = NSTextField(labelWithString: "Choose where Morph will work.")
        subtitle.textColor = .secondaryLabelColor
        let heading = stack([title, subtitle], orientation: .vertical, spacing: 3)
        heading.alignment = .leading
        let header = stack([icon, heading], orientation: .horizontal, spacing: 12)
        header.alignment = .centerY
        addFullWidth(header)

        configs.target = self
        configs.action = #selector(configChanged(_:))
        configs.setAccessibilityLabel("Configuration")
        configs.setContentHuggingPriority(.defaultLow, for: .horizontal)
        configs.isEnabled = false
        configs.addItem(withTitle: "Loading…")
        browse.target = self
        browse.action = #selector(chooseConfig(_:))
        browse.bezelStyle = .rounded
        browse.setAccessibilityLabel("Choose configuration file")
        workspace.pathStyle = .standard
        workspace.isEditable = false
        workspace.setAccessibilityLabel("Workspace")
        workspace.setContentHuggingPriority(.defaultLow, for: .horizontal)
        workspace.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        change.target = self
        change.action = #selector(chooseWorkspace(_:))
        change.bezelStyle = .rounded
        change.setAccessibilityLabel("Choose workspace folder")
        for button in [browse, change] { button.widthAnchor.constraint(greaterThanOrEqualToConstant: 80).isActive = true }
        let configurationRow = stack([configs, browse], orientation: .horizontal, spacing: 8)
        newConfig.target = self
        newConfig.action = #selector(newConfiguration(_:))
        editConfig.target = self
        editConfig.action = #selector(editConfiguration(_:))
        for button in [newConfig, editConfig] { button.bezelStyle = .rounded }
        deleteConfig.target = self
        deleteConfig.action = #selector(deleteConfiguration(_:))
        deleteConfig.isBordered = false
        deleteConfig.attributedTitle = NSAttributedString(string: "Delete…", attributes: [
            .foregroundColor: NSColor.secondaryLabelColor,
            .font: NSFont.systemFont(ofSize: NSFont.systemFontSize),
            .underlineStyle: NSUnderlineStyle.single.rawValue])
        deleteConfig.toolTip = "Move the selected configuration to Trash"
        deleteConfig.setAccessibilityLabel("Delete configuration")
        let configurationActions = stack([newConfig, editConfig, deleteConfig, NSView()], orientation: .horizontal, spacing: 8)
        let workspaceRow = stack([workspace, change], orientation: .horizontal, spacing: 8)
        let form = NSGridView(views: [[formLabel("Configuration:"), configurationRow],
                                      [NSView(), configurationActions],
                                      [formLabel("Workspace:"), workspaceRow]])
        form.clipsToBounds = false
        form.rowSpacing = 12
        form.columnSpacing = 12
        form.yPlacement = .center
        form.rowAlignment = .firstBaseline
        form.column(at: 0).xPlacement = .trailing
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
        let disclosure = stack([credentialsToggle, credentialTitle, NSView(), credentialSummary, progress, retry],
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
        let actions = stack([NSView(), cancel, launchButton], orientation: .horizontal, spacing: 8)
        actions.alignment = .centerY
        addFullWidth(actions)
        refreshWorkspace()
        updateLaunchButton()
        fitWindow()
        window.center()
        window.initialFirstResponder = configs
        loadConfigurations()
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

    func formLabel(_ title: String) -> NSTextField {
        let label = NSTextField(labelWithString: title)
        label.alignment = .right
        label.lineBreakMode = .byTruncatingMiddle
        label.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        return label
    }

    func fitWindow() {
        root.layoutSubtreeIfNeeded()
        let height = ceil(root.fittingSize.height) + 48
        guard height > 48 && height < 1600 else { return }
        let previous = window.frame
        var frame = window.frameRect(forContentRect: NSRect(x: 0, y: 0, width: 560, height: height))
        frame.origin = NSPoint(x: previous.minX, y: previous.maxY - frame.height)
        window.setFrame(frame, display: window.isVisible)
    }

    func showStatus(_ message: String, isError: Bool = false) {
        status.stringValue = message
        status.textColor = isError ? .systemRed : .secondaryLabelColor
        fitWindow()
    }

    func loadConfigurations() {
        let remembered = UserDefaults.standard.string(forKey: "lastConfiguration")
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
                if current == nil { self.refreshCredentials() }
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
        deleteConfig.isEnabled = selectedConfig != nil && !saving && !picking && !openingEditor
            && editor == nil && !deletingConfiguration

        launchButton.isEnabled = !saving && editor == nil && !openingEditor && !deletingConfiguration && snapshot != nil && missingNames.allSatisfy { name in
            guard let field = fields[name] else { return false }
            return !field.stringValue.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
        }
        launchButton.title = fields.values.contains(where: { !$0.stringValue.isEmpty }) ? "Save & Start" : "Start Session"
    }

    func setCredentialsExpanded(_ expanded: Bool) {
        credentialsExpanded = expanded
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
        snapshot = nil
        missingNames = []
        credentialSummary.stringValue = ""
        credentialsToggle.isEnabled = false
        credentialTitle.isEnabled = false
        setCredentialsExpanded(false)
        renderFields([])
        updateLaunchButton()
        guard let config = selectedConfig else {
            showStatus("Choose a configuration to continue.")
            return
        }
        UserDefaults.standard.set(config.path, forKey: "lastConfiguration")
        configs.toolTip = config.path
        showStatus("Checking saved API keys…")
        progress.startAnimation(nil)
        retry.isEnabled = false
        credentialQueue.async {
            let result = Result { () -> (ConfigEnvironment, [String]) in
                let environment = try inspectConfiguration(config)
                return (environment, try missingCredentials(environment.names, vault: SystemCredentialVault()))
            }
            DispatchQueue.main.async {
                guard self.requestID == identifier else { return }
                self.progress.stopAnimation(nil)
                self.retry.isEnabled = true
                switch result {
                case .success(let (environment, missing)):
                    self.snapshot = environment
                    self.missingNames = missing
                    self.credentialsToggle.isEnabled = !environment.names.isEmpty
                    self.credentialTitle.isEnabled = !environment.names.isEmpty
                    self.credentialSummary.stringValue = environment.names.isEmpty ? "Not required"
                        : missing.isEmpty ? "\(environment.names.count) saved" : "\(missing.count) required"
                    self.renderFields(missing + environment.names.filter { !missing.contains($0) }, drafts: drafts)
                    self.setCredentialsExpanded(!missing.isEmpty)
                    self.showStatus(environment.names.isEmpty ? "No additional API keys are needed."
                        : missing.isEmpty ? "Ready to start. Leave saved key fields blank to keep them."
                        : "Add the missing keys once. They are saved securely in Keychain.")
                case .failure(let error):
                    self.showStatus(error.localizedDescription, isError: true)
                }
                self.updateLaunchButton()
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
        if menuItem.action == #selector(saveConfiguration(_:)) { return editor != nil && editor?.isSaving == false }
        if menuItem.action == #selector(newConfiguration(_:)) || menuItem.action == #selector(editConfiguration(_:)) {
            return !saving && !picking && !openingEditor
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
        if value { progress.startAnimation(nil) } else { progress.stopAnimation(nil) }
        for control in [configs, browse, change, retry, newConfig, editConfig] { control.isEnabled = !value }
        for field in fields.values { field.isEnabled = !value }
        updateLaunchButton()
    }

    @objc func launch(_ sender: Any?) {
        guard !saving, editor == nil, !openingEditor, let config = selectedConfig, let expected = snapshot else { return }
        let placeholder = UUID().uuidString
        let arguments: [String]
        do { arguments = try terminalArguments(workspace: directory, handoffPath: placeholder) }
        catch { showStatus(error.localizedDescription, isError: true); return }
        guard let binary = Bundle.main.object(forInfoDictionaryKey: "MorphExecutable") as? String else {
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
                guard try inspectConfiguration(config) == expected else {
                    throw LauncherFailure(message: "The configuration changed. Click Check again before launching.")
                }
                let values = try prepareCredentials(expected.names, inputs: inputs, vault: SystemCredentialVault())
                let envelope = LaunchEnvelope(binary: binary,
                    arguments: ["-c", config.path, "-w", workspacePath],
                    fingerprint: expected.fingerprint, environment: values)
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
                case .success: NSApplication.shared.terminate(nil)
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
                    let document = ConfigurationEditor(url: url, text: text, onSaved: { [weak self = self] saved in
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
                        if UserDefaults.standard.string(forKey: "lastConfiguration") == url.path {
                            UserDefaults.standard.removeObject(forKey: "lastConfiguration")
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

@main
struct MorphLauncher {
    static func main() {
        let arguments = CommandLine.arguments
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
            controller.window.orderFrontRegardless()
            app.activate(ignoringOtherApps: true)
        }
        withExtendedLifetime(controller) { app.run() }
    }
}
