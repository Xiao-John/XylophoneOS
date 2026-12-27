// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation

private let signature: UInt32 = 0x31574558
private let reply_bit: UInt32 = 0x80000000
private let max_file = 60 * 1024

enum agent_operation: UInt32 {
    case ping = 1, query, exec, import_file, export_file, shutdown
}

extension Data {
    mutating func put<T: FixedWidthInteger>(_ number: T) {
        Swift.withUnsafeBytes(of: number.littleEndian) { append(contentsOf: $0) }
    }

    func number<T: FixedWidthInteger>(_ offset: Int) -> T {
        withUnsafeBytes { T(littleEndian: $0.loadUnaligned(fromByteOffset: offset, as: T.self)) }
    }
}

struct agent_request {
    let operation: agent_operation
    let payload: Data
    let destination: URL?

    init(_ operation: agent_operation, _ payload: Data = Data(), destination: URL? = nil) {
        self.operation = operation
        self.payload = payload
        self.destination = destination
    }

    static func parse(_ command: String, _ args: [String]) throws -> agent_request? {
        func file_name(_ name: String) throws -> Data {
            let bytes = Array(name.utf8)
            guard (1...96).contains(bytes.count), bytes.first != 46, bytes.last != 46,
                  !(name.lowercased().hasPrefix("xos") && name.lowercased().hasSuffix(".tmp")),
                  bytes.allSatisfy({ (65...90).contains($0) || (97...122).contains($0) ||
                                    (48...57).contains($0) || [45, 46, 95].contains($0) }) else {
                throw xew_error("invalid_config expected a single filename under /xew", 2)
            }
            return Data(bytes + [0])
        }
        switch command {
        case "ping", "query":
            guard args.isEmpty else { throw xew_error(usage, 2) }
            return agent_request(command == "ping" ? .ping : .query)
        case "exec":
            guard let program = args.first, args.count <= 64 else { throw xew_error(usage, 2) }
            _ = try file_name(program)
            var payload = Data()
            payload.put(UInt32(args.count))
            for arg in args {
                guard arg.utf8.count < 256 else { throw xew_error("invalid_config argument too long", 2) }
                payload.append(contentsOf: arg.utf8)
                payload.append(0)
            }
            guard payload.count <= 15 * 1024 else { throw xew_error("invalid_config argument list too long", 2) }
            return agent_request(.exec, payload)
        case "import":
            guard args.count == 2 else { throw xew_error(usage, 2) }
            var payload = try file_name(args[1])
            let fd = open(args[0], O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)
            guard fd >= 0 else { throw xew_error("disk_io cannot open import file errno=\(errno)") }
            let source = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
            var info = stat()
            guard fstat(fd, &info) == 0, info.st_mode & S_IFMT == S_IFREG, info.st_size <= max_file else {
                throw xew_error("invalid_config expected a regular file of at most \(max_file) bytes", 2)
            }
            var data = Data()
            do {
                while data.count <= max_file, let chunk = try source.read(upToCount: max_file + 1 - data.count),
                      !chunk.isEmpty {
                    data.append(chunk)
                }
            } catch { throw xew_error("disk_io import failed \(error_summary(error))") }
            guard data.count == info.st_size else { throw xew_error("disk_io short or changing import") }
            payload.append(data)
            return agent_request(.import_file, payload)
        case "export":
            guard args.count == 2 else { throw xew_error(usage, 2) }
            let target = URL(fileURLWithPath: args[1])
            var info = stat()
            guard lstat(target.path, &info) != 0 && errno == ENOENT else {
                throw xew_error("disk_io export requires a new destination")
            }
            return agent_request(.export_file, try file_name(args[0]), destination: target)
        default:
            return nil
        }
    }

    func frame(_ id: UInt64) -> Data {
        var data = Data()
        for field in [signature, 1, operation.rawValue, 0] { data.put(field) }
        data.put(id)
        data.put(UInt64(payload.count))
        data.append(payload)
        return data
    }

    func decode(_ data: Data, id: UInt64) throws -> agent_reply? {
        guard data.count >= 32 else { return nil }
        let size: UInt64 = data.number(24)
        guard data.number(0) == signature, data.number(4) == UInt32(1),
              data.number(8) == (operation.rawValue | reply_bit), data.number(12) == UInt32(0),
              data.number(16) == id, (32...65536).contains(size), data.count <= 32 + size else {
            throw xew_error("agent_closed invalid response header", 125)
        }
        guard data.count == 32 + size else { return nil }
        let result: UInt32 = data.number(32), outcome: UInt32 = data.number(36)
        let code: Int64 = data.number(40), pid: UInt64 = data.number(48)
        let out = Int(data.number(56) as UInt32), err = Int(data.number(60) as UInt32)
        let child = operation == .exec && result == 0
        guard result <= 7, 32 + out + err == size,
              child ? ((1...3).contains(outcome) && pid > 0) : (outcome == 0 && pid == 0 && code == 0 && err == 0),
              result == 0 || out + err == 0,
              (operation != .shutdown && operation != .import_file) || out == 0,
              operation != .export_file || out <= max_file else {
            throw xew_error("agent_closed invalid response body", 125)
        }
        return agent_reply(result: result, outcome: outcome, code: code, pid: pid,
                           output: data.subdata(in: 64..<(64 + out)), errors: data.suffix(err))
    }
}

struct agent_reply {
    let result: UInt32
    let outcome: UInt32
    let code: Int64
    let pid: UInt64
    let output: Data
    let errors: Data

    // Stage a complete private file beside the target. A concurrent creator
    // wins over this export, including when the new target is a symlink.
    private func publish(_ data: Data, to target: URL) throws {
        let tmp = target.deletingLastPathComponent().appendingPathComponent(".xew-\(UUID().uuidString)")
        let fd = open(tmp.path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0o600)
        guard fd >= 0 else { throw xew_error("disk_io cannot stage export errno=\(errno)") }
        var published = false
        defer { if !published { _ = unlink(tmp.path) } }
        do {
            let file = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
            try file.write(contentsOf: data)
            try file.synchronize()
            try file.close()
        } catch { throw xew_error("disk_io export failed \(error_summary(error))") }
        guard renamex_np(tmp.path, target.path, UInt32(RENAME_EXCL)) == 0 else {
            throw xew_error("disk_io cannot publish export errno=\(errno)")
        }
        published = true
    }

    func deliver(_ request: agent_request) throws -> Int32 {
        guard result == 0 else {
            let reasons = ["ok", "invalid_request", "unavailable", "disk_io", "launch_failed",
                           "output_limit", "recovery_required", "timeout"]
            throw xew_error("agent \(reasons[Int(result)])", result == 4 ? 127 : 125)
        }
        if let target = request.destination {
            try publish(output, to: target)
        } else {
            try FileHandle.standardOutput.write(contentsOf: output)
            try FileHandle.standardError.write(contentsOf: errors)
        }
        guard request.operation == .exec else { return 0 }
        if outcome != 1 {
            diagnostic("guest pid=\(pid) outcome=\(outcome == 2 ? "faulted" : "killed") code=\(code)")
            return 126
        }
        if !(0...255).contains(code) { diagnostic("guest pid=\(pid) exit_code=\(code)") }
        return Int32(UInt8(truncatingIfNeeded: code))
    }
}
