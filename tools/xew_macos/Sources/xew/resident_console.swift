// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation
import Virtualization

// Both the client socket and the input pipe to VZ are nonblocking. A stalled
// reader can cost the current attachment, never the VM or an unbounded queue.
@MainActor
final class console_writer {
    private let fd: Int32
    private var pending = Data()
    private var writer: DispatchSourceWrite?
    private let failed: () -> Void
    var empty: Bool { pending.isEmpty }

    init(_ fd: Int32, failed: @escaping () -> Void) {
        self.fd = fd
        self.failed = failed
    }

    func send(_ data: Data) {
        guard pending.count + data.count <= 64 * 1024 else { failed(); return }
        pending.append(data)
        flush()
    }

    private func flush() {
        while !pending.isEmpty {
            let n = pending.withUnsafeBytes { Darwin.write(fd, $0.baseAddress!, $0.count) }
            if n < 0 && errno == EINTR { continue }
            if n < 0 && errno == EAGAIN {
                if writer == nil {
                    let source = DispatchSource.makeWriteSource(fileDescriptor: fd, queue: .main)
                    writer = source
                    source.setEventHandler { [weak self] in self?.flush() }
                    source.resume()
                }
                return
            }
            guard n > 0 else { close(); failed(); return }
            pending.removeFirst(n)
        }
        close()
    }

    func close() {
        writer?.cancel()
        writer = nil
        pending.removeAll()
    }
}

// The VM owns a permanent serial port. A local client only borrows its two
// byte streams, so disconnecting never closes either end attached to VZ.
@MainActor
final class resident_console {
    private let input = Pipe()
    private let output = Pipe()
    private let reader: DispatchSourceRead
    private weak var client: control_peer?
    private(set) var capturing = false
    private var backlog = Data()
    private var truncated = false
    private lazy var writer = console_writer(input.fileHandleForWriting.fileDescriptor) { [weak self] in
        self?.client?.close()
    }
    var pending_input: Bool { !writer.empty }

    init() throws {
        let fd = output.fileHandleForReading.fileDescriptor
        let inbound = input.fileHandleForWriting.fileDescriptor
        guard fcntl(fd, F_SETFL, O_NONBLOCK) == 0, fcntl(inbound, F_SETFL, O_NONBLOCK) == 0 else {
            throw xew_error("host_resource console pipes")
        }
        reader = DispatchSource.makeReadSource(fileDescriptor: fd, queue: .main)
        reader.setEventHandler { [weak self] in self?.read_output(fd) }
        reader.resume()
    }

    var attachment: VZFileHandleSerialPortAttachment {
        VZFileHandleSerialPortAttachment(fileHandleForReading: input.fileHandleForReading,
                                         fileHandleForWriting: output.fileHandleForWriting)
    }

    func capture() { capturing = true }
    func parked() { capturing = false }

    func attach(_ peer: control_peer) {
        client = peer
        peer.attach { [weak self] data in self?.writer.send(data) }
        guard peer.attached else { return }
        if truncated { peer.forward(Data("\r\n[xew] earlier detached output omitted\r\n".utf8)) }
        if !backlog.isEmpty { peer.forward(backlog) }
        backlog.removeAll()
        truncated = false
    }

    private func read_output(_ fd: Int32) {
        var bytes = [UInt8](repeating: 0, count: 8192)
        let n = Darwin.read(fd, &bytes, bytes.count)
        if n < 0 && (errno == EINTR || errno == EAGAIN) { return }
        guard n > 0 else { close(); return }
        let data = Data(bytes.prefix(n))
        if trace_agent { try? FileHandle.standardError.write(contentsOf: data) }
        guard capturing else { return }
        if let client, client.attached { client.forward(data); return }
        backlog.append(data)
        if backlog.count > 64 * 1024 {
            backlog.removeFirst(backlog.count - 64 * 1024)
            truncated = true
        }
    }

    func close() {
        reader.cancel()
        writer.close()
        client?.close()
        client = nil
    }
}
