// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation
import Virtualization

struct terminal_state {
    private var saved: termios?

    mutating func enter(attached: Bool = false) throws {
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
        diagnostic(attached ? "Ctrl-] detaches this terminal. The VM keeps running."
                            : "Ctrl-] stops the VM forcibly. Run sync in Xsh first.")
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
    let machine: VZVirtualMachine
    private let resident: resident_session?
    private var sources: [DispatchSourceSignal] = []
    private var requested_signal: Int32?
    private let request: agent_request?
    private var channel: agent_channel?
    private var answer: Result<agent_reply, xew_error>?
    private var capabilities: Set<String>?
    private var sync_confirmed = false
    private var stopping = false
    private var status: Int32?
    let history: exit_history?
    let session_id: String
    private let resources: String
    let maximum_mib: UInt32

    init(_ configuration: VZVirtualMachineConfiguration, request: agent_request?,
         resident: resident_session?, history: exit_history?) {
        maximum_mib = UInt32(configuration.memorySize >> 20)
        self.history = history
        self.session_id = (history?.generation ?? UUID()).uuidString
        self.resident = resident
        self.request = request
        resources = "cpus=\(configuration.cpuCount) memory_mib=\(configuration.memorySize >> 20)"
        machine = VZVirtualMachine(configuration: configuration)
        super.init()
        machine.delegate = self
    }

    private func event(_ message: String) {
        if (request != nil || resident != nil) && !trace_agent && !message.contains("state=failed") &&
            !message.contains("sync=unconfirmed") { return }
        diagnostic("\(message) profile=\(profile) instance=\(session_id) time_ns=\(DispatchTime.now().uptimeNanoseconds)")
    }

    private func finish(_ code: Int32, _ reason: exit_reason, _ message: String) {
        guard status == nil else { return }
        status = code
        do { try history?.save(reason, code) }
        catch {
            let failure = xew_error("disk_io cannot publish exit record")
            resident?.failed(failure)
            diagnostic(failure.message)
            status = failure.status
        }
        event(message)
        CFRunLoopStop(CFRunLoopGetMain())
    }

    func guestDidStop(_ virtualMachine: VZVirtualMachine) {
        guard !stopping else { return }
        finish(3, .guest_stopped, "state=stopped reason=guest_stopped sync=unconfirmed")
    }

    func virtualMachine(_ virtualMachine: VZVirtualMachine, didStopWithError error: Error) {
        finish(1, .virtualization_error, "state=failed operation=run virtualization_error \(error_summary(error))")
    }

    func force(_ number: Int32) {
        requested_signal = requested_signal ?? number
        stop_if_ready()
    }

    func abort(_ error: xew_error) {
        guard !stopping, status == nil else { return }
        resident?.failed(error)
        answer = .failure(error)
        stop_if_ready()
    }

    func perform(_ command: agent_request, then: @escaping agent_channel.completion) {
        guard let channel, !stopping, status == nil else { return }
        channel.perform(command, then: then)
    }

    // Older guests close the connection on an unknown opcode. Query once
    // per VM generation before sending any optional operation.
    func supports(_ name: String, then: @escaping (Bool) -> Void) {
        if let capabilities { then(capabilities.contains(name)); return }
        perform(agent_request(.query)) { [weak self] reply, _, _ in
            guard let self else { return }
            let available = reply.capabilities
            self.capabilities = available
            then(available.contains(name))
        }
    }

    func sync_and_stop(_ response: Result<agent_reply, xew_error>? = nil) {
        perform(agent_request(.shutdown)) { [weak self] ack, _, _ in
            guard let self else { return }
            if ack.result == 8, let resident = self.resident {
                resident.stop_refused()
                return
            }
            guard ack.result == 0 else { self.abort(xew_error("disk_io guest sync failed", 125)); return }
            self.sync_confirmed = true
            self.answer = response ?? .success(ack)
            self.stop_if_ready()
        }
    }

    private func connected() {
        if let request {
            if request.operation == .exec_stdin {
                supports("stdin") { [weak self] available in
                    guard available else {
                        self?.sync_and_stop(.failure(xew_error("unsupported_profile guest does not offer stdin")))
                        return
                    }
                    self?.run_once(request)
                }
            } else {
                run_once(request)
            }
        } else if let resident {
            perform(agent_request(.ping)) { [weak self] reply, _, _ in
                guard let self else { return }
                guard reply.result == 0 && reply.output == Data("pong\n".utf8) else {
                    self.abort(xew_error("agent_unavailable invalid greeting", 125))
                    return
                }
                do { try resident.ready(self) }
                catch let error as xew_error { self.abort(error) }
                catch { self.abort(xew_error("host_resource resident startup", 1)) }
            }
        }
    }

    private func run_once(_ request: agent_request) {
        perform(request) { [weak self] reply, _, _ in self?.sync_and_stop(.success(reply)) }
    }

    func stop_if_ready() {
        guard (requested_signal != nil || answer != nil), status == nil, !stopping, machine.canStop else { return }
        stopping = true
        resident?.stopping()
        channel?.close()
        let code: Int32
        let reason: exit_reason
        if let number = requested_signal {
            code = 128 + number
            reason = .forced_stop
            event("state=stopping mode=force signal=\(number)")
        } else if sync_confirmed {
            code = 0
            reason = .agent_stop
            event("state=stopping mode=agent")
        } else {
            code = 125
            reason = .channel_failure
            event("state=stopping mode=force")
        }
        machine.stop { [self] error in
            if let error {
                finish(1, .stop_failed, "state=failed operation=stop virtualization_error \(error_summary(error))")
            } else {
                let sync = reason == .agent_stop ? "confirmed" : "unconfirmed"
                finish(code, reason, "state=stopped reason=\(reason.rawValue) sync=\(sync)")
            }
        }
    }

    func run() throws -> Int32 {
        var terminal = terminal_state()
        for number in [SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGPIPE] {
            signal(number, SIG_IGN)
            let source = DispatchSource.makeSignalSource(signal: number, queue: .main)
            source.setEventHandler { [weak self] in
                self?.force(number)
            }
            source.resume()
            sources.append(source)
        }
        defer {
            channel?.close()
            terminal.restore()
            for source in sources { source.cancel() }
        }
        if request != nil || resident != nil {
            let stream = agent_channel(ready: { [weak self] in self?.connected() },
                                       failure: { [weak self] in self?.abort($0) })
            channel = stream
            try stream.start(machine)
        } else {
            try terminal.enter()
        }
        try history?.save(.incomplete)
        event("state=starting operation=start")
        machine.start { [self] result in
            switch result {
            case .success:
                guard status == nil else { return }
                event("state=running isa=aarch64 \(resources)")
                stop_if_ready()
            case .failure(let error):
                finish(1, .start_failed, "state=failed operation=start guest_start_failed \(error_summary(error))")
            }
        }
        while status == nil { CFRunLoopRun() }
        if let request, let answer, status == 0 || status == 125 {
            return try answer.get().deliver(request)
        }
        if resident != nil, case .failure(let error) = answer { diagnostic(error.message) }
        return status ?? 1
    }
}
