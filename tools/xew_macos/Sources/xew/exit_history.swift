// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation

enum session_mode: String, Codable { case interactive, command, resident }

enum exit_reason: String, Codable {
    case incomplete, agent_stop, forced_stop, guest_stopped, channel_failure, start_failed, stop_failed, virtualization_error
}

private struct exit_record: Codable {
    let version: UInt32
    let machine: file_identity
    let generation: UUID
    let mode: session_mode
    let time_ns: UInt64
    let reason: exit_reason
    let status: Int32?
}

// A marker published before VZ starts prevents a crashed generation from
// inheriting the previous machine's clean shutdown. No file or argv data is logged.
struct exit_history {
    let machine: file_identity
    private let path: URL
    private let mode: session_mode
    let generation = UUID()

    init(_ instance: managed_instance, machine: file_identity, mode: session_mode) {
        self.machine = machine
        self.path = instance.directory.appendingPathComponent("last_exit.json")
        self.mode = mode
    }

    private static func read(_ path: URL) throws -> exit_record? {
        let fd = open(path.path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)
        if fd < 0 && errno == ENOENT { return nil }
        guard fd >= 0 else { throw xew_error("disk_io cannot open last exit record") }
        let handle = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
        var info = stat()
        guard fstat(fd, &info) == 0, info.st_mode & S_IFMT == S_IFREG, info.st_uid == geteuid(),
              info.st_size > 0, info.st_size <= 4096,
              let data = try handle.read(upToCount: 4097), data.count == info.st_size,
              let record = try? JSONDecoder().decode(exit_record.self, from: data), record.version == 1,
              (record.reason == .incomplete) == (record.status == nil) else {
            throw xew_error("invalid_config invalid last exit record")
        }
        return record
    }

    func save(_ reason: exit_reason, _ status: Int32? = nil) throws {
        let previous = try Self.read(path)
        if reason != .incomplete && previous?.generation != generation {
            throw xew_error("invalid_state exit generation changed")
        }
        let record = exit_record(version: 1, machine: machine, generation: generation, mode: mode,
                                 time_ns: DispatchTime.now().uptimeNanoseconds, reason: reason, status: status)
        try publish_private(JSONEncoder().encode(record), to: path, replacing: previous != nil)
    }

    static func show(_ instance: managed_instance) throws -> Int32 {
        guard try instance.exists() else { throw xew_error("invalid_state no managed run") }
        let fd = open(instance.paths[2].path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)
        guard fd >= 0 else { throw xew_error("missing_image machine.id") }
        defer { Darwin.close(fd) }
        var info = stat()
        guard fstat(fd, &info) == 0, info.st_mode & S_IFMT == S_IFREG else {
            throw xew_error("invalid_config machine identifier")
        }
        guard flock(fd, LOCK_SH | LOCK_NB) == 0 else { throw xew_error("busy instance active") }
        guard let record = try read(instance.directory.appendingPathComponent("last_exit.json")),
              record.machine == file_identity(info) else {
            throw xew_error("invalid_state no managed run")
        }
        if let expected = ProcessInfo.processInfo.environment["XEW_GENERATION"],
           expected != record.generation.uuidString {
            throw xew_error("invalid_state stale generation")
        }
        let sync = record.reason == .agent_stop ? "confirmed" : "unconfirmed"
        let status = record.status.map(String.init) ?? "unknown"
        print("generation=\(record.generation.uuidString) mode=\(record.mode.rawValue) reason=\(record.reason.rawValue) " +
              "sync=\(sync) vm_status=\(status) time_ns=\(record.time_ns)")
        return 0
    }
}
