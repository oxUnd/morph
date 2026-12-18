import Foundation
import Security
import LocalAuthentication
import Darwin

struct LauncherFailure: Error, LocalizedError {
    let message: String
    var errorDescription: String? { message }
}

struct ConfigEnvironment: Decodable, Equatable {
    let names: [String]
    let fingerprint: String
}

func launcherExecutable(_ name: String, configured: String? = nil,
                        environment: [String: String] = ProcessInfo.processInfo.environment) -> String? {
    let directories = (environment["PATH"] ?? "").split(separator: ":", omittingEmptySubsequences: false)
        .map(String.init).filter { $0.hasPrefix("/") }
    let candidates = [configured ?? ""] + (directories + ["/opt/homebrew/bin", "/usr/local/bin"]).map { $0 + "/" + name }
    return candidates.first { path in
        var directory: ObjCBool = false
        return !path.isEmpty && FileManager.default.fileExists(atPath: path, isDirectory: &directory)
            && !directory.boolValue && FileManager.default.isExecutableFile(atPath: path)
    }
}

func morphExecutable(environment: [String: String] = ProcessInfo.processInfo.environment) -> String? {
    return launcherExecutable("morph", configured: Bundle.main.object(forInfoDictionaryKey: "MorphExecutable") as? String,
                              environment: environment)
}

func webController(root: URL, environment: [String: String]) -> String? {
    launcherExecutable("morph-web", configured: root.appendingPathComponent("service").path,
                       environment: environment)
}

func launcherPythonExecutable(environment: [String: String] = ProcessInfo.processInfo.environment,
                              cancellation: ShellProbeCancellation? = nil) -> String? {
    let configured = Bundle.main.object(forInfoDictionaryKey: "MorphPythonExecutable") as? String
    let directories = ((environment["PATH"] ?? "").split(separator: ":").map(String.init)
        + ["/opt/homebrew/bin", "/usr/local/bin"]).filter { $0.hasPrefix("/") }
    var candidates: [String] = []
    for name in ["python3", "python3.15", "python3.14", "python3.13", "python3.12", "python3.11"] {
        for directory in directories {
            let candidate = directory + "/" + name
            if FileManager.default.isExecutableFile(atPath: candidate), !candidates.contains(candidate) {
                candidates.append(candidate)
            }
        }
    }
    if let configured = configured, !configured.isEmpty, !candidates.contains(configured) { candidates.append(configured) }
    let deadline = DispatchTime.now() + 5
    for candidate in candidates {
        let now = DispatchTime.now()
        guard now < deadline, cancellation?.isCancelled != true else { return nil }
        let remaining = Double(deadline.uptimeNanoseconds - now.uptimeNanoseconds) / 1_000_000_000
        do {
            let (_, status) = try captureLauncherProbe(arguments: ["--execute-probe", candidate,
                "-I", "-S", "-c", "import sys; sys.exit(0 if sys.version_info >= (3, 11) else 1)"],
                environment: environment, timeout: min(2, remaining), cancellation: cancellation ?? ShellProbeCancellation())
            if status == 0 { return candidate }
        } catch { continue }
    }
    return nil
}

func inspectConfiguration(_ url: URL, environment: [String: String] = ProcessInfo.processInfo.environment,
                          python selectedPython: String? = nil,
                          cancellation: ShellProbeCancellation = ShellProbeCancellation()) throws -> ConfigEnvironment {
    guard let python = selectedPython ?? launcherPythonExecutable(environment: environment, cancellation: cancellation),
          let script = Bundle.main.url(forResource: "morph_config_env", withExtension: "py") else {
        throw LauncherFailure(message: "The bundled configuration inspector is missing.")
    }
    let (data, status) = try captureLauncherProbe(arguments: ["--execute-probe", python, script.path, url.path],
                                                environment: environment, timeout: 10, cancellation: cancellation)
    if let result = try? JSONDecoder().decode(ConfigEnvironment.self, from: data), status == 0 {
        return result
    }
    if let result = try? JSONSerialization.jsonObject(with: data) as? [String: String], let message = result["error"] {
        throw LauncherFailure(message: message)
    }
    throw LauncherFailure(message: "Could not inspect the configuration. Check that the launcher's Python 3.11+ installation is still available.")
}

protocol CredentialVault {
    func storedNames() throws -> Set<String>
    func load() throws -> [String: String]
    func save(_ values: [String: String]) throws
}

struct SystemCredentialVault: CredentialVault {
    let service: String
    let authenticationContext: LAContext?

    init(service: String = "morph.app.credentials.v1", authenticationContext: LAContext? = nil) {
        self.service = service
        self.authenticationContext = authenticationContext
    }

    func query() -> [String: Any] {
        var request: [String: Any] = [kSecClass as String: kSecClassGenericPassword,
                                    kSecAttrAccount as String: NSUserName(),
                                    kSecAttrService as String: service]
        if let context = authenticationContext { request[kSecUseAuthenticationContext as String] = context }
        return request
    }

    func failure(_ status: OSStatus) -> LauncherFailure {
        let detail = SecCopyErrorMessageString(status, nil) as String? ?? "Keychain error"
        return LauncherFailure(message: "Keychain credential bundle: \(detail)")
    }

    func metadataQuery() -> [String: Any] {
        var request = query()
        request[kSecReturnAttributes as String] = true
        request[kSecMatchLimit as String] = kSecMatchLimitOne
        let context = LAContext()
        context.interactionNotAllowed = true
        request[kSecUseAuthenticationContext as String] = context
        return request
    }

    func storedNames() throws -> Set<String> {
        var result: CFTypeRef?
        let status = SecItemCopyMatching(metadataQuery() as CFDictionary, &result)
        if status == errSecItemNotFound { return [] }
        guard status == errSecSuccess else { throw failure(status) }
        guard let attributes = result as? [String: Any],
              let data = attributes[kSecAttrGeneric as String] as? Data,
              let names = try? JSONDecoder().decode([String].self, from: data) else {
            throw LauncherFailure(message: "The credential bundle metadata is invalid.")
        }
        return Set(names)
    }

    func load() throws -> [String: String] {
        var request = query()
        request[kSecReturnData as String] = true
        request[kSecMatchLimit as String] = kSecMatchLimitOne
        var result: CFTypeRef?
        let status = SecItemCopyMatching(request as CFDictionary, &result)
        guard status == errSecSuccess else { throw failure(status) }
        guard let data = result as? Data,
              let values = try? JSONDecoder().decode([String: String].self, from: data) else {
            throw LauncherFailure(message: "The credential bundle could not be decoded.")
        }
        return values
    }

    func save(_ values: [String: String]) throws {
        let attributes: [String: Any] = [
            kSecValueData as String: try JSONEncoder().encode(values),
            kSecAttrGeneric as String: try JSONEncoder().encode(values.keys.sorted())]
        let request = query()
        var status = SecItemUpdate(request as CFDictionary, attributes as CFDictionary)
        if status == errSecItemNotFound {
            status = SecItemAdd(request.merging(attributes) { _, new in new } as CFDictionary, nil)
        }
        guard status == errSecSuccess else { throw failure(status) }
    }
}

func missingCredentials(_ names: [String], vault: CredentialVault) throws -> [String] {
    if names.isEmpty { return [] }
    let stored = try vault.storedNames()
    return names.filter { !stored.contains($0) }
}

struct WebCredentialPacket: Encodable {
    let fingerprint: String
    let values: [String: String]
}

func inspectWebConfiguration(_ root: URL, environment: [String: String], python: String?) throws -> ConfigEnvironment? {
    let file = root.appendingPathComponent("config.toml")
    if FileManager.default.fileExists(atPath: file.path) {
        return try inspectConfiguration(file, environment: environment, python: python)
    }
    guard webController(root: root, environment: environment) != nil else { return nil }
    // The standalone controller creates this configuration on first start.
    return ConfigEnvironment(names: ["OPENAI_API_KEY"], fingerprint: "")
}

func credentialNames(terminal: ConfigEnvironment?, web: ConfigEnvironment?) -> [String] {
    Set(terminal?.names ?? []).union(web?.names ?? []).sorted()
}

func prepareCredentials(_ names: [String], inputs: [String: String], vault: CredentialVault,
                        required: Bool = true, saveAlso: [String] = []) throws -> [String: String] {
    let requested = Set(names)
    let visible = requested.union(saveAlso)
    let changes = inputs.filter { visible.contains($0.key) && !$0.value.isEmpty }
    if changes.isEmpty && requested.isEmpty { return [:] }
    let stored = try vault.storedNames()
    for (name, value) in changes {
        guard !value.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty, !value.utf8.contains(0) else {
            throw LauncherFailure(message: "Enter a valid credential for \(name).")
        }
    }
    if required, let name = names.first(where: { changes[$0] == nil && !stored.contains($0) }) {
        throw LauncherFailure(message: "Enter a credential for \(name) before launching.")
    }
    if changes.isEmpty && requested.isDisjoint(with: stored) { return [:] }
    let original = stored.isEmpty ? [:] : try vault.load()
    let values = original.merging(changes) { _, new in new }
    for name in requested where required || stored.contains(name) {
        guard let value = values[name], !value.isEmpty, !value.utf8.contains(0) else {
            throw LauncherFailure(message: "The saved value for \(name) is unavailable. Expand the form to replace it.")
        }
    }
    if values != original { try vault.save(values) }
    return values.filter { requested.contains($0.key) }
}

func runMorph(handoffPath: String) throws -> Never {
    let (envelope, acknowledge) = try CredentialHandoff.receive(path: handoffPath)
    defer { acknowledge(false) }
    let launchEnvironment = envelope.processEnvironment ?? ProcessInfo.processInfo.environment
    guard let configuredBinary = morphExecutable(environment: launchEnvironment),
          envelope.binary == configuredBinary, FileManager.default.isExecutableFile(atPath: envelope.binary),
          let configIndex = envelope.arguments.firstIndex(of: "-c"),
          envelope.arguments.indices.contains(configIndex + 1) else {
        throw LauncherFailure(message: "The launch request is invalid.")
    }
    let config = try inspectConfiguration(URL(fileURLWithPath: envelope.arguments[configIndex + 1]),
                                          environment: launchEnvironment, python: envelope.python)
    guard config.fingerprint == envelope.fingerprint,
          Set(config.names) == Set(envelope.environment.keys) else {
        throw LauncherFailure(message: "The configuration changed. Reopen Morph.app before launching.")
    }
    if let snapshot = envelope.processEnvironment {
        let terminalNames: Set<String> = ["TERM", "COLORTERM", "TERM_PROGRAM", "TERM_PROGRAM_VERSION", "TERM_SESSION_ID", "KITTY_WINDOW_ID", "KITTY_PID", "WINDOWID", "ITERM_SESSION_ID", "PWD", "OLDPWD", "SHLVL", "_"]
        for (name, value) in snapshot where !terminalNames.contains(name) {
            guard !name.isEmpty, !name.contains("="), !name.utf8.contains(0), !value.utf8.contains(0), setenv(name, value, 1) == 0 else {
                throw LauncherFailure(message: "The session environment could not be prepared.")
            }
        }
    }
    for (name, value) in envelope.environment {
        guard name.range(of: "^[A-Za-z_][A-Za-z0-9_]*$", options: .regularExpression) != nil,
              !value.isEmpty, !value.utf8.contains(0), setenv(name, value, 1) == 0 else {
            throw LauncherFailure(message: "The credential environment could not be prepared.")
        }
    }
    let strings = ([envelope.binary] + envelope.arguments).map { strdup($0) }
    defer { for string in strings { free(string) } }
    guard strings.allSatisfy({ $0 != nil }) else {
        throw LauncherFailure(message: "Could not allocate launch arguments.")
    }
    acknowledge(true)
    var pointers = strings + [nil]
    pointers.withUnsafeMutableBufferPointer { buffer in
        if let base = buffer.baseAddress { execv(envelope.binary, base) }
    }
    throw LauncherFailure(message: "Could not execute the Morph binary.")
}
