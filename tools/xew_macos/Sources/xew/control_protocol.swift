// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation

// Only a successful attach continues as a raw duplex console after the reply.
// The CLI alone reads and publishes local files.
enum control_action: String, Codable {
    case status, pause, resume, stop, force, perform, attach, memory
}

struct control_request: Codable {
    let version: UInt32
    let action: control_action
    let generation: String?
    let operation: UInt32
    let payload: Data

    init(_ action: control_action, request: agent_request? = nil, mib: UInt32 = 0) {
        version = 1
        self.action = action
        generation = ProcessInfo.processInfo.environment["XEW_GENERATION"]
        operation = request?.operation.rawValue ?? mib
        payload = request?.payload ?? Data()
    }
}

struct control_reply: Codable {
    let status: Int32
    let message: String
    let frame: Data?
    let sequence: UInt64

    init(_ message: String, _ status: Int32 = 0, frame: Data? = nil, sequence: UInt64 = 0) {
        self.status = status
        self.message = message
        self.frame = frame
        self.sequence = sequence
    }

    func deliver(_ request: agent_request?) throws -> Int32 {
        guard status == 0 else { throw xew_error(message, status) }
        if let request {
            guard let frame, sequence > 0, sequence < UInt64.max,
                  let reply = try request.decode(frame, id: sequence) else {
                throw xew_error("agent_closed incomplete response", 125)
            }
            if trace_agent { diagnostic("\(message) sequence=\(sequence)") }
            return try reply.deliver(request)
        }
        guard frame == nil && sequence == 0 else { throw xew_error("agent_closed control response", 125) }
        print(message)
        return 0
    }
}

// Base64 encoding of a maximum XEW1 frame plus local metadata fits in 128 KiB.
struct control_packet {
    private static let limit = 128 * 1024
    private var bytes = Data()

    // Read exactly one frame. A console greeting can share the same socket
    // read as the last bytes of a successful attach reply.
    var remaining: Int {
        bytes.count < 4 ? 4 - bytes.count : 4 + Int(bytes.number(0) as UInt32) - bytes.count
    }

    static func encode<T: Encodable>(_ value: T) throws -> Data {
        let encoder = JSONEncoder()
        encoder.outputFormatting = .withoutEscapingSlashes
        let body = try encoder.encode(value)
        guard body.count <= limit else { throw xew_error("invalid_config control size", 2) }
        var packet = Data()
        packet.put(UInt32(body.count))
        packet.append(body)
        return packet
    }

    mutating func accept<T: Decodable>(_ chunk: ArraySlice<UInt8>, as type: T.Type) throws -> T? {
        bytes.append(contentsOf: chunk)
        guard bytes.count >= 4 else { return nil }
        let size = Int(bytes.number(0) as UInt32)
        guard (1...Self.limit).contains(size), bytes.count <= size + 4 else {
            throw xew_error("agent_closed invalid control size", 125)
        }
        guard bytes.count == size + 4 else { return nil }
        do { return try JSONDecoder().decode(type, from: bytes.dropFirst(4)) }
        catch { throw xew_error("agent_closed malformed control message", 125) }
    }
}

// sockaddr_un has a 104-byte path on Darwin. Use the locked machine file's
// identity so long instance paths and hard links resolve to the same socket.
struct control_endpoint {
    let path: String

    init?(_ instance: managed_instance, locked: file_identity? = nil) throws {
        let create = locked != nil
        guard try instance.exists() else { return nil }
        var machine = stat()
        if lstat(instance.paths[2].path, &machine) != 0 {
            if !create && errno == ENOENT { return nil }
            throw xew_error("missing_image machine.id")
        }
        guard machine.st_mode & S_IFMT == S_IFREG && machine.st_uid == geteuid() else {
            throw xew_error("invalid_config expected an owned machine identifier")
        }
        if let locked, locked != file_identity(machine) {
            throw xew_error("invalid_config machine identifier changed")
        }
        let directory = "/tmp/xew-\(geteuid())"
        if create && mkdir(directory, 0o700) != 0 && errno != EEXIST {
            throw xew_error("disk_io cannot create control directory errno=\(errno)")
        }
        var info = stat()
        if lstat(directory, &info) != 0 {
            if !create && errno == ENOENT { return nil }
            throw xew_error("disk_io cannot inspect control directory")
        }
        guard info.st_mode & S_IFMT == S_IFDIR && info.st_uid == geteuid() && info.st_mode & 0o077 == 0 else {
            throw xew_error("invalid_config expected a private control directory")
        }
        path = "\(directory)/\(machine.st_dev)-\(machine.st_ino).sock"
    }

    func address(_ call: (UnsafePointer<sockaddr>, socklen_t) -> Int32) throws -> Int32 {
        var un = sockaddr_un()
        let size = MemoryLayout<sockaddr_un>.size
        un.sun_family = sa_family_t(AF_UNIX)
        un.sun_len = UInt8(size)
        let name = path.utf8CString
        guard name.count <= MemoryLayout.size(ofValue: un.sun_path) else {
            throw xew_error("invalid_config control socket path")
        }
        withUnsafeMutableBytes(of: &un.sun_path) { dest in
            name.withUnsafeBytes { dest.copyBytes(from: $0) }
        }
        return withUnsafePointer(to: &un) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { call($0, socklen_t(size)) }
        }
    }

    static func configure(_ fd: Int32, peer: Bool) throws {
        var yes: Int32 = 1
        var user: uid_t = 0, group: gid_t = 0
        guard fd >= 0, fcntl(fd, F_SETFD, FD_CLOEXEC) == 0, fcntl(fd, F_SETFL, O_NONBLOCK) == 0,
              setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, socklen_t(MemoryLayout.size(ofValue: yes))) == 0,
              !peer || (getpeereid(fd, &user, &group) == 0 && user == geteuid()) else {
            throw xew_error("host_resource invalid local connection errno=\(errno)")
        }
    }

    func call(_ request: control_request, attached: ((Int32) throws -> Void)? = nil) throws -> control_reply? {
        let fd = socket(AF_UNIX, SOCK_STREAM, 0)
        guard fd >= 0 else { throw xew_error("host_resource control socket") }
        defer { Darwin.close(fd) }
        try Self.configure(fd, peer: false)
        let status = try address { Darwin.connect(fd, $0, $1) }
        if status != 0 {
            if errno == ENOENT || errno == ECONNREFUSED { return nil }
            throw xew_error("busy control endpoint errno=\(errno)")
        }
        try Self.configure(fd, peer: true)
        let deadline = DispatchTime.now().uptimeNanoseconds + 60_000_000_000
        var output = try control_packet.encode(request)
        var input = control_packet()
        var buffer = [UInt8](repeating: 0, count: 8192)
        while true {
            let now = DispatchTime.now().uptimeNanoseconds
            guard now < deadline else { throw xew_error("timeout control request", 125) }
            var item = pollfd(fd: fd, events: Int16(output.isEmpty ? POLLIN : POLLOUT), revents: 0)
            let ready = poll(&item, 1, Int32((deadline - now) / 1_000_000 + 1))
            if ready < 0 && errno == EINTR { continue }
            guard ready > 0 else { throw xew_error("timeout control request", 125) }
            let reading = output.isEmpty
            let n = reading ? Darwin.read(fd, &buffer, min(buffer.count, input.remaining)) :
                output.withUnsafeBytes { Darwin.write(fd, $0.baseAddress!, $0.count) }
            if n < 0 && (errno == EINTR || errno == EAGAIN) { continue }
            guard n > 0 else { throw xew_error("agent_closed control connection", 125) }
            if reading {
                if let reply = try input.accept(buffer.prefix(n), as: control_reply.self) {
                    if let attached, reply.status == 0 {
                        guard request.action == .attach, reply.message == "console_attached",
                              reply.frame == nil, reply.sequence == 0 else {
                            throw xew_error("console_closed invalid attach reply", 125)
                        }
                        try attached(fd)
                    }
                    return reply
                }
            } else {
                output.removeFirst(n)
            }
        }
    }
}
