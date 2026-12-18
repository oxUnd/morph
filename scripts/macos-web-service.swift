import AppKit

struct WebServiceStatus: Equatable {
    enum State { case checking, missing, stopped, starting, running, unhealthy, failed }

    let state: State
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

    static func check(root: URL, environment: [String: String], start: Bool) throws -> Self {
        let local = root.appendingPathComponent("service")
        guard let path = launcherExecutable("morph-web", configured: local.path, environment: environment) else {
            return Self(state: .missing)
        }
        let (output, code) = try captureLauncherProbe(
            arguments: ["--execute-probe", path, start ? "start" : "status"],
            environment: environment, timeout: start ? 60 : 10)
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

final class WebServicePanel: NSObject {
    let view = NSView()
    let action = NSButton(title: "Start Service", target: nil, action: nil)
    let log = NSButton(title: "View Log", target: nil, action: nil)
    let refresh = NSButton()
    let stateLabel = NSTextField(labelWithString: "Checking…")
    let address = NSTextField(labelWithString: "")
    let fastcgi = NSTextField(labelWithString: "")
    let canvas = NSTextField(labelWithString: "")
    let nginx = NSTextField(labelWithString: "")
    let detail = NSTextField(wrappingLabelWithString: "")
    let root: URL
    var environment: [String: String]?
    private(set) var status = WebServiceStatus(state: .checking)
    private var timer: Timer?
    private var checking = false
    private var startFailed = false
    private let installCommand = "brew install oxund/morph/morph-fastcgi"
    private var logURL: URL { root.appendingPathComponent("log/fastcgi.log") }

    init(root: URL = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent(".morph/web")) {
        self.root = root
        super.init()
        let title = NSTextField(labelWithString: "FastCGI Server")
        title.font = .systemFont(ofSize: 19, weight: .semibold)
        stateLabel.font = .systemFont(ofSize: 13, weight: .medium)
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
            value.setAccessibilityLabel(name)
            value.isSelectable = true
            value.font = .monospacedSystemFont(ofSize: 13, weight: .regular)
            return [label, value]
        })
        grid.columnSpacing = 20
        grid.rowSpacing = 15
        grid.column(at: 0).width = 100
        grid.column(at: 1).xPlacement = .fill
        grid.rowAlignment = .firstBaseline
        let box = NSBox()
        box.titlePosition = .noTitle
        box.contentViewMargins = NSSize(width: 16, height: 16)
        box.contentView = grid
        detail.textColor = .secondaryLabelColor
        detail.font = .systemFont(ofSize: 12)
        detail.preferredMaxLayoutWidth = 512
        detail.isSelectable = true
        log.target = self
        log.action = #selector(openLog)
        log.toolTip = logURL.path
        action.target = self
        action.action = #selector(performAction)
        action.widthAnchor.constraint(greaterThanOrEqualToConstant: 112).isActive = true
        let buttons = NSStackView(views: [log, NSView(), action])
        buttons.clipsToBounds = false
        for element in [header, box, detail, buttons] {
            view.addSubview(element)
            element.translatesAutoresizingMaskIntoConstraints = false
            element.leadingAnchor.constraint(equalTo: view.leadingAnchor).isActive = true
            element.trailingAnchor.constraint(equalTo: view.trailingAnchor).isActive = true
        }
        NSLayoutConstraint.activate([
            header.topAnchor.constraint(equalTo: view.topAnchor),
            box.topAnchor.constraint(equalTo: header.bottomAnchor, constant: 18),
            box.heightAnchor.constraint(equalToConstant: 158),
            detail.topAnchor.constraint(equalTo: box.bottomAnchor, constant: 14),
            buttons.bottomAnchor.constraint(equalTo: view.bottomAnchor)
        ])
        render(status)
    }

    func setVisible(_ visible: Bool, environment: [String: String]? = nil) {
        timer?.invalidate()
        timer = nil
        self.environment = environment
        action.keyEquivalent = visible ? "\r" : ""
        guard visible else { return }
        run(start: false)
        timer = Timer.scheduledTimer(withTimeInterval: 5, repeats: true) { [weak self] _ in
            self?.run(start: false)
        }
    }

    @objc func checkAgain() { run(start: false) }

    func run(start: Bool) {
        guard !checking else { return }
        checking = true
        refresh.isEnabled = false
        if status.state == .stopped { action.isEnabled = false }
        if start {
            startFailed = false
            render(WebServiceStatus(state: .starting))
        }
        let values = environment ?? ProcessInfo.processInfo.environment
        let root = self.root
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let result = (try? WebServiceStatus.check(root: root, environment: values, start: start))
                ?? WebServiceStatus(state: .failed)
            DispatchQueue.main.async { [weak self] in
                guard let self = self else { return }
                self.checking = false
                self.refresh.isEnabled = true
                if start { self.startFailed = result.state != .running }
                if result.state == .running { self.startFailed = false }
                self.render(result)
            }
        }
    }

    private func render(_ result: WebServiceStatus) {
        status = result
        let appearance: (String, NSColor, String)
        switch result.state {
        case .checking: appearance = ("Checking…", .secondaryLabelColor, "Checking local processes and the Web API.")
        case .starting: appearance = ("Starting…", .systemOrange, "Waiting for the Web API and Canvas relay.")
        case .running: appearance = ("Running", .systemGreen, "The service stays running when you close Morph.")
        case .stopped: appearance = ("Stopped", .secondaryLabelColor, "Start the local Web console with your Web configuration.")
        case .unhealthy: appearance = ("Unhealthy", .systemOrange, "Check the service log before restarting any processes.")
        case .failed: appearance = ("Check failed", .systemRed, "Could not check the service. Refresh or inspect the service log.")
        case .missing:
            appearance = ("Not installed", .secondaryLabelColor,
                          "Install with Homebrew, then refresh.\n" + installCommand)
        }
        stateLabel.stringValue = appearance.0
        stateLabel.textColor = appearance.1
        detail.stringValue = startFailed ? "Startup failed. Check the service log and available ports, then retry." : appearance.2
        detail.textColor = startFailed ? .systemRed : .secondaryLabelColor
        address.stringValue = result.address?.absoluteString ?? "—"
        for (name, field) in [("fastcgi", fastcgi), ("nginx", nginx), ("canvas", canvas)] {
            guard let pid = result.processes[name] else {
                field.stringValue = [.unhealthy, .stopped].contains(result.state) ? "Stopped" : "—"
                continue
            }
            let port = name == "nginx" ? result.address?.port : result.ports[name]
            let socket = name == "fastcgi" && FileManager.default.fileExists(
                atPath: root.appendingPathComponent("run/fastcgi.sock").path)
            let transport = port.map { "   ·   Port \($0)" } ?? (socket ? "   ·   Unix socket" : "")
            field.stringValue = "PID \(pid)" + transport
        }
        log.isEnabled = FileManager.default.isReadableFile(atPath: logURL.path)
        action.title = result.state == .running ? "Open Web" : result.state == .missing ? "Copy Install Command" : "Start Service"
        action.isEnabled = [.stopped, .running, .missing].contains(result.state)
    }

    @objc func performAction() {
        switch status.state {
        case .stopped: run(start: true)
        case .running:
            if let url = status.address { NSWorkspace.shared.open(url) }
        case .missing:
            NSPasteboard.general.clearContents()
            NSPasteboard.general.setString(installCommand, forType: .string)
            action.title = "Copied"
        default: break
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
