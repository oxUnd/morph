import Foundation
import Security
import Darwin

struct LaunchEnvelope: Codable {
    let binary: String
    let arguments: [String]
    let fingerprint: String
    let environment: [String: String]
    var processEnvironment: [String: String]? = nil
    var python: String? = nil
}

private func channelFailure() -> LauncherFailure {
    return LauncherFailure(message: "The private launch channel failed. Reopen Morph.app and retry.")
}

private func unixAddress(_ path: String) throws -> sockaddr_un {
    var address = sockaddr_un()
    address.sun_family = sa_family_t(AF_UNIX)
    address.sun_len = UInt8(MemoryLayout<sockaddr_un>.size)
    let bytes = Array(path.utf8) + [0]
    guard bytes.count <= MemoryLayout.size(ofValue: address.sun_path) else { throw channelFailure() }
    withUnsafeMutableBytes(of: &address.sun_path) { target in
        bytes.withUnsafeBytes { source in target.copyMemory(from: source) }
    }
    return address
}

private func socketDescriptor() throws -> Int32 {
    let descriptor = Darwin.socket(AF_UNIX, SOCK_STREAM, 0)
    guard descriptor >= 0 else { throw channelFailure() }
    var enabled: Int32 = 1
    if setsockopt(descriptor, SOL_SOCKET, SO_NOSIGPIPE, &enabled, socklen_t(MemoryLayout.size(ofValue: enabled))) != 0
        || fcntl(descriptor, F_SETFL, O_NONBLOCK) != 0
        || fcntl(descriptor, F_SETFD, FD_CLOEXEC) != 0 {
        Darwin.close(descriptor)
        throw channelFailure()
    }
    return descriptor
}

private func executablePath(_ pid: pid_t) throws -> String {
    var buffer = [UInt8](repeating: 0, count: 4 * Int(MAXPATHLEN))
    guard proc_pidpath(pid, &buffer, UInt32(buffer.count)) > 0 else { throw channelFailure() }
    let path = String(decoding: buffer.prefix { $0 != 0 }, as: UTF8.self)
    return URL(fileURLWithPath: path).resolvingSymlinksInPath().path
}

private func authenticatePeer(_ descriptor: Int32) throws {
    var user: uid_t = 0
    var group: gid_t = 0
    var pid: pid_t = 0
    var length = socklen_t(MemoryLayout.size(ofValue: pid))
    guard getpeereid(descriptor, &user, &group) == 0, user == getuid(),
          getsockopt(descriptor, SOL_LOCAL, LOCAL_PEERPID, &pid, &length) == 0,
          try executablePath(pid) == executablePath(getpid()) else { throw channelFailure() }
    let flags = SecCSFlags(rawValue: 0)
    var ownCode: SecCode?
    var peerCode: SecCode?
    var requirement: SecRequirement?
    var ownStaticCode: SecStaticCode?
    guard SecCodeCopySelf(flags, &ownCode) == errSecSuccess, let own = ownCode,
          SecCodeCopyStaticCode(own, flags, &ownStaticCode) == errSecSuccess, let ownStatic = ownStaticCode,
          SecCodeCopyDesignatedRequirement(ownStatic, flags, &requirement) == errSecSuccess,
          let expected = requirement,
          SecCodeCopyGuestWithAttributes(nil, [kSecGuestAttributePid as String: NSNumber(value: pid)] as CFDictionary,
                                        flags, &peerCode) == errSecSuccess,
          let peer = peerCode, SecCodeCheckValidity(peer, flags, expected) == errSecSuccess else {
        throw channelFailure()
    }
}

private struct ChannelIO {
    let descriptor: Int32
    let deadline: UInt64
    var cancelled: () -> Bool = { false }

    func wait(_ events: Int16) throws {
        while !cancelled() {
            let now = DispatchTime.now().uptimeNanoseconds
            guard now < deadline else { throw channelFailure() }
            let milliseconds = Int32(min(250, max(1, (deadline - now) / 1_000_000)))
            var item = pollfd(fd: descriptor, events: events, revents: 0)
            let result = poll(&item, 1, milliseconds)
            if result > 0 {
                guard item.revents & events != 0 else { throw channelFailure() }
                return
            }
            if result < 0 && errno != EINTR { throw channelFailure() }
        }
        throw channelFailure()
    }

    func write(_ data: Data) throws {
        try data.withUnsafeBytes { buffer in
            var offset = 0
            while offset < buffer.count {
                try wait(Int16(POLLOUT))
                let count = Darwin.write(descriptor, buffer.baseAddress!.advanced(by: offset), buffer.count - offset)
                if count > 0 { offset += count }
                else if count == 0 || (errno != EINTR && errno != EAGAIN) { throw channelFailure() }
            }
        }
    }

    func read(_ count: Int) throws -> Data {
        var data = Data(count: count)
        try data.withUnsafeMutableBytes { buffer in
            var offset = 0
            while offset < count {
                try wait(Int16(POLLIN))
                let received = Darwin.read(descriptor, buffer.baseAddress!.advanced(by: offset), count - offset)
                if received > 0 { offset += received }
                else if received == 0 || (errno != EINTR && errno != EAGAIN) { throw channelFailure() }
            }
        }
        return data
    }

    func sendPacket(_ data: Data) throws {
        guard data.count <= 1_048_576 else { throw channelFailure() }
        var length = UInt32(data.count).bigEndian
        try withUnsafeBytes(of: &length) { try write(Data($0)) }
        try write(data)
    }

    func receivePacket() throws -> Data {
        let header = try read(4)
        let count = header.reduce(UInt32(0)) { ($0 << 8) | UInt32($1) }
        guard count > 0 && count <= 1_048_576 else { throw channelFailure() }
        return try read(Int(count))
    }
}

final class CredentialHandoff {
    let path: String
    private let directory: String
    private let listener: Int32
    private let lock = NSLock()
    private var stopped = false

    init() throws {
        var template = Array("/tmp/morph-handoff.XXXXXX".utf8CString)
        guard mkdtemp(&template) != nil else { throw channelFailure() }
        directory = String(decoding: template.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
        path = directory + "/credentials.sock"
        do { listener = try socketDescriptor() }
        catch { rmdir(directory); throw error }
        do {
            var address = try unixAddress(path)
            let result = withUnsafePointer(to: &address) { pointer in
                pointer.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                    Darwin.bind(listener, $0, socklen_t(MemoryLayout<sockaddr_un>.size))
                }
            }
            guard result == 0, chmod(path, 0o600) == 0, Darwin.listen(listener, 4) == 0 else { throw channelFailure() }
        } catch {
            Darwin.close(listener)
            unlink(path)
            rmdir(directory)
            throw error
        }
    }

    deinit {
        Darwin.close(listener)
        unlink(path)
        rmdir(directory)
    }

    func cancel() {
        lock.lock()
        stopped = true
        lock.unlock()
        unlink(path)
        rmdir(directory)
    }

    private func isCancelled() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        return stopped
    }

    func deliver(_ envelope: LaunchEnvelope, timeout: Double = 60) throws {
        defer { cancel() }
        let deadline = DispatchTime.now().uptimeNanoseconds + UInt64(timeout * 1_000_000_000)
        let pending = ChannelIO(descriptor: listener, deadline: deadline, cancelled: isCancelled)
        while !isCancelled() {
            try pending.wait(Int16(POLLIN))
            let client = Darwin.accept(listener, nil, nil)
            if client < 0 {
                if errno == EAGAIN || errno == EINTR { continue }
                throw channelFailure()
            }
            defer { Darwin.close(client) }
            do { try authenticatePeer(client) }
            catch { continue }
            var enabled: Int32 = 1
            guard setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &enabled, socklen_t(MemoryLayout.size(ofValue: enabled))) == 0,
                  fcntl(client, F_SETFL, O_NONBLOCK) == 0 else { throw channelFailure() }
            let channel = ChannelIO(descriptor: client, deadline: deadline, cancelled: isCancelled)
            try channel.sendPacket(JSONEncoder().encode(envelope))
            guard try channel.read(1) == Data([1]) else { throw channelFailure() }
            return
        }
        throw channelFailure()
    }

    static func receive(path: String) throws -> (LaunchEnvelope, (Bool) -> Void) {
        let descriptor = try socketDescriptor()
        do {
            let deadline = DispatchTime.now().uptimeNanoseconds + 60_000_000_000
            var address = try unixAddress(path)
            let result = withUnsafePointer(to: &address) { pointer in
                pointer.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                    Darwin.connect(descriptor, $0, socklen_t(MemoryLayout<sockaddr_un>.size))
                }
            }
            let channel = ChannelIO(descriptor: descriptor, deadline: deadline)
            if result != 0 {
                guard errno == EINPROGRESS else { throw channelFailure() }
                try channel.wait(Int16(POLLOUT))
            }
            try authenticatePeer(descriptor)
            let data = try channel.receivePacket()
            let envelope = try JSONDecoder().decode(LaunchEnvelope.self, from: data)
            let completion = HandoffAcknowledgement(channel: channel)
            return (envelope, { completion.finish($0) })
        } catch {
            Darwin.close(descriptor)
            throw error
        }
    }
}

private final class HandoffAcknowledgement {
    let channel: ChannelIO
    var finished = false
    init(channel: ChannelIO) { self.channel = channel }
    deinit { finish(false) }
    func finish(_ success: Bool) {
        guard !finished else { return }
        finished = true
        try? channel.write(Data([success ? 1 : 0]))
        Darwin.close(channel.descriptor)
    }
}
