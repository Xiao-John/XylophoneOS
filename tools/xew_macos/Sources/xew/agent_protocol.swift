// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation

private let signature: UInt32 = 0x31574558
private let reply_bit: UInt32 = 0x80000000
private let max_file = 60 * 1024
private let max_stdin = 60 * 1024

enum agent_operation: UInt32 {
    case ping = 1, query, exec, import_file, export_file, shutdown, open_console, exec_stdin, memory

    var runs_program: Bool { self == .exec || self == .exec_stdin }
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

    // Read through EOF before provisioning or submitting a command. One
    // extra byte distinguishes an exact-limit input from a truncated one.
    private static func with_input(_ arguments: Data, fd: Int32) throws -> agent_request {
        let limit = min(max_stdin, 65536 - 4 - arguments.count)
        var body = Data()
        body.put(UInt32(arguments.count))
        body.append(arguments)
        var remaining = limit
        var chunk = [UInt8](repeating: 0, count: 8192)
        while true {
            let n = Darwin.read(fd, &chunk, min(chunk.count, remaining + 1))
            if n < 0 && errno == EINTR { continue }
            guard n >= 0 else { throw xew_error("disk_io reading stdin errno=\(errno)") }
            guard n <= remaining else { throw xew_error("invalid_config stdin exceeds \(limit) bytes for these arguments", 2) }
            if n == 0 { return agent_request(.exec_stdin, body) }
            body.append(contentsOf: chunk.prefix(n))
            remaining -= n
        }
    }

    static func parse(_ command: String, _ args: [String], input: Int32 = STDIN_FILENO) throws -> agent_request? {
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
            let redirected = args.first == "-i"
            var argv = args.dropFirst(redirected ? 1 : 0)
            if argv.first == "--" { argv = argv.dropFirst() }
            guard let program = argv.first, argv.count <= 64 else { throw xew_error(usage, 2) }
            _ = try file_name(program)
            var payload = Data()
            payload.put(UInt32(argv.count))
            for arg in argv {
                guard arg.utf8.count < 256, !arg.utf8.contains(0) else { throw xew_error("invalid_config argument", 2) }
                payload.append(contentsOf: arg.utf8)
                payload.append(0)
            }
            guard payload.count <= 15 * 1024 else { throw xew_error("invalid_config argument list too long", 2) }
            if redirected { return try with_input(payload, fd: input) }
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
        let child = operation.runs_program && result == 0
        guard result <= 8, 32 + out + err == size,
              result != 8 || operation.runs_program || [.import_file, .export_file, .shutdown].contains(operation),
              child ? ((1...3).contains(outcome) && pid > 0) : (outcome == 0 && pid == 0 && code == 0 && err == 0),
              result == 0 || out + err == 0,
              ![.shutdown, .import_file, .open_console].contains(operation) || out == 0,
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

    var capabilities: Set<String> {
        guard result == 0 else { return [] }
        let fields = String(decoding: output, as: UTF8.self).split(whereSeparator: \.isWhitespace)
        guard let field = fields.first(where: { $0.hasPrefix("capabilities=") }) else { return [] }
        return Set(field.dropFirst("capabilities=".count).split(separator: ",").map(String.init))
    }

    func deliver(_ request: agent_request) throws -> Int32 {
        if result == 8 { throw xew_error("busy Xsh is running a command or has unwaited children") }
        guard result == 0 else {
            let reasons = ["ok", "invalid_request", "unavailable", "disk_io", "launch_failed",
                           "output_limit", "recovery_required", "timeout"]
            throw xew_error("agent \(reasons[Int(result)])", result == 4 ? 127 : 125)
        }
        if let target = request.destination {
            try publish_private(output, to: target)
        } else {
            try FileHandle.standardOutput.write(contentsOf: output)
            try FileHandle.standardError.write(contentsOf: errors)
        }
        guard request.operation.runs_program else { return 0 }
        if outcome != 1 {
            diagnostic("guest pid=\(pid) outcome=\(outcome == 2 ? "faulted" : "killed") code=\(code)")
            return 126
        }
        if !(0...255).contains(code) { diagnostic("guest pid=\(pid) exit_code=\(code)") }
        return Int32(UInt8(truncatingIfNeeded: code))
    }
}
