// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation

@MainActor
final class attached_terminal {
    private var status: Int32?
    private var writer: console_writer?

    private func finish(_ code: Int32) {
        guard status == nil else { return }
        status = code
        CFRunLoopStop(CFRunLoopGetMain())
    }

    private func read(_ fd: Int32, local: Bool) {
        guard status == nil else { return }
        var bytes = [UInt8](repeating: 0, count: 8192)
        let n = Darwin.read(fd, &bytes, bytes.count)
        if n < 0 && (errno == EINTR || errno == EAGAIN) { return }
        guard n > 0 else { finish(local && n == 0 ? 0 : 125); return }
        let data = Data(bytes.prefix(n))
        if local { writer?.send(data) }
        else {
            do { try FileHandle.standardOutput.write(contentsOf: data) }
            catch { finish(125) }
        }
    }

    private func relay(_ fd: Int32) throws {
        var terminal = terminal_state()
        let signals = [SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGPIPE, SIGTSTP].map { number in
            signal(number, SIG_IGN)
            let source = DispatchSource.makeSignalSource(signal: number, queue: .main)
            source.setEventHandler { [weak self] in self?.finish(number == SIGINT ? 0 : 128 + number) }
            source.resume()
            return source
        }
        defer {
            terminal.restore()
            for source in signals { source.cancel() }
        }
        try terminal.enter(attached: true)
        let keyboard = DispatchSource.makeReadSource(fileDescriptor: STDIN_FILENO, queue: .main)
        let serial = DispatchSource.makeReadSource(fileDescriptor: fd, queue: .main)
        writer = console_writer(fd) { [weak self] in self?.finish(125) }
        keyboard.setEventHandler { [weak self] in self?.read(STDIN_FILENO, local: true) }
        serial.setEventHandler { [weak self] in self?.read(fd, local: false) }
        keyboard.resume()
        serial.resume()
        while status == nil { CFRunLoopRun() }
        writer?.close()
        keyboard.cancel()
        serial.cancel()
    }

    func run(_ instance: managed_instance, optional: Bool = false) throws -> Int32? {
        let request = control_request(.attach)
        guard isatty(STDIN_FILENO) == 1 else {
            if optional { return nil }
            throw xew_error("invalid_config attach requires a terminal", 2)
        }
        guard let endpoint = try control_endpoint(instance),
              let reply = try endpoint.call(request, attached: relay) else {
            if request.generation != nil { throw xew_error("invalid_state stale generation") }
            if optional { return nil }
            throw xew_error("invalid_state no resident session")
        }
        guard reply.status == 0 else { throw xew_error(reply.message, reply.status) }
        if status == 125 { throw xew_error("console_closed resident terminal", 125) }
        return status ?? 125
    }
}
