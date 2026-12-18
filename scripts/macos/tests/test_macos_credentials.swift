import AppKit
import Foundation
import Security
import LocalAuthentication
import Darwin

final class FakeVault: CredentialVault {
    var values: [String: String] = [:]
    var reads = 0
    var writes = 0
    var deniedMetadata = false
    var deniedSecrets = false
    var failSave = false
    func storedNames() throws -> Set<String> {
        if deniedMetadata { throw LauncherFailure(message: "Metadata denied") }
        return Set(values.keys)
    }
    func load() throws -> [String: String] {
        reads += 1
        if deniedSecrets { throw LauncherFailure(message: "Read denied") }
        return values
    }
    func save(_ values: [String: String]) throws {
        if failSave { throw LauncherFailure(message: "Save failed") }
        writes += 1
        self.values = values
    }
}

func vaultTests() throws {
    let vault = FakeVault()
    let names = ["DEEPSEEK_API_KEY", "VOLCENGINE_API_KEY"]
    let missing = try missingCredentials(names, vault: vault)
    precondition(missing == names && vault.reads == 0)
    for input in [[:], [names[0]: "placeholder"], [names[0]: "placeholder", names[1]: " \n"],
                  [names[0]: "placeholder", names[1]: "bad\0value"]] {
        do {
            _ = try prepareCredentials(names, inputs: input, vault: vault)
            preconditionFailure("Incomplete/invalid inputs must block launch")
        } catch { precondition(vault.reads == 0 && vault.writes == 0) }
    }
    let literal = " fake ' \" $value; \\ with spaces "
    let first = try prepareCredentials(names, inputs: [names[0]: literal, names[1]: "second-placeholder"], vault: vault)
    precondition(first[names[0]] == literal && vault.writes == 1 && vault.reads == 0)
    let saved = try missingCredentials(names, vault: vault)
    precondition(saved.isEmpty && vault.reads == 0)
    let loaded = try prepareCredentials(names + [names[0]], inputs: [:], vault: vault)
    precondition(loaded == first && vault.reads == 1 && vault.writes == 1)
    vault.values["UNRELATED_KEY"] = "unrelated-placeholder"
    vault.reads = 0
    let updated = try prepareCredentials(names, inputs: [names[0]: "replacement"], vault: vault)
    precondition(updated.count == 2 && updated[names[0]] == "replacement")
    precondition(vault.values["UNRELATED_KEY"] == "unrelated-placeholder")
    precondition(vault.reads == 1 && vault.writes == 2)
    vault.reads = 0
    _ = try prepareCredentials(names, inputs: [names[0]: ""], vault: vault)
    precondition(vault.reads == 1 && vault.writes == 2)
    vault.reads = 0
    vault.deniedSecrets = true
    let present = try missingCredentials(names, vault: vault)
    precondition(present.isEmpty)
    precondition(vault.reads == 0)
    do {
        _ = try prepareCredentials(names, inputs: [:], vault: vault)
        preconditionFailure("Denied reads must block launch")
    } catch { precondition(vault.reads == 1 && vault.writes == 2) }
    vault.deniedSecrets = false
    vault.failSave = true
    do {
        _ = try prepareCredentials(names, inputs: [names[0]: "another-replacement"], vault: vault)
        preconditionFailure("Failed writes must block launch")
    } catch { precondition(vault.writes == 2 && vault.values[names[0]] == "replacement") }
    vault.deniedMetadata = true
    do {
        _ = try missingCredentials(names, vault: vault)
        preconditionFailure("Metadata errors must not be reported as missing keys")
    } catch { precondition(vault.writes == 2) }
    let unused = FakeVault()
    unused.deniedMetadata = true
    let noCredentials = try prepareCredentials([], inputs: [:], vault: unused)
    precondition(noCredentials.isEmpty && unused.reads == 0 && unused.writes == 0)
    let many = FakeVault()
    for index in 0..<100 { many.values["PROVIDER_\(index)_KEY"] = "test-placeholder" }
    _ = try prepareCredentials(many.values.keys.sorted(), inputs: [:], vault: many)
    precondition(many.reads == 1 && many.writes == 0)
    let shared = FakeVault()
    let terminal = try prepareCredentials(["SHARED", "TERM_ONLY"],
        inputs: ["SHARED": literal, "TERM_ONLY": "terminal", "WEB_ONLY": "web", "OTHER": "ignored"],
        vault: shared, saveAlso: ["WEB_ONLY"])
    precondition(terminal == ["SHARED": literal, "TERM_ONLY": "terminal"])
    precondition(shared.values["OTHER"] == nil && shared.writes == 1)
    let web = try prepareCredentials(["SHARED", "WEB_ONLY", "OPTIONAL"], inputs: [:],
                                     vault: shared, required: false)
    precondition(web == ["SHARED": literal, "WEB_ONLY": "web"] && shared.reads == 1)
    let fallback = try prepareCredentials(["OPTIONAL"], inputs: [:], vault: shared, required: false)
    precondition(fallback.isEmpty && shared.reads == 1)
    let query = SystemCredentialVault().metadataQuery()
    precondition(query[kSecReturnData as String] == nil)
    precondition(query[kSecReturnAttributes as String] as? Bool == true)
    precondition(query[kSecAttrService as String] as? String == "morph.app.credentials.v1")
    precondition((query[kSecUseAuthenticationContext as String] as? LAContext)?.interactionNotAllowed == true)
    print("Vault checks passed: zero startup reads; one secret read for 2 or 100 keys; one write per update.")
}

func integration(_ configPath: String, workspace: String) throws {
    let config = try inspectConfiguration(URL(fileURLWithPath: configPath))
    let vault = FakeVault()
    vault.values = ["DEEPSEEK_API_KEY": "fake-deepseek-placeholder", "VOLCENGINE_API_KEY": "fake-volcengine-placeholder"]
    let values = try prepareCredentials(config.names, inputs: [:], vault: vault)
    precondition(vault.reads == (config.names.isEmpty ? 0 : 1))
    guard let binary = Bundle.main.object(forInfoDictionaryKey: "MorphExecutable") as? String,
          let helper = Bundle.main.executableURL else { throw LauncherFailure(message: "Test bundle incomplete") }
    var frozenEnvironment = ProcessInfo.processInfo.environment
    frozenEnvironment["PATH"] = "/frozen/custom/bin:/usr/bin:/bin"
    frozenEnvironment["MORPH_FROZEN_ENV"] = "from-snapshot"
    frozenEnvironment["TERM"] = "dumb"
    frozenEnvironment["DEEPSEEK_API_KEY"] = "stale-shell-value"
    let envelope = LaunchEnvelope(binary: binary, arguments: ["-c", configPath, "-w", workspace],
                                  fingerprint: config.fingerprint, environment: values,
                                  processEnvironment: frozenEnvironment, python: Bundle.main.object(forInfoDictionaryKey: "MorphPythonExecutable") as? String)
    let handoff = try CredentialHandoff()
    defer { handoff.cancel() }
    let attributes = try FileManager.default.attributesOfItem(atPath: handoff.path)
    precondition(attributes[.type] as? FileAttributeType == .typeSocket)
    precondition((attributes[.posixPermissions] as? NSNumber)?.intValue == 0o600)
    let folder = URL(fileURLWithPath: handoff.path).deletingLastPathComponent()
    let permissions = try FileManager.default.attributesOfItem(atPath: folder.path)
    precondition((permissions[.posixPermissions] as? NSNumber)?.intValue == 0o700)
    let files = try FileManager.default.contentsOfDirectory(atPath: folder.path)
    precondition(files == ["credentials.sock"])
    let probe = Process()
    guard let python = Bundle.main.object(forInfoDictionaryKey: "MorphPythonExecutable") as? String else {
        throw LauncherFailure(message: "Test Python missing")
    }
    probe.executableURL = URL(fileURLWithPath: python)
    probe.arguments = ["-c", "import socket,sys; s=socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); sys.stdout.write('C'); sys.stdout.flush(); sys.exit(1 if s.recv(1) else 0)", handoff.path]
    let ready = Pipe()
    probe.standardOutput = ready
    try probe.run()
    precondition(ready.fileHandleForReading.readData(ofLength: 1) == Data([67]))
    let client = Process()
    client.executableURL = helper
    client.arguments = ["--run", "--handoff", handoff.path]
    var terminalEnvironment = ProcessInfo.processInfo.environment
    terminalEnvironment["PATH"] = "/different/terminal/bin:/usr/bin:/bin"
    terminalEnvironment["MORPH_FROZEN_ENV"] = "from-terminal"
    terminalEnvironment["TERM"] = "xterm-256color"
    client.environment = terminalEnvironment
    let output = Pipe()
    client.standardOutput = output
    client.standardError = FileHandle.standardError
    try client.run()
    do { try handoff.deliver(envelope, timeout: 10) }
    catch {
        if client.isRunning { client.terminate() }
        if probe.isRunning { probe.terminate() }
        client.waitUntilExit()
        probe.waitUntilExit()
        throw error
    }
    probe.waitUntilExit()
    precondition(probe.terminationStatus == 0)
    let result = output.fileHandleForReading.readDataToEndOfFile()
    client.waitUntilExit()
    guard client.terminationStatus == 0, String(data: result, encoding: .utf8) == "launched" else {
        throw LauncherFailure(message: "Packaged helper failed")
    }
    precondition(!FileManager.default.fileExists(atPath: handoff.path))
    print("Packaged handoff passed: one parent vault read; untrusted peer rejected; no regular credential files; helper only execs.")
}

func shellEnvironmentTests() throws {
    let folder = FileManager.default.temporaryDirectory.appendingPathComponent("morph-shell-" + UUID().uuidString)
    try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
    defer { try? FileManager.default.removeItem(at: folder) }
    let localBin = folder.appendingPathComponent(".local/bin")
    let alternateBin = folder.appendingPathComponent("alternate bin")
    for directory in [localBin, alternateBin] {
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let program = directory.appendingPathComponent("morph")
        try "#!/bin/sh\nexit 0\n".write(to: program, atomically: true, encoding: .utf8)
        try FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: program.path)
    }
    let firstPath = localBin.path + ":" + alternateBin.path + ":/usr/bin:/bin"
    precondition(launcherExecutable("morph", environment: ["PATH": firstPath]) == localBin.appendingPathComponent("morph").path)
    precondition(launcherExecutable("morph", environment: ["PATH": alternateBin.path + ":" + localBin.path]) == alternateBin.appendingPathComponent("morph").path)
    precondition(launcherExecutable("morph", configured: alternateBin.appendingPathComponent("morph").path,
                                    environment: ["PATH": firstPath]) == alternateBin.appendingPathComponent("morph").path)
    precondition(launcherExecutable(".local", environment: ["PATH": folder.path]) == nil)
    guard let hostPython = launcherPythonExecutable() else {
        throw LauncherFailure(message: "Shell tests require Python 3.11+.")
    }
    let oldPython = localBin.appendingPathComponent("python3")
    try "#!/bin/sh\nexit 1\n".write(to: oldPython, atomically: true, encoding: .utf8)
    try FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: oldPython.path)
    let selectedPython = alternateBin.appendingPathComponent("python3")
    try FileManager.default.createSymbolicLink(at: selectedPython, withDestinationURL: URL(fileURLWithPath: hostPython))
    precondition(launcherPythonExecutable(environment: ["PATH": firstPath]) == selectedPython.path)
    var inherited = ProcessInfo.processInfo.environment
    inherited["HOME"] = folder.path
    inherited["ZDOTDIR"] = folder.path
    inherited["PATH"] = "/usr/bin:/bin"
    try "export MORPH_LOGIN_MARKER=zprofile\n".write(to: folder.appendingPathComponent(".zprofile"), atomically: true, encoding: .utf8)
    try "printf 'startup banner\\n'\nexport PATH=\(launcherShellQuote(firstPath))\nexport MORPH_RC_MARKER=zshrc\n".write(to: folder.appendingPathComponent(".zshrc"), atomically: true, encoding: .utf8)
    let zsh = try resolveLauncherEnvironment(shell: "/bin/zsh", inherited: inherited, timeout: 3)
    precondition(zsh.shell == "/bin/zsh")
    precondition(zsh.values["MORPH_LOGIN_MARKER"] == "zprofile")
    precondition(zsh.values["MORPH_RC_MARKER"] == "zshrc")
    precondition(zsh.values["PATH"]?.hasPrefix(firstPath) == true)
    precondition(morphExecutable(environment: zsh.values) == localBin.appendingPathComponent("morph").path)
    try "export MORPH_LOGIN_MARKER=bash_profile\n. \"$HOME/.bashrc\"\n".write(to: folder.appendingPathComponent(".bash_profile"), atomically: true, encoding: .utf8)
    try "printf 'bash banner\\n'\nexport PATH=\(launcherShellQuote(firstPath))\nexport MORPH_RC_MARKER=bashrc\n".write(to: folder.appendingPathComponent(".bashrc"), atomically: true, encoding: .utf8)
    let bash = try resolveLauncherEnvironment(shell: "/bin/bash", inherited: inherited, timeout: 3)
    precondition(bash.values["MORPH_LOGIN_MARKER"] == "bash_profile")
    precondition(bash.values["MORPH_RC_MARKER"] == "bashrc")
    precondition(bash.values["PATH"]?.hasPrefix(firstPath) == true)
    try FileManager.default.removeItem(at: folder.appendingPathComponent(".bash_profile"))
    let bareBash = try resolveLauncherEnvironment(shell: "/bin/bash", inherited: inherited, timeout: 3)
    precondition(bareBash.values["MORPH_RC_MARKER"] == nil)
    let stalled = folder.appendingPathComponent("stalled-shell")
    let childPID = folder.appendingPathComponent("child.pid")
    inherited["CHILD_PID_FILE"] = childPID.path
    try "#!/bin/sh\ntrap '' TERM\n/bin/sleep 30 &\nprintf '%s' \"$!\" > \"$CHILD_PID_FILE\"\nwait\n".write(to: stalled, atomically: true, encoding: .utf8)
    try FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: stalled.path)
    let started = DispatchTime.now().uptimeNanoseconds
    do {
        _ = try resolveLauncherEnvironment(shell: stalled.path, inherited: inherited, timeout: 2)
        preconditionFailure("A stalled shell must time out")
    } catch {
        precondition(error.localizedDescription.contains("timed out"))
    }
    precondition(DispatchTime.now().uptimeNanoseconds - started < 4_000_000_000)
    if let pid = Int32(try String(contentsOf: childPID, encoding: .utf8)) {
        let status = Process()
        let output = Pipe()
        status.executableURL = URL(fileURLWithPath: "/bin/ps")
        status.arguments = ["-o", "stat=", "-p", String(pid)]
        status.standardOutput = output
        status.standardError = FileHandle.nullDevice
        try status.run()
        let state = String(decoding: output.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines)
        status.waitUntilExit()
        precondition(state.isEmpty || state.hasPrefix("Z"))
    }
    let noisy = folder.appendingPathComponent("noisy-shell")
    try "#!/bin/sh\nexec /usr/bin/yes startup-noise\n".write(to: noisy, atomically: true, encoding: .utf8)
    try FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: noisy.path)
    do {
        _ = try resolveLauncherEnvironment(shell: noisy.path, inherited: inherited, timeout: 3)
        preconditionFailure("Excessive shell output must be bounded")
    } catch { precondition(error.localizedDescription.contains("size limit")) }
    let backgroundStartup = "\n/bin/sleep 30 &\nprintf '%s' \"$!\" > \"$CHILD_PID_FILE\"\n"
    let startup = folder.appendingPathComponent(".zshrc")
    try (String(contentsOf: startup, encoding: .utf8) + backgroundStartup).write(to: startup, atomically: true, encoding: .utf8)
    _ = try resolveLauncherEnvironment(shell: "/bin/zsh", inherited: inherited, timeout: 3)
    let cancellation = ShellProbeCancellation()
    DispatchQueue.global().asyncAfter(deadline: .now() + 0.1) { cancellation.cancel() }
    let cancelStarted = DispatchTime.now().uptimeNanoseconds
    do {
        _ = try resolveLauncherEnvironment(shell: stalled.path, inherited: inherited, timeout: 5, cancellation: cancellation)
        preconditionFailure("A cancelled shell must stop")
    } catch {}
    precondition(DispatchTime.now().uptimeNanoseconds - cancelStarted < 2_000_000_000)
    print("Shell environment passed: zsh/bash startup, PATH priority, banners, timeout, descendant cleanup and cancellation.")
}

@main
struct CredentialTests {
    static func main() throws {
        let args = CommandLine.arguments
        if try handleShellEnvironmentMode(args) { return }
        if args.count == 4 && args[1] == "--run" && args[2] == "--handoff" {
            try runMorph(handoffPath: args[3])
        }
        if args.count == 4 && args[1] == "--integration" {
            try integration(args[2], workspace: args[3])
            return
        }
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: folder) }
        let dependency = folder.appendingPathComponent("fake executable")
        let absentName = "morph-test-" + UUID().uuidString
        precondition(launcherExecutable(absentName, configured: dependency.path) == nil)
        try "#!/bin/sh\nexit 0\n".write(to: dependency, atomically: true, encoding: .utf8)
        try FileManager.default.setAttributes([.posixPermissions: 0o700], ofItemAtPath: dependency.path)
        precondition(launcherExecutable(absentName, configured: dependency.path) == dependency.path)
        try FileManager.default.setAttributes([.posixPermissions: 0o600], ofItemAtPath: dependency.path)
        precondition(launcherExecutable(absentName, configured: dependency.path) == nil)
        try FileManager.default.removeItem(at: dependency)
        let template = folder.appendingPathComponent("template.toml")
        let destination = folder.appendingPathComponent("new.toml")
        try "original".write(to: template, atomically: true, encoding: .utf8)
        try createInitialConfiguration(at: destination, template: template)
        let attributes = try FileManager.default.attributesOfItem(atPath: destination.path)
        precondition((attributes[.posixPermissions] as? NSNumber)?.intValue == 0o600)
        do {
            try createInitialConfiguration(at: destination, template: template)
            preconditionFailure("Existing files must not be overwritten")
        } catch {}
        try saveConfigurationText("edited", at: destination, expected: "original", coordinator: NSFileCoordinator())
        let edited = try readConfigurationText(destination)
        precondition(edited == "edited")
        do {
            try saveConfigurationText("lost", at: destination, expected: "original", coordinator: NSFileCoordinator())
            preconditionFailure("External edits must not be overwritten")
        } catch {}
        let preserved = try readConfigurationText(destination)
        precondition(preserved == "edited")
        let entries = try FileManager.default.contentsOfDirectory(atPath: folder.path)
        precondition(entries.sorted() == ["new.toml", "template.toml"])
        try shellEnvironmentTests()
        try vaultTests()
        let context = LAContext()
        context.interactionNotAllowed = true
        let live = SystemCredentialVault(service: "morph.launcher.test." + UUID().uuidString,
                                         authenticationContext: context)
        do {
            defer {
                let status = SecItemDelete(live.query() as CFDictionary)
                precondition(status == errSecSuccess || status == errSecItemNotFound)
            }
            let initiallyStored = try live.storedNames()
            precondition(initiallyStored.isEmpty)
            try live.save(["FIRST_TEST_KEY": "fake-first-value", "SECOND_TEST_KEY": "fake-second-value"])
            let liveNames = try live.storedNames()
            precondition(liveNames == ["FIRST_TEST_KEY", "SECOND_TEST_KEY"])
            let liveValues = try live.load()
            precondition(liveValues == ["FIRST_TEST_KEY": "fake-first-value", "SECOND_TEST_KEY": "fake-second-value"])
            print("Real Keychain backend passed with one temporary grouped item and fake values; authentication dialogs disabled.")
        }
        let cancelled = try CredentialHandoff()
        cancelled.cancel()
        do {
            try cancelled.deliver(LaunchEnvelope(binary: "/none", arguments: [], fingerprint: "", environment: [:]), timeout: 0.1)
            preconditionFailure("Cancelled channels must not deliver")
        } catch { precondition(!FileManager.default.fileExists(atPath: cancelled.path)) }
        let timeout = try CredentialHandoff()
        do {
            try timeout.deliver(LaunchEnvelope(binary: "/none", arguments: [], fingerprint: "", environment: [:]), timeout: 0.1)
            preconditionFailure("Unclaimed channels must time out")
        } catch { precondition(!FileManager.default.fileExists(atPath: timeout.path)) }
        print("Handoff cancellation and total timeout checks passed.")
    }
}
