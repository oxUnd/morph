import AppKit
import Darwin

func readConfigurationText(_ url: URL) throws -> String {
    let handle = try FileHandle(forReadingFrom: url)
    defer { try? handle.close() }
    let data = try handle.read(upToCount: 8 * 1024 * 1024 + 1) ?? Data()
    guard data.count <= 8 * 1024 * 1024, let text = String(data: data, encoding: .utf8) else {
        throw LauncherFailure(message: "Configuration files must be UTF-8 text smaller than 8 MB.")
    }
    return text
}

func createInitialConfiguration(at destination: URL, template: URL) throws {
    try createInitialConfiguration(at: destination, text: readConfigurationText(template))
}

private func createInitialConfiguration(at destination: URL, text: String) throws {
    guard destination.pathExtension == "toml" else {
        throw LauncherFailure(message: "Choose a filename ending in .toml.")
    }
    let descriptor = Darwin.open(destination.path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode_t(0o600))
    guard descriptor >= 0 else {
        if errno == EEXIST {
            throw LauncherFailure(message: "This file already exists. Reopen it to review its contents before saving.")
        }
        throw LauncherFailure(message: "Could not create the configuration. Check the folder permissions and retry.")
    }
    let handle = FileHandle(fileDescriptor: descriptor, closeOnDealloc: true)
    var complete = false
    defer {
        try? handle.close()
        if !complete { unlink(destination.path) }
    }
    try handle.write(contentsOf: Data(text.utf8))
    try handle.synchronize()
    complete = true
}

func saveConfigurationText(_ text: String, at url: URL, expected: String, coordinator: NSFileCoordinator) throws {
    var coordinationError: NSError?
    var result: Result<Void, Error>?
    coordinator.coordinate(writingItemAt: url, options: .forReplacing, error: &coordinationError) { location in
        result = Result {
            guard try readConfigurationText(location) == expected else {
                throw LauncherFailure(message: "This file changed outside the editor. Close and reopen it to reload before saving.")
            }
            let attributes = try FileManager.default.attributesOfItem(atPath: location.path)
            let permissions = mode_t((attributes[.posixPermissions] as? NSNumber)?.uint16Value ?? 0o600) & 0o777
            let temporary = location.deletingLastPathComponent().appendingPathComponent(".morph-config-\(UUID().uuidString).tmp")
            let descriptor = Darwin.open(temporary.path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode_t(0o600))
            guard descriptor >= 0 else { throw LauncherFailure(message: "Could not prepare the configuration save.") }
            let handle = FileHandle(fileDescriptor: descriptor, closeOnDealloc: true)
            defer { try? handle.close(); unlink(temporary.path) }
            try handle.write(contentsOf: Data(text.utf8))
            try handle.synchronize()
            guard fchmod(descriptor, permissions) == 0,
                  try readConfigurationText(location) == expected else {
                throw LauncherFailure(message: "The configuration changed or its permissions could not be preserved. Reopen it before saving.")
            }
            guard Darwin.rename(temporary.path, location.path) == 0 else {
                throw LauncherFailure(message: "The configuration could not be saved.")
            }
        }
    }
    if let error = coordinationError { throw error }
    guard let outcome = result else { throw LauncherFailure(message: "The save was cancelled.") }
    try outcome.get()
}

final class ConfigurationEditor: NSObject, NSWindowDelegate, NSTextViewDelegate {
    enum Scope { case terminal, web }
    enum SaveIntent { case save, use, close }
    let scope: Scope
    let window: NSWindow
    let textView = NSTextView()
    let status = NSTextField(labelWithString: "")
    let saveButton = NSButton(title: "Save", target: nil, action: nil)
    let useButton = NSButton(title: "Save & Use", target: nil, action: nil)
    let url: URL
    let onSaved: (URL) -> Void
    let onClosed: () -> Void
    let inspectionEnvironment: [String: String]
    let inspectionPython: String?
    let inspectionCancellation: ShellProbeCancellation
    private var savedText: String?
    /* Match the standalone controller's first-start configuration. */
    private static let webTemplate = """
    [model.text]
    provider = "openai"
    model = "gpt-4o"
    api_base = "https://api.openai.com/v1"
    api_key_env = "OPENAI_API_KEY"

    """
    private(set) var isSaving = false
    private var coordinator: NSFileCoordinator?
    private let queue = DispatchQueue(label: "com.morph.launcher.editor", qos: .userInitiated)

    init(url: URL, text: String?, scope: Scope = .terminal,
         inspectionEnvironment: [String: String] = ProcessInfo.processInfo.environment,
         inspectionPython: String? = nil, inspectionCancellation: ShellProbeCancellation = ShellProbeCancellation(),
         onSaved: @escaping (URL) -> Void, onClosed: @escaping () -> Void) {
        self.url = url
        self.scope = scope
        self.inspectionEnvironment = inspectionEnvironment
        self.inspectionPython = inspectionPython
        self.inspectionCancellation = inspectionCancellation
        self.savedText = text
        self.onSaved = onSaved
        self.onClosed = onClosed
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 760, height: 560),
                          styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        super.init()
        window.title = scope == .web ? "Web Configuration — " + url.lastPathComponent : url.lastPathComponent
        window.representedURL = url
        window.delegate = self
        window.isReleasedWhenClosed = false
        window.isOpaque = true
        window.backgroundColor = .windowBackgroundColor
        window.contentMinSize = NSSize(width: 520, height: 320)
        guard let content = window.contentView else { return }
        let scroll = NSScrollView()
        scroll.translatesAutoresizingMaskIntoConstraints = false
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.borderType = .noBorder
        scroll.findBarPosition = .aboveContent
        content.addSubview(scroll)
        textView.isRichText = false
        textView.font = .monospacedSystemFont(ofSize: 13, weight: .regular)
        textView.textColor = .textColor
        textView.backgroundColor = .textBackgroundColor
        textView.isAutomaticQuoteSubstitutionEnabled = false
        textView.isAutomaticDashSubstitutionEnabled = false
        textView.isAutomaticTextReplacementEnabled = false
        textView.isAutomaticSpellingCorrectionEnabled = false
        textView.isContinuousSpellCheckingEnabled = false
        textView.isGrammarCheckingEnabled = false
        textView.isAutomaticLinkDetectionEnabled = false
        textView.allowsUndo = true
        textView.usesFindBar = true
        textView.textContainerInset = NSSize(width: 18, height: 16)
        textView.isVerticallyResizable = true
        textView.isHorizontallyResizable = false
        textView.maxSize = NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        textView.autoresizingMask = [.width]
        textView.textContainer?.widthTracksTextView = true
        textView.textContainer?.containerSize = NSSize(width: 760, height: CGFloat.greatestFiniteMagnitude)
        textView.frame = NSRect(x: 0, y: 0, width: 760, height: 500)
        textView.isEditable = true
        textView.string = text ?? Self.webTemplate
        textView.delegate = self
        textView.setAccessibilityLabel("Configuration TOML")
        scroll.documentView = textView
        status.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        status.textColor = .secondaryLabelColor
        status.lineBreakMode = .byTruncatingMiddle
        status.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        saveButton.target = self
        saveButton.action = #selector(saveDocument(_:))
        saveButton.bezelStyle = .rounded
        useButton.target = self
        useButton.action = #selector(saveAndUse(_:))
        useButton.bezelStyle = .rounded
        useButton.keyEquivalent = "\r"
        useButton.keyEquivalentModifierMask = [.command]
        if scope == .web {
            useButton.title = "Save & Close"
            useButton.toolTip = "Save the Web configuration and close (Cmd+Return)"
        } else {
            useButton.toolTip = "Save and use this configuration (Cmd+Return)"
        }
        let footer = NSStackView(views: [status, NSView(), saveButton, useButton])
        footer.orientation = .horizontal
        footer.alignment = .centerY
        footer.distribution = .fill
        footer.spacing = 8
        footer.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(footer)
        NSLayoutConstraint.activate([
            scroll.topAnchor.constraint(equalTo: content.topAnchor),
            scroll.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            scroll.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            scroll.bottomAnchor.constraint(equalTo: footer.topAnchor, constant: -12),
            footer.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 16),
            footer.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16),
            footer.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -12)])
        updateEditedState()
        window.initialFirstResponder = textView
        window.center()
    }

    var isEdited: Bool { textView.string != (savedText ?? Self.webTemplate) }

    func show() {
        window.makeKeyAndOrderFront(nil)
        window.makeFirstResponder(textView)
    }

    func updateEditedState() {
        window.isDocumentEdited = isEdited
        if isEdited { status.stringValue = "Unsaved changes" }
        else if savedText == nil { status.stringValue = "Save to create the Web configuration." }
        else if scope == .web { status.stringValue = "Changes take effect the next time Web starts." }
        else { status.stringValue = "Saved — edit the connection settings, then Save & Use." }
        status.toolTip = status.stringValue
    }

    func textDidChange(_ notification: Notification) {
        status.textColor = .secondaryLabelColor
        updateEditedState()
    }

    @objc func saveDocument(_ sender: Any?) { save(.save) }
    @objc func saveAndUse(_ sender: Any?) { save(.use) }

    func save(_ intent: SaveIntent, completion: ((Bool) -> Void)? = nil) {
        guard !isSaving else { completion?(false); return }
        let text = textView.string
        let expected = savedText
        let operation = NSFileCoordinator(filePresenter: nil)
        coordinator = operation
        isSaving = true
        textView.isEditable = false
        saveButton.isEnabled = false
        useButton.isEnabled = false
        window.standardWindowButton(.closeButton)?.isEnabled = false
        status.stringValue = "Saving…"
        queue.async {
            let result = Result { () -> String? in
                if let expected {
                    try saveConfigurationText(text, at: self.url, expected: expected, coordinator: operation)
                } else {
                    try FileManager.default.createDirectory(at: self.url.deletingLastPathComponent(),
                        withIntermediateDirectories: true, attributes: [.posixPermissions: 0o700])
                    try createInitialConfiguration(at: self.url, text: text)
                }
                do { _ = try inspectConfiguration(self.url, environment: self.inspectionEnvironment, python: self.inspectionPython, cancellation: self.inspectionCancellation); return nil }
                catch { return error.localizedDescription }
            }
            DispatchQueue.main.async {
                self.coordinator = nil
                self.isSaving = false
                self.textView.isEditable = true
                self.saveButton.isEnabled = true
                self.useButton.isEnabled = true
                self.window.standardWindowButton(.closeButton)?.isEnabled = true
                switch result {
                case .success(let validationError):
                    self.savedText = text
                    self.status.textColor = .secondaryLabelColor
                    self.updateEditedState()
                    self.onSaved(self.url)
                    if let error = validationError {
                        self.status.stringValue = "Saved, but not ready to use: " + error
                        self.status.toolTip = self.status.stringValue
                        self.status.textColor = .systemRed
                    }
                    if intent == .close || (intent == .use && validationError == nil && !self.isEdited) {
                        self.window.close()
                        completion?(true)
                    } else { completion?(false) }
                case .failure(let error):
                    self.status.stringValue = error.localizedDescription
                    self.status.toolTip = error.localizedDescription
                    self.status.textColor = .systemRed
                    completion?(false)
                }
            }
        }
    }

    func requestClose(completion: @escaping (Bool) -> Void) {
        guard !isSaving, window.attachedSheet == nil else { completion(false); return }
        guard isEdited else {
            window.close()
            completion(true)
            return
        }
        let alert = NSAlert()
        alert.messageText = "Save changes to “\(url.lastPathComponent)”?"
        alert.informativeText = "Your changes will be lost if you close without saving."
        alert.addButton(withTitle: "Save")
        alert.addButton(withTitle: "Cancel")
        alert.addButton(withTitle: "Don't Save")
        alert.beginSheetModal(for: window) { response in
            alert.window.orderOut(nil)
            switch response {
            case .alertFirstButtonReturn: self.save(.close, completion: completion)
            case .alertThirdButtonReturn:
                self.window.close()
                completion(true)
            default: completion(false)
            }
        }
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        requestClose { _ in }
        return false
    }

    func windowWillClose(_ notification: Notification) { onClosed() }
}
