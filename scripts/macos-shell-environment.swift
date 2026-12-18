import Foundation
import Darwin

struct LauncherEnvironment: Codable, Equatable {
    let shell: String
    let values: [String: String]
}

final class ShellProbeCancellation {
    private let lock = NSLock()
    private var cancelled = false
    private var processes: [ObjectIdentifier: Process] = [:]

    var isCancelled: Bool {
        lock.lock()
        defer { lock.unlock() }
        return cancelled
    }

    func attach(_ child: Process) throws {
        lock.lock()
        defer { lock.unlock() }
        processes[ObjectIdentifier(child)] = child
        if cancelled {
            stop(child)
            throw LauncherFailure(message: "Environment check cancelled.")
        }
    }

    func detach(_ child: Process) {
        lock.lock()
        defer { lock.unlock() }
        processes.removeValue(forKey: ObjectIdentifier(child))
    }

    private func stop(_ child: Process) {
        if child.isRunning {
            kill(-child.processIdentifier, SIGKILL)
            kill(child.processIdentifier, SIGKILL)
        }
    }

    func cancel() {
        lock.lock()
        defer { lock.unlock() }
        cancelled = true
        for child in processes.values { stop(child) }
    }
}

func launcherDefaultShell(environment: [String: String] = ProcessInfo.processInfo.environment) -> String {
    var record = passwd()
    var result: UnsafeMutablePointer<passwd>?
    var buffer = [CChar](repeating: 0, count: 16384)
    let accountShell: String? = buffer.withUnsafeMutableBufferPointer {
        let status = getpwuid_r(getuid(), &record, $0.baseAddress, $0.count, &result)
        guard status == 0, result != nil, let shell = record.pw_shell else { return nil }
        return String(cString: shell)
    }
    if let path = accountShell, FileManager.default.isExecutableFile(atPath: path) { return path }
    if let shell = environment["SHELL"], shell.hasPrefix("/"), FileManager.default.isExecutableFile(atPath: shell) {
        return shell
    }
    return "/bin/zsh"
}

func launcherShellArguments(_ shell: String, command: String) -> [String] {
    let name = URL(fileURLWithPath: shell).lastPathComponent
    return (name == "tcsh" || name == "csh" ? ["-i", "-c"] : ["-i", "-l", "-c"]) + [command]
}

func launcherShellQuote(_ text: String) -> String {
    return "'" + text.replacingOccurrences(of: "'", with: "'\\''") + "'"
}

/* Internal modes run before AppKit initialization, including in the test driver. */
func handleShellEnvironmentMode(_ arguments: [String]) throws -> Bool {
    if arguments.count == 3, arguments[1] == "--print-environment" {
        let data = try JSONEncoder().encode(ProcessInfo.processInfo.environment)
        FileHandle.standardOutput.write(Data(arguments[2].utf8))
        FileHandle.standardOutput.write(data)
        FileHandle.standardOutput.write(Data(arguments[2].utf8))
        return true
    }
    if arguments.count >= 3 && (arguments[1] == "--resolve-shell" || arguments[1] == "--execute-probe") {
        guard setpgid(0, 0) == 0 || getpgrp() == getpid() else {
            throw LauncherFailure(message: "Could not isolate the environment check.")
        }
        let program = arguments[2]
        let commandArguments: [String]
        if arguments[1] == "--resolve-shell" {
            guard arguments.count == 5 else { throw LauncherFailure(message: "Invalid shell request.") }
            let command = "exec " + launcherShellQuote(arguments[3]) + " --print-environment " + launcherShellQuote(arguments[4])
            commandArguments = launcherShellArguments(program, command: command)
        } else {
            commandArguments = Array(arguments.dropFirst(3))
        }
        let owned = ([program] + commandArguments).map { strdup($0) }
        defer { for item in owned { free(item) } }
        guard owned.allSatisfy({ $0 != nil }) else {
            throw LauncherFailure(message: "Could not allocate probe arguments.")
        }
        var pointers = owned + [nil]
        pointers.withUnsafeMutableBufferPointer { buffer in
            if let base = buffer.baseAddress { execv(program, base) }
        }
        throw LauncherFailure(message: "Could not start the environment probe.")
    }
    return false
}

/* Queue a bounded private request before exec. No process arguments, environment
   snapshot or temporary file contains the Keychain payload. */
private func launcherInput(_ data: Data) throws -> FileHandle {
    var pair: [Int32] = [-1, -1]
    guard data.count <= 65536, socketpair(AF_UNIX, SOCK_STREAM, 0, &pair) == 0 else {
        throw LauncherFailure(message: "Could not create a private service channel.")
    }
    let reader = FileHandle(fileDescriptor: pair[0], closeOnDealloc: true)
    defer { Darwin.close(pair[1]) }
    var capacity = Int32(131072)
    guard fcntl(pair[0], F_SETFD, FD_CLOEXEC) == 0,
          fcntl(pair[1], F_SETFD, FD_CLOEXEC) == 0,
          setsockopt(pair[1], SOL_SOCKET, SO_SNDBUF, &capacity, socklen_t(MemoryLayout.size(ofValue: capacity))) == 0,
          data.withUnsafeBytes({ Darwin.send(pair[1], $0.baseAddress, $0.count, MSG_DONTWAIT) }) == data.count else {
        throw LauncherFailure(message: "Could not send the service credentials.")
    }
    return reader
}

/* No EOF wait: a startup script may leave descendants holding stdout open. */
func captureLauncherProbe(arguments: [String], environment: [String: String], timeout: Double,
                          input: Data? = nil,
                          cancellation: ShellProbeCancellation = ShellProbeCancellation()) throws -> (Data, Int32) {
    guard let helper = Bundle.main.executableURL else {
        throw LauncherFailure(message: "The environment helper is unavailable.")
    }
    let child = Process()
    let pipe = Pipe()
    let descriptor = pipe.fileHandleForReading.fileDescriptor
    guard fcntl(descriptor, F_SETFL, O_NONBLOCK) == 0 else {
        throw LauncherFailure(message: "Could not read the environment probe.")
    }
    child.executableURL = helper
    child.arguments = arguments
    child.environment = environment
    child.currentDirectoryURL = FileManager.default.homeDirectoryForCurrentUser
    child.standardInput = try input.map(launcherInput) ?? FileHandle.nullDevice
    child.standardOutput = pipe
    child.standardError = FileHandle.nullDevice
    let completed = DispatchSemaphore(value: 0)
    child.terminationHandler = { _ in completed.signal() }
    try child.run()
    defer {
        kill(-child.processIdentifier, SIGKILL)
        if child.isRunning {
            kill(child.processIdentifier, SIGKILL)
            _ = completed.wait(timeout: .now() + 1)
        }
        cancellation.detach(child)
        try? pipe.fileHandleForReading.close()
        try? pipe.fileHandleForWriting.close()
    }
    try cancellation.attach(child)
    let deadline = DispatchTime.now().uptimeNanoseconds + UInt64(max(0.01, timeout) * 1_000_000_000)
    var output = Data()
    var buffer = [UInt8](repeating: 0, count: 8192)
    while true {
        let count = Darwin.read(descriptor, &buffer, buffer.count)
        if count > 0 {
            output.append(contentsOf: buffer.prefix(count))
            guard output.count <= 2 * 1024 * 1024 else {
                throw LauncherFailure(message: "Environment probe output exceeded the size limit.")
            }
        } else if count < 0 && errno != EAGAIN && errno != EINTR {
            throw LauncherFailure(message: "Could not read the environment probe.")
        }
        if !child.isRunning && count <= 0 { return (output, child.terminationStatus) }
        guard DispatchTime.now().uptimeNanoseconds < deadline else {
            throw LauncherFailure(message: "Environment probe timed out. Check your shell startup files and click Check Again.")
        }
        var pollDescriptor = pollfd(fd: descriptor, events: Int16(POLLIN), revents: 0)
        poll(&pollDescriptor, 1, 20)
    }
}

func resolveLauncherEnvironment(shell: String = launcherDefaultShell(),
                                inherited: [String: String] = ProcessInfo.processInfo.environment,
                                timeout: Double = 10,
                                cancellation: ShellProbeCancellation = ShellProbeCancellation()) throws -> LauncherEnvironment {
    guard let helper = Bundle.main.executableURL else {
        throw LauncherFailure(message: "The environment helper is unavailable.")
    }
    let marker = UUID().uuidString
    let (output, status) = try captureLauncherProbe(arguments: ["--resolve-shell", shell, helper.path, marker],
                                                   environment: inherited, timeout: timeout, cancellation: cancellation)
    let boundary = Data(marker.utf8)
    guard status == 0, let start = output.range(of: boundary),
          let end = output.range(of: boundary, in: start.upperBound..<output.endIndex) else {
        throw LauncherFailure(message: "The login shell failed to provide its environment. Check your shell startup files and retry.")
    }
    var values = try JSONDecoder().decode([String: String].self, from: output.subdata(in: start.upperBound..<end.lowerBound))
    guard let path = values["PATH"], !path.isEmpty else {
        throw LauncherFailure(message: "The login shell did not provide a PATH.")
    }
    let home = FileManager.default.homeDirectoryForCurrentUser
    var directories = path.split(separator: ":", omittingEmptySubsequences: false).map { component in
        component.hasPrefix("/") ? String(component) : home.appendingPathComponent(String(component)).standardizedFileURL.path
    }
    for fallback in ["/opt/homebrew/bin", "/usr/local/bin"] where !directories.contains(fallback) {
        directories.append(fallback)
    }
    values["PATH"] = directories.joined(separator: ":")
    values["SHELL"] = shell
    return LauncherEnvironment(shell: shell, values: values)
}
