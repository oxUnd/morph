import AppKit

enum MorphPackage: String, CaseIterable {
    case cli = "morph"
    case web = "morph-fastcgi"

    var formula: String { "oxund/morph/" + rawValue }
    var executable: String { self == .cli ? "morph" : "morph-web" }

    // Only read the top-level release declaration. Never evaluate downloaded Ruby.
    static func release(in source: String) -> String? {
        let header = source.components(separatedBy: "\n  resource ").first ?? ""
        for pattern in [#"(?m)^  version "([0-9]+(?:\.[0-9]+)+)"$"#,
                        #"(?m)^  url "https://github.com/oxUnd/morph/archive/refs/tags/v([0-9]+(?:\.[0-9]+)+)\.tar\.gz"$"#] {
            guard let regex = try? NSRegularExpression(pattern: pattern),
                  let match = regex.firstMatch(in: header, range: NSRange(header.startIndex..., in: header)),
                  let range = Range(match.range(at: 1), in: header) else { continue }
            return String(header[range])
        }
        return nil
    }
}

struct PackageVersion {
    let package: MorphPackage
    let installed: String?
    let latest: String?
    let local: Bool
    let linkConflict: Bool
    var outdated: Bool {
        guard let installed, let latest else { return false }
        return installed.compare(latest, options: .numeric) == .orderedAscending
    }
}

struct HomebrewUpdates {
    let environment: [String: String]
    let webRoot: URL

    private func run(_ path: String, _ arguments: [String], timeout: Double) throws -> String {
        let (output, code) = try captureLauncherProbe(arguments: ["--execute-probe", path] + arguments,
            environment: environment, timeout: timeout)
        guard code == 0 else {
            throw LauncherFailure(message: "Homebrew could not finish. Check your connection and Homebrew setup.")
        }
        return String(decoding: output, as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines)
    }

    private func brewPath() throws -> String {
        guard let brew = launcherExecutable("brew", environment: environment) else {
            throw LauncherFailure(message: "Install Homebrew to manage Morph packages.")
        }
        return brew
    }

    func localVersion(_ package: MorphPackage, prefix: URL, latest: String?) -> PackageVersion {
        let keg = prefix.appendingPathComponent("opt/" + package.rawValue).resolvingSymlinksInPath()
        let receipt = try? Data(contentsOf: keg.appendingPathComponent("INSTALL_RECEIPT.json"))
        let info = receipt.flatMap { try? JSONSerialization.jsonObject(with: $0) as? [String: Any] }
        let source = info?["source"] as? [String: Any]
        let installed = source?["tap"] as? String == "oxund/morph" ? keg.lastPathComponent : nil
        let commands = Set([package.rawValue, package.executable])
        let path = package == .cli ? morphExecutable(environment: environment)
            : launcherExecutable("morph-web", configured: webRoot.appendingPathComponent("service").path,
                                 environment: environment)
        func belongsToPackage(_ url: URL) -> Bool {
            installed != nil && url.resolvingSymlinksInPath().path.hasPrefix(keg.path + "/")
        }
        let local = path.map { !belongsToPackage(URL(fileURLWithPath: $0)) } ?? false
        let conflict = commands.contains { name in
            let command = prefix.appendingPathComponent("bin/" + name)
            return FileManager.default.fileExists(atPath: command.path) && !belongsToPackage(command)
        }
        return PackageVersion(package: package, installed: installed, latest: latest,
                              local: local, linkConflict: conflict)
    }

    func check() throws -> [PackageVersion] {
        let prefix = URL(fileURLWithPath: try run(brewPath(), ["--prefix"], timeout: 10))
        return MorphPackage.allCases.map { package in
            let url = "https://raw.githubusercontent.com/oxUnd/homebrew-morph/main/Formula/\(package.rawValue).rb"
            let source = try? run("/usr/bin/curl", ["-q", "-fsS", "--max-time", "8", "--retry", "1",
                "--retry-delay", "1", "--max-filesize", "131072", url], timeout: 19)
            return localVersion(package, prefix: prefix, latest: source.flatMap(MorphPackage.release))
        }
    }

    func upgrade(_ item: PackageVersion) throws {
        let brew = try brewPath()
        let prefix = URL(fileURLWithPath: try run(brew, ["--prefix"], timeout: 10))
        let current = localVersion(item.package, prefix: prefix, latest: item.latest)
        guard current.outdated, !current.linkConflict, current.installed == item.installed else {
            throw LauncherFailure(message: "The installation changed. Check again before updating.")
        }
        if item.package == .web && !current.local {
            let service = try WebServiceStatus.check(root: webRoot, environment: environment, operation: .status)
            guard service.state == .stopped else {
                throw LauncherFailure(message: "Stop Web from the status symbol before updating FastCGI.")
            }
        }
        _ = try run(brew, ["update"], timeout: 300)
        _ = try run(brew, ["upgrade", "--formula", item.package.formula], timeout: 1800)
        let result = localVersion(item.package, prefix: prefix, latest: item.latest)
        guard result.installed != nil, !result.outdated else {
            throw LauncherFailure(message: "The new version was not installed. Check for a pinned formula and retry.")
        }
    }
}

final class UpdateSheet: NSObject {
    private let panel = NSPanel(contentRect: NSRect(x: 0, y: 0, width: 496, height: 262),
                                styleMask: [.titled], backing: .buffered, defer: false)
    private let summary = NSTextField(wrappingLabelWithString: "")
    private let retry = NSButton(title: "Check Again", target: nil, action: nil)
    private let done = NSButton(title: "Done", target: nil, action: nil)
    private let spinner = NSProgressIndicator()
    private let service: HomebrewUpdates
    private var rows: [(installed: NSTextField, latest: NSTextField,
                        status: NSTextField, action: NSButton)] = []
    private var versions: [PackageVersion] = []
    private(set) var upgrading = false
    var onUpgrade: (() -> Void)?

    init(service: HomebrewUpdates) {
        self.service = service
        super.init()
        let title = NSTextField(labelWithString: "Homebrew Updates")
        title.font = .systemFont(ofSize: 17, weight: .semibold)
        func label(_ text: String) -> NSTextField {
            let field = NSTextField(labelWithString: text)
            field.font = .systemFont(ofSize: 12)
            field.textColor = .secondaryLabelColor
            return field
        }
        let grid = NSGridView(views: [[label("Package"), label("Installed"), label("Latest"), label("Status")]])
        grid.columnSpacing = 10
        grid.rowSpacing = 12
        for (index, package) in MorphPackage.allCases.enumerated() {
            let name = NSTextField(labelWithString: package.rawValue)
            name.font = .systemFont(ofSize: 13, weight: .medium)
            let state = label("Checking…")
            let button = NSButton(title: "Update…", target: self, action: #selector(confirm(_:)))
            button.isHidden = true
            button.tag = index
            button.controlSize = .small
            let installed = NSTextField(labelWithString: "—")
            let latest = NSTextField(labelWithString: "—")
            rows.append((installed, latest, state, button))
            grid.addRow(with: [name, installed, latest, NSStackView(views: [state, button])])
        }
        for (index, width) in [132, 78, 78, 130].enumerated() {
            grid.column(at: index).width = CGFloat(width)
        }
        grid.column(at: 3).xPlacement = .trailing
        grid.yPlacement = .center
        summary.font = .systemFont(ofSize: 12)
        summary.preferredMaxLayoutWidth = 448
        summary.heightAnchor.constraint(equalToConstant: 48).isActive = true
        spinner.style = .spinning
        spinner.controlSize = .small
        spinner.isDisplayedWhenStopped = false
        done.keyEquivalent = "\r"
        done.target = self
        done.action = #selector(close)
        retry.target = self
        retry.action = #selector(check)
        let header = NSStackView(views: [title, NSView(), spinner])
        let footer = NSStackView(views: [retry, NSView(), done])
        let stack = NSStackView(views: [header, grid, summary, footer])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 14
        for view in [header, summary, footer] { view.widthAnchor.constraint(equalToConstant: 448).isActive = true }
        stack.edgeInsets = NSEdgeInsets(top: 22, left: 24, bottom: 20, right: 24)
        panel.contentView = stack
        panel.setContentSize(stack.fittingSize)
    }

    func show(in window: NSWindow) {
        window.beginSheet(panel)
        check()
    }

    @objc private func close() {
        if !upgrading { panel.sheetParent?.endSheet(panel) }
    }

    private func busy(_ message: String, item: PackageVersion?) {
        summary.stringValue = message
        summary.textColor = .secondaryLabelColor
        for row in rows {
            row.action.isHidden = true
            row.status.isHidden = false
            row.status.stringValue = item?.package == MorphPackage.allCases[row.action.tag] ? "Updating…" : "Checking…"
        }
        done.isEnabled = !upgrading
        retry.isEnabled = false
        spinner.startAnimation(nil)
    }

    @objc private func check() { refresh(updating: nil) }

    private func refresh(updating item: PackageVersion?) {
        upgrading = item != nil
        busy(item.map { "Updating \($0.package.rawValue)… This can take several minutes." }
             ?? "Checking the Morph Homebrew tap…", item: item)
        let service = self.service
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let result = Result {
                if let item { try service.upgrade(item) }
                return try service.check()
            }
            DispatchQueue.main.async {
                guard let self else { return }
                self.upgrading = false
                self.retry.isEnabled = true
                self.done.isEnabled = true
                self.spinner.stopAnimation(nil)
                switch result {
                case .failure(let error):
                    for row in self.rows { row.status.stringValue = "—" }
                    self.summary.textColor = .systemRed
                    self.summary.stringValue = error.localizedDescription
                case .success(let versions):
                    self.display(versions)
                    if item != nil { self.onUpgrade?() }
                }
            }
        }
    }

    private func display(_ versions: [PackageVersion]) {
        self.versions = versions
        for (row, item) in zip(rows, versions) {
            row.installed.stringValue = item.installed ?? "—"
            row.latest.stringValue = item.latest ?? "—"
            let canUpgrade = item.outdated && !item.linkConflict
            row.action.isHidden = !canUpgrade
            row.status.isHidden = canUpgrade
            if item.latest == nil { row.status.stringValue = "Unavailable" }
            else if item.installed == nil { row.status.stringValue = "Not installed" }
            else if !item.outdated { row.status.stringValue = "Up to date" }
            else { row.status.stringValue = "Local build" }
        }
        var notes: [String] = []
        if versions.contains(where: { $0.latest == nil }) { notes.append("Could not check GitHub. Try again.") }
        let local = versions.filter(\.local).map { $0.package == .cli ? "Terminal" : "Web" }
        if !local.isEmpty {
            let subject = local.joined(separator: " and ")
            notes.append(subject + (local.count == 1 ? " uses a local build." : " use local builds."))
        }
        let blocked = versions.filter { $0.linkConflict && $0.outdated }.map { $0.package.rawValue }
        if !blocked.isEmpty {
            notes.append("Update disabled to protect the local " + blocked.joined(separator: " and ") + " command.")
        } else if !local.isEmpty {
            notes.append("Homebrew updates leave local builds unchanged.")
        }
        summary.stringValue = notes.isEmpty ? "Only the selected package and its dependencies will be updated."
            : notes.joined(separator: " ")
    }

    @objc private func confirm(_ sender: NSButton) {
        guard versions.indices.contains(sender.tag), !sender.isHidden, !upgrading else { return }
        let item = versions[sender.tag]
        let alert = NSAlert()
        alert.messageText = "Update \(item.package.rawValue) with Homebrew?"
        alert.informativeText = "This refreshes Homebrew and upgrades the selected package and required dependencies. Local builds stay unchanged."
        alert.addButton(withTitle: "Update")
        alert.addButton(withTitle: "Cancel")
        alert.beginSheetModal(for: panel) { [weak self] response in
            if response == .alertFirstButtonReturn { self?.refresh(updating: item) }
        }
    }
}
