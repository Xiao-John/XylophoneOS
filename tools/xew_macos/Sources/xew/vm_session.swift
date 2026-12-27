// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation
import Virtualization

private struct terminal_state {
    private var saved: termios?

    mutating func enter() throws {
        guard isatty(STDIN_FILENO) == 1 else { return }
        var mode = termios()
        guard tcgetattr(STDIN_FILENO, &mode) == 0 else { throw xew_error("console_closed tcgetattr") }
        saved = mode
        cfmakeraw(&mode)
        // Preserve guest Ctrl-C, Ctrl-D and Escape. Ctrl-] is a local interrupt
        // only on a TTY. Pipes retain every byte.
        mode.c_lflag |= tcflag_t(ISIG)
        mode.c_oflag |= tcflag_t(OPOST | ONLCR)
        withUnsafeMutableBytes(of: &mode.c_cc) { bytes in
            bytes[Int(VINTR)] = 0x1d
            bytes[Int(VQUIT)] = 0xff
            bytes[Int(VSUSP)] = 0xff
            bytes[Int(VDSUSP)] = 0xff
        }
        guard tcsetattr(STDIN_FILENO, TCSANOW, &mode) == 0 else { throw xew_error("console_closed tcsetattr") }
        diagnostic("Ctrl-] stops the VM forcibly. Run sync in Xsh first.")
    }

    mutating func restore() {
        if var mode = saved {
            if tcsetattr(STDIN_FILENO, TCSAFLUSH, &mode) != 0 {
                diagnostic("console_closed terminal restore failed errno=\(errno)")
            }
            saved = nil
        }
    }
}

// The default VZ queue and its delegate callbacks both use the main queue.
// A signal during start is latched until VZ permits stop.
@MainActor
final class vm_session: NSObject, @preconcurrency VZVirtualMachineDelegate {
    private let machine: VZVirtualMachine
    private var sources: [DispatchSourceSignal] = []
    private var requested_signal: Int32?
    private let request: agent_request?
    private var channel: agent_channel?
    private var answer: Result<agent_reply, xew_error>?
    private var stopping = false
    private var status: Int32?
    private let session_id = UUID().uuidString

    init(_ configuration: VZVirtualMachineConfiguration, request: agent_request?) {
        self.request = request
        machine = VZVirtualMachine(configuration: configuration)
        super.init()
        machine.delegate = self
    }

    private func event(_ message: String) {
        if request != nil && !trace_agent && !message.contains("state=failed") &&
            !message.contains("sync=unconfirmed") { return }
        diagnostic("\(message) profile=\(profile) instance=\(session_id) time_ns=\(DispatchTime.now().uptimeNanoseconds)")
    }

    private func finish(_ code: Int32, _ reason: String) {
        guard status == nil else { return }
        status = code
        event(reason)
        CFRunLoopStop(CFRunLoopGetMain())
    }

    func guestDidStop(_ virtualMachine: VZVirtualMachine) {
        guard !stopping else { return }
        finish(3, "state=stopped reason=guest_stopped sync=unconfirmed")
    }

    func virtualMachine(_ virtualMachine: VZVirtualMachine, didStopWithError error: Error) {
        finish(1, "state=failed operation=run virtualization_error \(error_summary(error))")
    }

    private func stop_if_ready() {
        guard (requested_signal != nil || answer != nil), status == nil, !stopping, machine.canStop else { return }
        stopping = true
        channel?.close()
        let code: Int32
        let reason: String
        if let number = requested_signal {
            code = 128 + number
            reason = "reason=forced_stop sync=unconfirmed"
            event("state=stopping mode=force signal=\(number)")
        } else if case .success = answer {
            code = 0
            reason = "reason=agent_stop sync=confirmed"
            event("state=stopping mode=agent")
        } else {
            code = 125
            reason = "reason=channel_failure sync=unconfirmed"
            event("state=stopping mode=force")
        }
        machine.stop { [self] error in
            if let error {
                finish(1, "state=failed operation=stop virtualization_error \(error_summary(error))")
            } else {
                finish(code, "state=stopped \(reason)")
            }
        }
    }

    func run() throws -> Int32 {
        var terminal = terminal_state()
        for number in [SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGPIPE] {
            signal(number, SIG_IGN)
            let source = DispatchSource.makeSignalSource(signal: number, queue: .main)
            source.setEventHandler { [weak self] in
                guard let self else { return }
                self.requested_signal = self.requested_signal ?? number
                self.stop_if_ready()
            }
            source.resume()
            sources.append(source)
        }
        defer {
            channel?.close()
            terminal.restore()
            for source in sources { source.cancel() }
        }
        if let request {
            let stream = agent_channel(request) { [weak self] result in
                guard let self, !self.stopping, self.status == nil else { return }
                self.answer = result
                self.stop_if_ready()
            }
            channel = stream
            try stream.start(machine)
        } else {
            try terminal.enter()
        }
        event("state=starting operation=start")
        machine.start { [self] result in
            switch result {
            case .success:
                guard status == nil else { return }
                event("state=running isa=aarch64")
                stop_if_ready()
            case .failure(let error):
                finish(1, "state=failed operation=start guest_start_failed \(error_summary(error))")
            }
        }
        while status == nil { CFRunLoopRun() }
        if let request, let answer, status == 0 || status == 125 {
            return try answer.get().deliver(request)
        }
        return status ?? 1
    }
}
