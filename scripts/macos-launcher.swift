import AppKit
import UniformTypeIdentifiers

final class LaunchOptions: NSObject {
    let configs = NSPopUpButton(frame: NSRect(x: 0, y: 0, width: 350, height: 26))
    let workspace = NSTextField(labelWithString: "")
    var configURLs: [URL] = []
    var directory = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Work")

    override init() {
        super.init()
        let configDirectory = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent(".morph")
        configURLs = ((try? FileManager.default.contentsOfDirectory(at: configDirectory,
            includingPropertiesForKeys: [.isRegularFileKey])) ?? [])
            .filter { $0.pathExtension == "toml" && (try? $0.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true }
            .sorted { $0.lastPathComponent < $1.lastPathComponent }
        refreshConfigs()
        if let index = configURLs.firstIndex(where: { $0.lastPathComponent == "config.toml" }) {
            configs.selectItem(at: index)
        }
        refreshWorkspace()
    }

    func refreshConfigs() {
        configs.removeAllItems()
        configs.addItems(withTitles: configURLs.map { $0.lastPathComponent })
        if configURLs.isEmpty {
            configs.addItem(withTitle: "No .toml files found — choose a file")
        }
    }

    func refreshWorkspace() {
        workspace.stringValue = (directory.path as NSString).abbreviatingWithTildeInPath
        workspace.toolTip = directory.path
    }

    @objc func chooseConfig(_ sender: Any?) {
        let panel = NSOpenPanel()
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = false
        panel.allowedContentTypes = [UTType(filenameExtension: "toml") ?? .plainText]
        panel.directoryURL = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent(".morph")
        if panel.runModal() == .OK, let url = panel.url {
            if !configURLs.contains(url) { configURLs.append(url) }
            refreshConfigs()
            configs.selectItem(at: configURLs.firstIndex(of: url)!)
        }
    }

    @objc func chooseWorkspace(_ sender: Any?) {
        let panel = NSOpenPanel()
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.canCreateDirectories = true
        panel.allowsMultipleSelection = false
        panel.directoryURL = directory
        if panel.runModal() == .OK, let url = panel.url {
            directory = url
            refreshWorkspace()
        }
    }

    func view() -> NSView {
        let view = NSView(frame: NSRect(x: 0, y: 0, width: 440, height: 150))
        let configLabel = NSTextField(labelWithString: "Configuration")
        configLabel.frame = NSRect(x: 0, y: 122, width: 440, height: 20)
        configs.frame = NSRect(x: 0, y: 88, width: 340, height: 26)
        let configButton = NSButton(title: "Browse…", target: self, action: #selector(chooseConfig(_:)))
        configButton.frame = NSRect(x: 346, y: 87, width: 94, height: 28)
        let workspaceLabel = NSTextField(labelWithString: "Workspace")
        workspaceLabel.frame = NSRect(x: 0, y: 54, width: 440, height: 20)
        workspace.frame = NSRect(x: 0, y: 16, width: 340, height: 24)
        workspace.lineBreakMode = .byTruncatingMiddle
        let workspaceButton = NSButton(title: "Change…", target: self, action: #selector(chooseWorkspace(_:)))
        workspaceButton.frame = NSRect(x: 346, y: 16, width: 94, height: 28)
        for child in [configLabel, configs, configButton, workspaceLabel, workspace, workspaceButton] {
            view.addSubview(child)
        }
        return view
    }
}

func shellQuote(_ text: String) -> String {
    return "'" + text.replacingOccurrences(of: "'", with: "'\\''") + "'"
}

func run(_ arguments: [String]) throws {
    let process = Process()
    process.executableURL = URL(fileURLWithPath: "/usr/bin/" + arguments[0])
    process.arguments = Array(arguments.dropFirst())
    try process.run()
    process.waitUntilExit()
    if process.terminationStatus != 0 {
        throw NSError(domain: "MorphLauncher", code: Int(process.terminationStatus),
            userInfo: [NSLocalizedDescriptionKey: "The terminal could not be started."])
    }
}

func showError(_ message: String) {
    let alert = NSAlert()
    alert.messageText = "Unable to launch Morph"
    alert.informativeText = message
    alert.alertStyle = .warning
    alert.runModal()
}

final class LaunchWindow: NSObject, NSWindowDelegate {
    let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 488, height: 316),
        styleMask: [.titled, .closable], backing: .buffered, defer: false)

    init(options: LaunchOptions) {
        super.init()
        window.title = "Morph"
        window.delegate = self
        window.isReleasedWhenClosed = false
        window.isOpaque = true
        window.alphaValue = 1
        window.backgroundColor = .windowBackgroundColor
        guard let content = window.contentView else { return }
        content.wantsLayer = true
        content.layer?.backgroundColor = NSColor.windowBackgroundColor.withAlphaComponent(1).cgColor
        let icon = NSImageView(frame: NSRect(x: 24, y: 248, width: 48, height: 48))
        icon.image = NSApplication.shared.applicationIconImage
        let title = NSTextField(labelWithString: "Start Morph")
        title.font = .boldSystemFont(ofSize: 20)
        title.frame = NSRect(x: 88, y: 272, width: 360, height: 25)
        let subtitle = NSTextField(labelWithString: "Choose a configuration and workspace.")
        subtitle.textColor = .secondaryLabelColor
        subtitle.frame = NSRect(x: 88, y: 249, width: 376, height: 20)
        let fields = options.view()
        fields.frame.origin = NSPoint(x: 24, y: 78)
        let cancel = NSButton(title: "Cancel", target: self, action: #selector(cancelLaunch(_:)))
        cancel.frame = NSRect(x: 250, y: 22, width: 102, height: 32)
        cancel.bezelStyle = .rounded
        cancel.keyEquivalent = "\u{1b}"
        let launch = NSButton(title: "Launch", target: self, action: #selector(launch(_:)))
        launch.frame = NSRect(x: 360, y: 22, width: 104, height: 32)
        launch.bezelStyle = .rounded
        launch.keyEquivalent = "\r"
        for child in [icon, title, subtitle, fields, cancel, launch] {
            content.addSubview(child)
        }
        window.center()
    }

    @objc func launch(_ sender: Any?) {
        NSApplication.shared.stopModal(withCode: .OK)
    }

    @objc func cancelLaunch(_ sender: Any?) {
        NSApplication.shared.stopModal(withCode: .cancel)
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        NSApplication.shared.stopModal(withCode: .cancel)
        return true
    }
}

let app = NSApplication.shared
app.setActivationPolicy(.regular)
app.finishLaunching()
app.activate(ignoringOtherApps: true)
let options = LaunchOptions()
let launcherWindow = LaunchWindow(options: options)
launcherWindow.window.makeKeyAndOrderFront(nil)

while app.runModal(for: launcherWindow.window) == .OK {
    guard options.configURLs.indices.contains(options.configs.indexOfSelectedItem) else {
        showError("Choose a .toml configuration file first.")
        continue
    }
    let config = options.configURLs[options.configs.indexOfSelectedItem]
    var isDirectory: ObjCBool = false
    guard FileManager.default.isReadableFile(atPath: config.path) else {
        showError("The selected configuration is no longer readable.")
        continue
    }
    guard FileManager.default.fileExists(atPath: options.directory.path, isDirectory: &isDirectory), isDirectory.boolValue else {
        showError("The workspace does not exist. Choose an existing folder.")
        continue
    }
    guard let launcher = Bundle.main.url(forResource: "launch-morph", withExtension: "sh") else {
        showError("The bundled launch script is missing.")
        break
    }
    let command = "cd -- " + shellQuote(options.directory.path) + " && exec " + shellQuote(launcher.path)
        + " -c " + shellQuote(config.path) + " -w " + shellQuote(options.directory.path)
    let identifiers = ["net.kovidgoyal.kitty", "com.googlecode.iterm2", "com.mitchellh.ghostty"]
    guard let terminal = identifiers.compactMap({ id in
        NSWorkspace.shared.urlForApplication(withBundleIdentifier: id).map { (id, $0) }
    }).first else {
        showError("Install Kitty, iTerm2, or Ghostty, then open Morph again.")
        break
    }
    do {
        switch terminal.0 {
        case "net.kovidgoyal.kitty":
            guard let configURL = Bundle.main.url(forResource: "macos-kitty", withExtension: "conf") else {
                throw NSError(domain: "MorphLauncher", code: 1,
                    userInfo: [NSLocalizedDescriptionKey: "The bundled Kitty configuration is missing."])
            }
            let settings = try String(contentsOf: configURL, encoding: .utf8)
            var arguments = ["open", "-n", "-a", terminal.1.path, "--args", "--session", "none", "--title", "Morph"]
            for line in settings.split(separator: "\n") {
                let fields = line.split(maxSplits: 1, whereSeparator: { $0.isWhitespace })
                if fields.count == 2 && !fields[0].hasPrefix("#") {
                    arguments += ["--override", String(fields[0]) + "=" + String(fields[1])]
                }
            }
            arguments += ["--directory", options.directory.path, "/bin/zsh", "-lic", command]
            try run(arguments)
        case "com.googlecode.iterm2":
            let script = """
            on run argv
                tell application id "com.googlecode.iterm2"
                    create window with default profile command (item 1 of argv)
                    activate
                end tell
            end run
            """
            try run(["osascript", "-e", script, "/bin/zsh -lic " + shellQuote(command)])
        default:
            try run(["open", "-n", "-a", terminal.1.path, "--args",
                "--working-directory=" + options.directory.path, "-e", "/bin/zsh", "-lic", command])
        }
        break
    } catch {
        showError(error.localizedDescription)
    }
}
