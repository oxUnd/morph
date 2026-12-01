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
    let envelope = LaunchEnvelope(binary: binary, arguments: ["-c", configPath, "-w", workspace],
                                  fingerprint: config.fingerprint, environment: values)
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

@main
struct CredentialTests {
    static func main() throws {
        let args = CommandLine.arguments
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
