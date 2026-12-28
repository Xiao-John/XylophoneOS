// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation
import Virtualization

// One Virtio stream per boot, with at most one in-flight request. The channel
// owns wire ordering and deadlines. VM policy decides when to send shutdown.
@MainActor
final class agent_channel: NSObject, @preconcurrency VZVirtioSocketListenerDelegate {
    typealias completion = (agent_reply, Data, UInt64) -> Void
    private let listener = VZVirtioSocketListener()
    private var connection: VZVirtioSocketConnection?
    private var reader: DispatchSourceRead?
    private var writer: DispatchSourceWrite?
    private let timer = DispatchSource.makeTimerSource(queue: .main)
    private var pending: (agent_request, completion)?
    private var sequence: UInt64 = 0
    private var input = Data()
    private var output = Data()
    private var done = false
    private let ready: () -> Void
    private let failure: (xew_error) -> Void

    init(ready: @escaping () -> Void, failure: @escaping (xew_error) -> Void) {
        self.ready = ready
        self.failure = failure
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
        ready()
        return true
    }

    func perform(_ request: agent_request, then: @escaping completion) {
        guard !done, pending == nil, let fd = connection?.fileDescriptor, sequence < UInt64.max - 1 else {
            fail("agent_closed invalid command state")
            return
        }
        sequence += 1
        pending = (request, then)
        output = request.frame(sequence)
        let source = DispatchSource.makeWriteSource(fileDescriptor: fd, queue: .main)
        writer = source
        source.setEventHandler { [weak self] in self?.flush(fd) }
        source.resume()
        timer.schedule(deadline: .now() + (request.operation == .shutdown ? 10 : 45))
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
        guard count > 0, output.isEmpty, let (request, then) = pending else {
            fail("agent_closed read")
            return
        }
        input.append(contentsOf: bytes.prefix(count))
        do {
            guard let reply = try request.decode(input, id: sequence) else { return }
            if request.operation.runs_program && (reply.result == 7 || reply.result == 3) {
                fail(reply.result == 7 ? "timeout guest process" : "agent_closed wait failed")
                return
            }
            if request.operation == .shutdown && reply.result != 0 && reply.result != 8 {
                fail("disk_io guest sync failed")
                return
            }
            let frame = input
            input = Data()
            pending = nil
            timer.schedule(deadline: .distantFuture)
            then(reply, frame, sequence)
        } catch let error as xew_error { fail(error.message) }
        catch { fail("agent_closed invalid frame") }
    }

    private func fail(_ message: String) {
        guard !done else { return }
        close()
        failure(xew_error(message, 125))
    }

    func close() {
        guard !done else { return }
        done = true
        pending = nil
        timer.cancel()
        reader?.cancel()
        writer?.cancel()
        listener.delegate = nil
        connection?.close()
        connection = nil
    }
}
