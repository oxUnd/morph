import AppKit

struct WebServiceStatus: Equatable {
    enum State { case checking, missing, stopped, starting, stopping, running, external, unhealthy, failed }

    enum Operation: String { case start, stop, status }

    var state: State
    var address: URL?
    var processes: [String: Int32] = [:]
    var ports: [String: Int] = [:]

    static func parse(_ output: Data, exitCode: Int32) -> Self {
        var processes: [String: Int32] = [:]
        var stopped = Set<String>()
        var address: URL?
        var healthy = false
        // Both morph-web and an existing ~/.morph/web/service report one component per line.
        for line in String(decoding: output, as: UTF8.self).split(whereSeparator: \.isNewline) {
            let fields = line.split(whereSeparator: \.isWhitespace)
            guard fields.count >= 2 else { continue }
            let name = String(fields[0])
            if ["fastcgi", "nginx", "canvas"].contains(name) {
                if fields[1] == "stopped" { stopped.insert(name) }
                else if let pid = Int32(fields[1]), pid > 1 { processes[name] = pid }
            } else if let url = URL(string: name), let port = url.port, (1...65535).contains(port),
                      name == "http://127.0.0.1:\(port)" {
                address = url
                healthy = fields[1] == "healthy"
            }
        }
        let state: State
        if exitCode == 0 && processes.count == 3 && healthy && stopped.isEmpty { state = .running }
        else if stopped.count == 3 && processes.isEmpty { state = .stopped }
        else if !processes.isEmpty { state = .unhealthy }
        else { state = .failed }
        return Self(state: state, address: address, processes: processes)
    }

    // Homebrew refuses to start over a pre-existing Web database. Only open
    // the old gateway after confirming a loopback listener and a Morph API.
    static func externalAddress(_ config: URL) -> URL? {
        guard (try? config.resourceValues(forKeys: [.isRegularFileKey]))?.isRegularFile == true,
              let file = try? FileHandle(forReadingFrom: config) else { return nil }
        defer { try? file.close() }
        guard let bytes = try? file.read(upToCount: 65536) else { return nil }
        for line in String(decoding: bytes, as: UTF8.self).split(whereSeparator: \.isNewline) {
            let fields = line.split(whereSeparator: \.isWhitespace)
            let prefix = "127.0.0.1:"
            guard fields.count == 2, fields[0] == "listen", fields[1].hasPrefix(prefix),
                  fields[1].hasSuffix(";"), let port = Int(fields[1].dropFirst(prefix.count).dropLast()),
                  (1...65535).contains(port) else { continue }
            return URL(string: "http://127.0.0.1:\(port)")
        }
        return nil
    }

    static func externalStatus(root: URL) -> Self? {
        let files = FileManager.default
        let config = root.appendingPathComponent("nginx.conf")
        guard !files.fileExists(atPath: root.appendingPathComponent("service").path),
              !files.fileExists(atPath: root.appendingPathComponent("run/homebrew.json").path),
              files.fileExists(atPath: config.path),
              files.fileExists(atPath: root.appendingPathComponent("web.db").path) else { return nil }
        guard let address = externalAddress(config),
              let (data, code) = try? captureLauncherProbe(arguments: ["--execute-probe", "/usr/bin/curl",
                  "-q", "-fsS", "--noproxy", "*", "--max-time", "2", "--max-filesize", "65536",
                  address.absoluteString + "/api/health"], environment: [:], timeout: 3),
              code == 0, let health = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              health["status"] as? String == "ok", health["setup_required"] is Bool else {
            return Self(state: .external)
        }
        return Self(state: .external, address: address)
    }

    static func check(root: URL, environment: [String: String], operation: Operation,
                      input: Data? = nil) throws -> Self {
        if let external = externalStatus(root: root) { return external }
        guard let path = webController(root: root, environment: environment) else {
            return Self(state: .missing)
        }
        var arguments = ["--execute-probe", path, operation.rawValue]
        if operation == .start && input != nil { arguments.append("--credentials-stdin") }
        let (output, code) = try captureLauncherProbe(arguments: arguments, environment: environment,
            timeout: operation == .stop ? 100 : operation == .start ? 60 : 10, input: input)
        if operation == .stop || (operation == .start && code != 0) {
            return try check(root: root, environment: environment, operation: .status)
        }
        var result = parse(output, exitCode: code)
        // Older installations only print the HTTP address. Read actual listeners by PID.
        for name in ["fastcgi", "canvas"] {
            guard let pid = result.processes[name],
                  let (data, _) = try? captureLauncherProbe(
                    arguments: ["--execute-probe", "/usr/sbin/lsof", "-nP", "-a", "-p", String(pid),
                                "-iTCP", "-sTCP:LISTEN", "-Fn"],
                    environment: environment, timeout: 2) else { continue }
            for line in String(decoding: data, as: UTF8.self).split(whereSeparator: \.isNewline)
                where line.hasPrefix("n127.0.0.1:") {
                result.ports[name] = Int(line.dropFirst("n127.0.0.1:".count))
            }
        }
        return result
    }
}

private final class ServiceHoverView: NSView {
    var onHover: ((Bool) -> Void)?
    private var tracking: NSTrackingArea?

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let tracking { removeTrackingArea(tracking) }
        let options: NSTrackingArea.Options = [.activeAlways, .inVisibleRect, .enabledDuringMouseDrag,
                                              .mouseEnteredAndExited]
        let area = NSTrackingArea(rect: .zero, options: options, owner: self, userInfo: nil)
        addTrackingArea(area)
        tracking = area
    }

    override func mouseEntered(with event: NSEvent) { onHover?(true) }
    override func mouseExited(with event: NSEvent) { onHover?(false) }
}

final class WebServicePanel: NSObject {
    let view = NSStackView()
    let action = NSButton(title: "Start Web", target: nil, action: nil)
    let indicator = NSButton()
    let stop = NSButton(title: "Stop Web", target: nil, action: nil)
    let log = NSButton(title: "View Log", target: nil, action: nil)
    let editConfig = NSButton(title: "Edit Config…", target: nil, action: nil)
    let configPath = NSTextField(wrappingLabelWithString: "")
    var configURL: URL { root.appendingPathComponent("config.toml") }
    let refresh = NSButton()
    let stateLabel = NSTextField(labelWithString: "Checking…")
    let address = NSTextField(labelWithString: "")
    let fastcgi = NSTextField(labelWithString: "")
    let canvas = NSTextField(labelWithString: "")
    let nginx = NSTextField(labelWithString: "")
    let detail = NSTextField(wrappingLabelWithString: "")
    let root: URL
    let popover = NSPopover()
    private let panel = NSStackView()
    var environment: [String: String]?
    var onStart: (() -> Void)?
    var onInstall: (() -> Void)?
    var onEditConfiguration: (() -> Void)?
    var showingSetup = true { didSet { updateButtons() } }
    var startAllowed = true { didSet { updateButtons() } }
    private(set) var status = WebServiceStatus(state: .checking)
    private var timer: Timer?
    private var checking = false
    private var queued: (WebServiceStatus.Operation, Data?)?
    var onStateChanged: ((WebServiceStatus.State) -> Void)?
    private var lastFailure: String?
    private var dismiss: DispatchWorkItem?
    private var pinned = false
    private var logURL: URL {
        root.appendingPathComponent(status.state == .external ? "fastcgi.log" : "log/fastcgi.log")
    }

    init(root: URL = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent(".morph/web")) {
        self.root = root
        super.init()
        action.target = self
        action.action = #selector(performAction)
        action.image = NSImage(systemSymbolName: "globe", accessibilityDescription: nil)
        action.imagePosition = .imageLeading
        action.imageScaling = .scaleProportionallyDown
        action.widthAnchor.constraint(greaterThanOrEqualToConstant: 136).isActive = true
        stop.target = self
        stop.action = #selector(confirmStop)
        indicator.imageScaling = .scaleProportionallyDown
        indicator.isBordered = false
        indicator.target = self
        indicator.action = #selector(showDetails)
        let hitArea = ServiceHoverView()
        hitArea.addSubview(indicator)
        indicator.frame = NSRect(x: 0, y: 0, width: 24, height: 24)
        hitArea.widthAnchor.constraint(equalToConstant: 24).isActive = true
        hitArea.heightAnchor.constraint(equalToConstant: 24).isActive = true
        hitArea.onHover = { [weak self] inside in self?.hover(inside) }
        view.orientation = .horizontal
        view.alignment = .centerY
        view.spacing = 4
        view.clipsToBounds = false
        for control in [action, hitArea] { view.addArrangedSubview(control) }
        buildPopover()
        render(status)
    }

    private func buildPopover() {
        let width: CGFloat = 346
        let content = ServiceHoverView(frame: NSRect(x: 0, y: 0, width: width + 36, height: 300))
        content.onHover = { [weak self] inside in self?.hover(inside) }
        let controller = NSViewController()
        controller.view = content
        popover.contentViewController = controller
        popover.behavior = .transient
        popover.animates = false
        let title = NSTextField(labelWithString: "Web Service")
        title.font = .systemFont(ofSize: 15, weight: .semibold)
        stateLabel.font = .systemFont(ofSize: 12, weight: .medium)
        refresh.image = NSImage(systemSymbolName: "arrow.clockwise", accessibilityDescription: "Refresh status")
        refresh.isBordered = false
        refresh.toolTip = "Refresh status"
        refresh.setAccessibilityLabel("Refresh service status")
        refresh.target = self
        refresh.action = #selector(checkAgain)
        let header = NSStackView(views: [title, NSView(), stateLabel, refresh])
        header.alignment = .centerY
        let rows = [("Web address", address), ("FastCGI", fastcgi), ("Nginx", nginx), ("Canvas relay", canvas)]
        let grid = NSGridView(views: rows.map { name, value -> [NSView] in
            let label = NSTextField(labelWithString: name)
            label.textColor = .secondaryLabelColor
            label.font = .systemFont(ofSize: 12)
            value.setAccessibilityLabel(name)
            value.isSelectable = true
            value.font = .monospacedSystemFont(ofSize: 12, weight: .regular)
            return [label, value]
        })
        grid.columnSpacing = 12
        grid.rowSpacing = 8
        grid.column(at: 0).width = 84
        grid.column(at: 1).xPlacement = .fill
        grid.rowAlignment = .firstBaseline
        detail.font = .systemFont(ofSize: 12)
        detail.preferredMaxLayoutWidth = width
        detail.isSelectable = true
        let divider = NSBox()
        divider.boxType = .separator
        let configTitle = NSTextField(labelWithString: "Web configuration")
        configTitle.font = .systemFont(ofSize: 12, weight: .semibold)
        configPath.stringValue = configURL.path
        configPath.toolTip = configURL.path
        configPath.font = .monospacedSystemFont(ofSize: 11, weight: .regular)
        configPath.preferredMaxLayoutWidth = width
        configPath.lineBreakMode = .byCharWrapping
        configPath.isSelectable = true
        configPath.setAccessibilityLabel("Web configuration path")
        editConfig.target = self
        editConfig.action = #selector(editWebConfiguration)
        editConfig.toolTip = configURL.path
        editConfig.setAccessibilityLabel("Edit Web configuration")
        log.target = self
        log.action = #selector(openLog)
        let footer = NSStackView(views: [editConfig, log, NSView(), stop])
        footer.alignment = .centerY
        panel.orientation = .vertical
        panel.alignment = .leading
        panel.spacing = 12
        panel.edgeInsets = NSEdgeInsets(top: 16, left: 18, bottom: 15, right: 18)
        for element in [header, grid, detail, divider, configTitle, configPath, footer] {
            panel.addArrangedSubview(element)
            element.widthAnchor.constraint(equalToConstant: width).isActive = true
        }
        panel.setCustomSpacing(5, after: configTitle)
        panel.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(panel)
        NSLayoutConstraint.activate([
            panel.topAnchor.constraint(equalTo: content.topAnchor),
            panel.leadingAnchor.constraint(equalTo: content.leadingAnchor)
        ])
    }

    private func hover(_ inside: Bool) {
        dismiss?.cancel()
        if inside {
            if !popover.isShown { showDetails(nil) }
        } else if !pinned {
            let work = DispatchWorkItem { [weak self] in self?.popover.close() }
            dismiss = work
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.35, execute: work)
        }
    }

    @objc func showDetails(_ sender: Any?) {
        dismiss?.cancel()
        guard indicator.window?.isVisible == true else { return }
        if popover.isShown && pinned && sender != nil {
            pinned = false
            popover.close()
            return
        }
        pinned = sender != nil
        if !popover.isShown {
            popover.show(relativeTo: indicator.bounds, of: indicator, preferredEdge: .minY)
        }
    }

    func setVisible(_ visible: Bool, environment: [String: String]? = nil) {
        timer?.invalidate()
        timer = nil
        self.environment = environment
        guard visible else { popover.close(); return }
        run(.status)
        timer = Timer.scheduledTimer(withTimeInterval: 5, repeats: true) { [weak self] _ in
            self?.run(.status)
        }
    }

    @objc func checkAgain() {
        lastFailure = nil
        run(.status)
    }

    func run(_ operation: WebServiceStatus.Operation, input: Data? = nil) {
        // A click during a periodic check must survive the in-flight result.
        if checking {
            if operation != .status && ![.starting, .stopping].contains(status.state) {
                queued = (operation, input)
            }
            return
        }
        checking = true
        refresh.isEnabled = false
        if operation != .status {
            lastFailure = nil
            var pending = status
            pending.state = operation == .start ? .starting : .stopping
            render(pending)
        }
        let values = environment ?? ProcessInfo.processInfo.environment
        let root = self.root
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let result = (try? WebServiceStatus.check(root: root, environment: values,
                                                      operation: operation, input: input))
                ?? WebServiceStatus(state: .failed)
            DispatchQueue.main.async { [weak self] in
                guard let self = self else { return }
                self.checking = false
                self.refresh.isEnabled = true
                if let (command, packet) = self.queued {
                    self.queued = nil
                    let canStart = command == .start && result.state == .stopped
                    let canStop = command == .stop && result.processes == self.status.processes
                    if canStart || canStop {
                        self.run(command, input: packet)
                        return
                    }
                }
                if operation != .status {
                    let success = operation == .start ? result.state == .running : result.state == .stopped
                    self.lastFailure = success ? nil : "Could not \(operation.rawValue) the service. Check the log and refresh."
                }
                if operation == .status && result.state != self.status.state { self.lastFailure = nil }
                let previous = self.status.state
                self.render(result)
                if result.state != previous { self.onStateChanged?(result.state) }
                if operation != .status && self.lastFailure != nil { self.showDetails(self) }
            }
        }
    }

    private func updateButtons() {
        view.isHidden = showingSetup && status.state == .missing
        action.isEnabled = [.running, .external, .unhealthy, .failed].contains(status.state) ||
            (status.state == .missing && startAllowed) ||
            (status.state == .stopped && startAllowed)
        stop.isHidden = status.processes.isEmpty
        stop.isEnabled = [.running, .unhealthy].contains(status.state)
    }

    private func render(_ result: WebServiceStatus) {
        status = result
        let appearance: (String, NSColor, String)
        switch result.state {
        case .checking: appearance = ("Checking…", .secondaryLabelColor, "Checking local processes and the Web API.")
        case .starting: appearance = ("Starting…", .systemOrange, "Waiting for the Web API and Canvas relay.")
        case .stopping: appearance = ("Stopping…", .systemOrange, "Waiting for the service to shut down.")
        case .running: appearance = ("Running", .systemGreen, "Closing Morph leaves the service running.")
        case .external:
            appearance = ("Managed separately", result.address == nil ? .systemOrange : .systemGreen,
                          "Use the original service script to start or stop this Web installation.")
        case .stopped: appearance = ("Stopped", .secondaryLabelColor, "Start Web automatically finds free local ports.")
        case .unhealthy: appearance = ("Unhealthy", .systemOrange, "Check the log before restarting the service.")
        case .failed: appearance = ("Check failed", .systemRed, "Could not check the service. Refresh or inspect the log.")
        case .missing: appearance = ("Not installed", .secondaryLabelColor, "Choose Set Up Web to install Morph Web with Homebrew.")
        }
        stateLabel.stringValue = appearance.0
        stateLabel.textColor = appearance.1
        let symbol: String
        switch result.state {
        case .stopped, .missing: symbol = "circle"
        case .checking, .starting, .stopping: symbol = "clock.fill"
        case .unhealthy, .failed: symbol = "exclamationmark.circle.fill"
        case .running: symbol = "circle.fill"
        case .external: symbol = result.address == nil ? "exclamationmark.circle.fill" : "circle.fill"
        }
        indicator.image = NSImage(systemSymbolName: lastFailure == nil ? symbol : "exclamationmark.circle.fill",
                                  accessibilityDescription: "Web status")
        indicator.contentTintColor = lastFailure == nil ? appearance.1 : .systemRed
        let statusDescription = lastFailure ?? appearance.0
        indicator.setAccessibilityLabel("Web service: " + statusDescription + ". Show details")
        detail.stringValue = lastFailure ?? appearance.2
        detail.textColor = lastFailure == nil ? .secondaryLabelColor : .systemRed
        address.stringValue = result.state == .stopped ? "—" : result.address?.absoluteString ?? "—"
        for (name, field) in [("fastcgi", fastcgi), ("nginx", nginx), ("canvas", canvas)] {
            guard let pid = result.processes[name] else {
                field.stringValue = [.unhealthy, .stopped].contains(result.state) ? "Stopped" : "—"
                continue
            }
            let port = name == "nginx" ? result.address?.port : result.ports[name]
            let socket = name == "fastcgi" && FileManager.default.fileExists(
                atPath: root.appendingPathComponent("run/fastcgi.sock").path)
            let transport = port.map { "  ·  Port \($0)" } ?? (socket ? "  ·  Unix socket" : "")
            field.stringValue = "PID \(pid)" + transport
        }
        log.toolTip = logURL.path
        log.isEnabled = FileManager.default.isReadableFile(atPath: logURL.path)
        switch result.state {
        case .running: action.title = "Open Web"
        case .external: action.title = result.address == nil ? "Check Web" : "Open Web"
        case .starting: action.title = "Starting Web…"
        case .stopping: action.title = "Stopping Web…"
        case .missing: action.title = "Set Up Web…"
        case .failed, .unhealthy: action.title = "Check Web"
        default: action.title = "Start Web"
        }
        updateButtons()
        let size = panel.fittingSize
        popover.contentSize = NSSize(width: ceil(size.width), height: ceil(size.height))
    }

    @objc func editWebConfiguration() {
        popover.close()
        onEditConfiguration?()
    }

    @objc func performAction() {
        switch status.state {
        case .stopped: onStart?()
        case .running, .external:
            if let url = status.address { NSWorkspace.shared.open(url) }
            else { showDetails(self) }
        case .failed, .unhealthy:
            showDetails(self)
        case .missing:
            popover.close()
            onInstall?()
        default: break
        }
    }

    @objc func confirmStop() {
        guard let window = view.window, !status.processes.isEmpty else { return }
        popover.close()
        let observed = status.processes
        let alert = NSAlert()
        alert.messageText = "Stop Web service?"
        alert.informativeText = "Active requests will be interrupted and browser sessions will disconnect."
        alert.addButton(withTitle: "Cancel")
        alert.addButton(withTitle: "Stop Web").hasDestructiveAction = true
        alert.beginSheetModal(for: window) { [weak self] response in
            guard let self, response == .alertSecondButtonReturn, self.status.processes == observed else { return }
            self.run(.stop)
        }
    }

    @objc func openLog() {
        guard let editor = NSWorkspace.shared.urlForApplication(withBundleIdentifier: "com.apple.TextEdit") else {
            NSWorkspace.shared.activateFileViewerSelecting([logURL])
            return
        }
        NSWorkspace.shared.open([logURL], withApplicationAt: editor, configuration: .init()) { _, error in
            if let error = error { DispatchQueue.main.async { NSApp.presentError(error) } }
        }
    }
}
