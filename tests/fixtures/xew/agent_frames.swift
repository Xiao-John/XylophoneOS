// SPDX-License-Identifier: LicenseRef-MITNC-1.0
import Foundation

@main
struct agent_frames {
    static func rejected(_ test: () throws -> Void) {
        do { try test() } catch is xew_error { return }
        catch { fatalError("unexpected error: \(error)") }
        fatalError("accepted invalid input")
    }

    static func main() throws {
        let exec = try agent_request.parse("exec", ["demo", "a b", "", "中文"])!
        let wire = exec.frame(17)
        precondition(wire.prefix(4) == Data("XEW1".utf8) && wire.number(4) == UInt32(1))
        precondition(wire.number(8) == UInt32(3) && wire.number(12) == UInt32(0))
        precondition(wire.number(16) == UInt64(17) && wire.number(24) == UInt64(wire.count - 32))
        precondition(wire.number(32) == UInt32(4) && wire.dropFirst(36) == Data("demo\0a b\0\0中文\0".utf8))
        var frame = Data()
        for field: UInt32 in [0x31574558, 1, 0x80000003, 0] { frame.put(field) }
        frame.put(UInt64(17))
        frame.put(UInt64(36))
        frame.put(UInt32(0))
        frame.put(UInt32(1))
        frame.put(Int64(-7))
        frame.put(UInt64(4))
        frame.put(UInt32(3))
        frame.put(UInt32(1))
        frame.append(contentsOf: [1, 0, 255, 2])
        for n in 0..<frame.count {
            let partial = try exec.decode(frame.prefix(n), id: 17)
            precondition(partial == nil)
        }
        let decoded = try exec.decode(frame, id: 17)!
        precondition(decoded.output == Data([1, 0, 255]) && decoded.errors == Data([2]) && decoded.code == -7)
        for (offset, value) in [(0, 0), (4, 2), (8, 2), (11, 0), (12, 1), (16, 18), (24, 31),
                                (26, 2), (32, 8), (32, 1), (36, 0), (36, 4), (48, 0), (56, 4), (60, 2)] {
            var broken = frame
            broken[offset] = UInt8(value)
            rejected { _ = try exec.decode(broken, id: 17) }
        }
        rejected { _ = try exec.decode(frame + Data([0]), id: 17) }
        rejected { _ = try exec.decode(frame, id: 18) }
        let console = agent_request(.open_console)
        var ack = console.frame(18)
        precondition(ack.number(8) == UInt32(7) && ack.number(24) == UInt64(0))
        ack[11] = 0x80
        ack[24] = 32
        ack.append(Data(repeating: 0, count: 32))
        let ready = try console.decode(ack, id: 18)
        precondition(ready?.result == 0 && ready?.output.isEmpty == true)
        ack[32] = 8
        rejected { _ = try console.decode(ack, id: 18) }
        ack[8] = 6
        let busy = try agent_request(.shutdown).decode(ack, id: 18)
        precondition(busy?.result == 8)
        ack[32] = 0
        ack[8] = 7
        ack[24] = 33
        ack[56] = 1
        ack.append(65)
        rejected { _ = try console.decode(ack, id: 18) }
        for name in ["", ".", "..", "/abs", "a/b", "a\\b", ".hidden", "a.", "Xos.tmp", "A B",
                     "a\0b", String(repeating: "x", count: 97)] {
            rejected { _ = try agent_request.parse("exec", [name]) }
        }

        let directory = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true)
        let source = directory.appendingPathComponent("stdin")
        let data = Data([0, 255, 13, 10, 0x1d]) + Data(repeating: 101, count: 61435)
        try data.write(to: source)
        let file = try FileHandle(forReadingFrom: source)
        defer { try? file.close() }
        let fed = try agent_request.parse("exec", ["-i", "--", "demo", "a b", "", "中文"],
                                          input: file.fileDescriptor)!
        let piped = fed.frame(18)
        precondition(fed.operation == .exec_stdin && piped.number(8) == UInt32(8))
        precondition(piped.number(32) == UInt32(exec.payload.count))
        precondition(piped.dropFirst(36) == exec.payload + data)
        let empty = try agent_request.parse("exec", ["-i", "cat"], input: file.fileDescriptor)!
        precondition(empty.payload.count == 12 && empty.payload.number(0) == UInt32(8))
        let literal = try agent_request.parse("exec", ["--", "-i", "-i"], input: -1)!
        precondition(literal.operation == .exec && literal.payload.dropFirst(4) == Data("-i\0-i\0".utf8))
        rejected { _ = try agent_request.parse("exec", ["-i"], input: -1) }
        rejected { _ = try agent_request.parse("exec", ["-i", "cat"], input: -1) }
        rejected { _ = try agent_request.parse("exec", ["cat", "a\0b"], input: -1) }
        try file.seek(toOffset: 0)
        let large = ["-i", "cat"] + Array(repeating: String(repeating: "x", count: 255), count: 16)
        rejected { _ = try agent_request.parse("exec", large, input: file.fileDescriptor) }
        frame[8] = 8
        let child = try fed.decode(frame, id: 17)
        precondition(child?.code == -7 && child?.output == decoded.output && child?.errors == decoded.errors)
        let query = agent_reply(result: 0, outcome: 0, code: 0, pid: 0,
                                output: Data("capabilities=exec,console,stdin_extra max_stdin=61440\n".utf8),
                                errors: Data())
        precondition(query.capabilities.contains("console") && !query.capabilities.contains("stdin"))

        // A destination created between parse and publish must win atomically.
        let destination = directory.appendingPathComponent("race")
        let request = try agent_request.parse("export", ["a", destination.path])!
        let reply = agent_reply(result: 0, outcome: 0, code: 0, pid: 0, output: Data([1]), errors: Data())
        try Data([2]).write(to: destination)
        rejected { _ = try reply.deliver(request) }
        let saved = try Data(contentsOf: destination)
        let names = try FileManager.default.contentsOfDirectory(atPath: directory.path)
        precondition(saved == Data([2]) && !names.contains(where: { $0.hasPrefix(".xew-") }))
        print("[xew] Swift framing, fragmented replies, invalid fields and exclusive export PASS")
    }
}
