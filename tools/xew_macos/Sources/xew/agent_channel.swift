// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation
import Virtualization

@MainActor
final class agent_channel: NSObject, @preconcurrency VZVirtioSocketListenerDelegate {
    private let listener = VZVirtioSocketListener()
    private var connection: VZVirtioSocketConnection?
    private var reader: DispatchSourceRead?
    private var writer: DispatchSourceWrite?
    private let timer = DispatchSource.makeTimerSource(queue: .main)
    private let request: agent_request
    private var input = Data()
    private var output = Data()
    private var response: agent_reply?
    private var done = false
    private let completion: (Result<agent_reply, xew_error>) -> Void

    init(_ request: agent_request, completion: @escaping (Result<agent_reply, xew_error>) -> Void) {
        self.request = request
        self.completion = completion
        super.init()
        timer.setEventHandler { [weak self] in self?.fail("timeout") }
        timer.resume()
    }

    func start(_ machine: VZVirtualMachine) throws {
        guard let device = machine.socketDevices.first as? VZVirtioSocketDevice else {
            throw xew_error("agent_unavailable missing Virtio socket", 125)
        }
        listener.delegate = self
        device.setSocketListener(listener, forPort: 4050)
        timer.schedule(deadline: .now() + 15)
    }

    func listener(_ listener: VZVirtioSocketListener, shouldAcceptNewConnection peer: VZVirtioSocketConnection,
                  from socketDevice: VZVirtioSocketDevice) -> Bool {
        guard !done, connection == nil, peer.destinationPort == 4050, peer.sourcePort == 4051 else { return false }
        let fd = peer.fileDescriptor
        guard fd >= 0, fcntl(fd, F_SETFL, O_NONBLOCK) == 0 else { return false }
        connection = peer
        let source = DispatchSource.makeReadSource(fileDescriptor: fd, queue: .main)
        reader = source
        source.setEventHandler { [weak self] in self?.receive(fd) }
        source.resume()
        send(request.frame(1), fd: fd)
        timer.schedule(deadline: .now() + 45)
        return true
    }

    private func send(_ frame: Data, fd: Int32) {
        output = frame
        let source = DispatchSource.makeWriteSource(fileDescriptor: fd, queue: .main)
        writer = source
        source.setEventHandler { [weak self] in self?.flush(fd) }
        source.resume()
    }

    private func flush(_ fd: Int32) {
        guard !done, !output.isEmpty else { return }
        let count = output.withUnsafeBytes { Darwin.write(fd, $0.baseAddress!, $0.count) }
        if count < 0 && (errno == EAGAIN || errno == EINTR) { return }
        guard count > 0 else { fail("agent_closed write"); return }
        output.removeFirst(count)
        if output.isEmpty {
            writer?.cancel()
            writer = nil
        }
    }

    private func receive(_ fd: Int32) {
        guard !done else { return }
        var bytes = [UInt8](repeating: 0, count: 8192)
        let count = Darwin.read(fd, &bytes, bytes.count)
        if count < 0 && (errno == EAGAIN || errno == EINTR) { return }
        guard count > 0, output.isEmpty else { fail("agent_closed read"); return }
        input.append(contentsOf: bytes.prefix(count))
        do {
            if let response {
                guard let stopped = try agent_request(.shutdown).decode(input, id: 2) else { return }
                guard stopped.result == 0 else { fail("disk_io guest sync failed"); return }
                close()
                completion(.success(response))
            } else {
                guard let reply = try request.decode(input, id: 1) else { return }
                if request.operation == .exec && (reply.result == 7 || reply.result == 3) {
                    fail(reply.result == 7 ? "timeout guest process" : "agent_closed wait failed")
                    return
                }
                response = reply
                input.removeAll()
                send(agent_request(.shutdown).frame(2), fd: fd)
                timer.schedule(deadline: .now() + 10)
            }
        } catch let error as xew_error { fail(error.message) }
        catch { fail("agent_closed invalid frame") }
    }

    private func fail(_ message: String) {
        guard !done else { return }
        close()
        completion(.failure(xew_error(message, 125)))
    }

    func close() {
        guard !done else { return }
        done = true
        timer.cancel()
        reader?.cancel()
        writer?.cancel()
        listener.delegate = nil
        connection?.close()
        connection = nil
    }
}
