// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation

enum resident_client {
    // A successful launch requires a real guest ping, and a listening socket.
    // Keep the parent's pipe independent of the caller's terminal or shell.
    static func start() throws -> Int32 {
        guard ProcessInfo.processInfo.environment["XEW_GENERATION"] == nil else {
            throw xew_error("invalid_state start requires a new generation")
        }
        guard let executable = Bundle.main.executableURL else { throw xew_error("host_resource launcher") }
        let process = Process()
        let ready = Pipe()
        process.executableURL = executable
        process.arguments = ["serve", "--background"]
        process.standardInput = FileHandle.nullDevice
        process.standardOutput = ready
        process.standardError = ready
        var environment = ProcessInfo.processInfo.environment
        environment["XEW_TRACE"] = "0"
        process.environment = environment
        try process.run()
        var launched = false
        defer {
            if !launched && process.isRunning { process.terminate() }
        }
        let fd = ready.fileHandleForReading.fileDescriptor
        let deadline = DispatchTime.now().uptimeNanoseconds + 25_000_000_000
        var line = Data()
        while line.count < 4096 {
            let now = DispatchTime.now().uptimeNanoseconds
            guard now < deadline else { break }
            var item = pollfd(fd: fd, events: Int16(POLLIN), revents: 0)
            let count = poll(&item, 1, Int32((deadline - now) / 1_000_000 + 1))
            if count < 0 && errno == EINTR { continue }
            guard count > 0 else { break }
            var bytes = [UInt8](repeating: 0, count: 1024)
            let n = Darwin.read(fd, &bytes, bytes.count)
            if n < 0 && errno == EINTR { continue }
            guard n > 0 else { break }
            line.append(contentsOf: bytes.prefix(n))
            if line.contains(10) { break }
        }
        let message = String(decoding: line, as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines)
        guard message.hasPrefix("state=running generation="), message.hasSuffix("activity=idle") else {
            let reason = message.hasPrefix("xew: ") ? String(message.dropFirst(5)) : message
            throw xew_error(reason.isEmpty ? "timeout awaiting resident VM" : reason)
        }
        launched = true
        print(message)
        return 0
    }

    static func call(_ instance: managed_instance, _ action: control_action,
                     request: agent_request? = nil, mib: UInt32 = 0) throws -> Int32? {
        let command = control_request(action, request: request, mib: mib)
        if let endpoint = try control_endpoint(instance),
           let reply = try endpoint.call(command) {
            return try reply.deliver(request)
        }
        if command.generation != nil { throw xew_error("invalid_state stale generation") }
        if action == .perform { return nil }
        guard action == .status else { throw xew_error("invalid_state no resident session") }
        var info = stat()
        if lstat(instance.directory.path, &info) != 0 && errno == ENOENT {
            print("state=absent")
            return 0
        }
        let fd = open(instance.paths[2].path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)
        guard fd >= 0 else { throw xew_error("missing_image machine.id") }
        defer { Darwin.close(fd) }
        if flock(fd, LOCK_EX | LOCK_NB) == 0 {
            print("state=stopped")
        } else if errno == EWOULDBLOCK {
            print("state=busy mode=exclusive")
        } else {
            throw xew_error("disk_io cannot inspect instance lock")
        }
        return 0
    }
}
