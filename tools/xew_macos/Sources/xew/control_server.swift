// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation

// A local client cannot block the VZ callback queue. Both directions are
// nonblocking, and incomplete requests occupy one of eight slots for 5 s.
@MainActor
final class control_peer {
    let fd: Int32
    private let reader: DispatchSourceRead
    private var writer: DispatchSourceWrite?
    private let timer = DispatchSource.makeTimerSource(queue: .main)
    private var packet = control_packet()
    private var output = Data()
    private var dispatched = false
    private(set) var closed = false
    private weak var server: control_server?
    private var terminal_input: ((Data) -> Void)?
    var attached: Bool { !closed && terminal_input != nil }
    var disconnected: (() -> Void)?
    var finished: (() -> Void)?

    init(_ fd: Int32, _ server: control_server) {
        self.fd = fd
        self.server = server
        reader = DispatchSource.makeReadSource(fileDescriptor: fd, queue: .main)
        reader.setEventHandler { [weak self] in self?.receive() }
        reader.setCancelHandler { Darwin.close(fd) }
        timer.schedule(deadline: .now() + 5)
        timer.setEventHandler { [weak self] in self?.close() }
        timer.resume()
        reader.resume()
    }

    private func receive() {
        guard !closed else { return }
        var buffer = [UInt8](repeating: 0, count: 8192)
        let n = Darwin.read(fd, &buffer, buffer.count)
        if n < 0 && (errno == EAGAIN || errno == EINTR) { return }
        guard n > 0 else { close(); return }
        if let terminal_input { terminal_input(Data(buffer.prefix(n))); return }
        guard !dispatched else { close(); return }
        do {
            guard let request = try packet.accept(buffer.prefix(n), as: control_request.self) else { return }
            dispatched = true
            timer.schedule(deadline: .now() + 55)
            server?.dispatch(request, self)
        } catch {
            respond(control_reply("invalid_config malformed control request", 2))
        }
    }

    func respond(_ reply: control_reply) {
        guard !closed && writer == nil && !attached else { return }
        disconnected = nil
        dispatched = true
        guard let data = try? control_packet.encode(reply) else { close(); return }
        timer.schedule(deadline: .now() + 5)
        enqueue(data)
    }

    func attach(input: @escaping (Data) -> Void) {
        guard !closed, writer == nil, !attached,
              let reply = try? control_packet.encode(control_reply("console_attached")) else { close(); return }
        timer.schedule(deadline: .distantFuture)
        terminal_input = input
        disconnected = nil
        enqueue(reply)
    }

    func forward(_ data: Data) {
        guard attached else { return }
        // An unread terminal must never stall VZ or grow its service forever.
        guard output.count + data.count <= 128 * 1024 else { close(); return }
        enqueue(data)
    }

    private func enqueue(_ data: Data) {
        output.append(data)
        flush()
        if !closed && !output.isEmpty && writer == nil {
            let source = DispatchSource.makeWriteSource(fileDescriptor: fd, queue: .main)
            writer = source
            source.setEventHandler { [weak self] in self?.flush() }
            source.resume()
        }
    }

    private func flush() {
        guard !closed else { return }
        while !output.isEmpty {
            let n = output.withUnsafeBytes { Darwin.write(fd, $0.baseAddress!, $0.count) }
            if n < 0 && errno == EINTR { continue }
            if n < 0 && errno == EAGAIN { return }
            guard n > 0 else { close(); return }
            output.removeFirst(n)
        }
        writer?.cancel()
        writer = nil
        if !attached { close() }
    }

    func close() {
        guard !closed else { return }
        closed = true
        terminal_input = nil
        timer.cancel()
        writer?.cancel()
        reader.cancel()
        server?.release(fd)
        disconnected?()
        disconnected = nil
        finished?()
        finished = nil
    }
}

@MainActor
final class control_server {
    let dispatch: (control_request, control_peer) -> Void
    private let endpoint: control_endpoint
    private var listener: DispatchSourceRead?
    private var peers: [Int32: control_peer] = [:]
    private var bound = stat()

    init(_ endpoint: control_endpoint, dispatch: @escaping (control_request, control_peer) -> Void) {
        self.endpoint = endpoint
        self.dispatch = dispatch
    }

    // Only the process already holding the machine lock may remove a socket
    // left behind by a previous generation.
    func listen() throws {
        let fd = socket(AF_UNIX, SOCK_STREAM, 0)
        guard fd >= 0 else { throw xew_error("host_resource control socket") }
        defer { if listener == nil { Darwin.close(fd) } }
        try control_endpoint.configure(fd, peer: false)
        let path = endpoint.path
        var stale = stat()
        if lstat(path, &stale) == 0 {
            guard stale.st_mode & S_IFMT == S_IFSOCK && stale.st_uid == geteuid() && unlink(path) == 0 else {
                throw xew_error("invalid_config occupied control path")
            }
        }
        guard try endpoint.address({ Darwin.bind(fd, $0, $1) }) == 0,
              lstat(path, &bound) == 0 else { throw xew_error("host_resource control bind errno=\(errno)") }
        guard chmod(path, 0o600) == 0, Darwin.listen(fd, 8) == 0 else {
            unbind()
            throw xew_error("host_resource control listen")
        }
        let source = DispatchSource.makeReadSource(fileDescriptor: fd, queue: .main)
        listener = source
        source.setEventHandler { [weak self] in self?.accept(fd) }
        source.setCancelHandler { Darwin.close(fd) }
        source.resume()
    }

    private func accept(_ fd: Int32) {
        guard listener != nil else { return }
        let client = Darwin.accept(fd, nil, nil)
        guard client >= 0 else { return }
        do { try control_endpoint.configure(client, peer: true) }
        catch { Darwin.close(client); return }
        let peer = control_peer(client, self)
        if peers.count >= 8 { peer.respond(control_reply("busy control clients", 1)); return }
        peers[client] = peer
    }

    func release(_ fd: Int32) { peers[fd] = nil }

    private func unbind() {
        var current = stat()
        if lstat(endpoint.path, &current) == 0 && current.st_dev == bound.st_dev && current.st_ino == bound.st_ino {
            _ = unlink(endpoint.path)
        }
    }

    func close() {
        guard let source = listener else { return }
        listener = nil
        source.cancel()
        unbind()
        for peer in Array(peers.values) { peer.close() }
    }
}
