// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation
import Virtualization

@MainActor
final class resident_session {
    let console: resident_console
    private let instance: managed_instance
    private let background: Bool
    private var server: control_server?
    private weak var vm: vm_session?
    private var generation = ""
    private var phase = "starting"
    private var active: control_peer?
    private var stop_client: control_peer?
    private var console_supported: Bool?
    private var forced = false
    private var failure: xew_error?

    init(_ instance: managed_instance, background: Bool) throws {
        console = try resident_console()
        self.instance = instance
        self.background = background
    }

    private var description: String {
        let activity: String
        if let active { activity = active.attached ? "console" : "busy" }
        else { activity = console.capturing ? "detached" : "idle" }
        return "state=\(phase) generation=\(generation) pid=\(getpid()) activity=\(activity)"
    }

    func ready(_ session: vm_session) throws {
        vm = session
        generation = session.session_id
        guard let lock = session.history?.machine, let endpoint = try control_endpoint(instance, locked: lock) else {
            throw xew_error("host_resource control endpoint")
        }
        let server = control_server(endpoint) { [weak self] request, client in
            self?.handle(request, client)
        }
        try server.listen()
        self.server = server
        phase = "running"
        try FileHandle.standardOutput.write(contentsOf: Data("\(description)\n".utf8))
        if background {
            // Release the launcher's readiness pipe, including its stderr end.
            let sink = open("/dev/null", O_WRONLY | O_CLOEXEC)
            guard sink >= 0 else { throw xew_error("host_resource background output") }
            defer { Darwin.close(sink) }
            guard dup2(sink, STDOUT_FILENO) >= 0 && dup2(sink, STDERR_FILENO) >= 0 else {
                throw xew_error("host_resource background output")
            }
        }
    }

    func stopping() {
        if phase != "failed" { phase = "stopping" }
    }

    func failed(_ error: xew_error) {
        failure = error
        phase = "failed"
    }

    func stop_refused() {
        phase = "running"
        stop_client?.respond(control_reply("busy return to the Xsh prompt and wait for children before stopping", 1))
        stop_client = nil
    }

    // Older XEW1 guests reject unknown operation numbers by closing the
    // channel. Negotiate before the first attachment to this generation.
    private func open_console(_ vm: vm_session, _ client: control_peer) {
        if console_supported == nil {
            vm.perform(agent_request(.query)) { [weak self, weak vm, weak client] reply, _, _ in
                guard let self, let client, let vm else { return }
                let fields = String(decoding: reply.output, as: UTF8.self).split(whereSeparator: \.isWhitespace)
                self.console_supported = reply.result == 0 && fields.contains {
                    $0.hasPrefix("capabilities=") && $0.dropFirst("capabilities=".count).split(separator: ",").contains("console")
                }
                self.open_console(vm, client)
            }
            return
        }
        guard console_supported == true else {
            active = nil
            client.respond(control_reply("unsupported_profile guest does not offer a resident console", 1))
            return
        }
        console.capture()
        // The terminal can vanish during the exchange. Finish it in order
        // so a replacement terminal can still use this generation.
        vm.perform(agent_request(.open_console)) { [weak self, weak client] reply, _, _ in
            guard let self, let client else { return }
            guard reply.result == 0 else {
                self.active = nil
                self.console.parked()
                let reason = reply.result == 6 ? "recovery_required" : "unavailable"
                client.respond(control_reply("agent \(reason)", 125))
                return
            }
            client.finished = { [weak self] in self?.active = nil }
            self.console.attach(client)
            if !client.attached { self.active = nil }
        }
    }

    private func handle(_ request: control_request, _ client: control_peer) {
        guard let vm, request.version == 1, request.payload.count <= 65536,
              request.action == .perform || (request.operation == 0 && request.payload.isEmpty) else {
            client.respond(control_reply("invalid_config control request", 2))
            return
        }
        if let expected = request.generation, expected != generation {
            client.respond(control_reply("invalid_state stale generation", 1))
            return
        }
        if request.action == .status { client.respond(control_reply(description)); return }
        guard phase == "running" || phase == "paused" else {
            client.respond(control_reply("invalid_state \(phase)", 1))
            return
        }
        guard request.action == .force || active == nil else {
            client.respond(control_reply(active?.attached == true ? "busy console attached" : "busy command in progress", 1))
            return
        }
        guard request.action == .force || request.action == .attach || !console.pending_input else {
            client.respond(control_reply("busy console input pending", 1))
            return
        }
        switch request.action {
        case .attach:
            guard phase == "running" else { client.respond(control_reply("invalid_state paused", 1)); return }
            active = client
            open_console(vm, client)
        case .perform:
            guard phase == "running" else { client.respond(control_reply("invalid_state paused", 1)); return }
            guard let op = agent_operation(rawValue: request.operation), op != .shutdown, op != .open_console else {
                client.respond(control_reply("invalid_config command", 2))
                return
            }
            active = client
            client.disconnected = { [weak vm] in vm?.abort(xew_error("agent_closed client disconnected", 125)) }
            client.finished = { [weak self] in self?.active = nil }
            vm.perform(agent_request(op, request.payload)) { [weak self, weak client] reply, frame, id in
                guard let self, let client else { return }
                if op != .ping && op != .query && reply.result != 8 { self.console.parked() }
                client.respond(control_reply(self.description, frame: frame, sequence: id))
            }
        case .pause, .resume:
            transition(request.action, client)
        case .stop:
            if phase == "paused" {
                transition(.resume, client, stopping: true)
            } else {
                phase = "stopping"
                stop_client = client
                vm.sync_and_stop()
            }
        case .force:
            phase = "stopping"
            stop_client = client
            forced = true
            vm.force(SIGTERM)
        case .status:
            break
        }
    }

    private func transition(_ action: control_action, _ client: control_peer, stopping: Bool = false) {
        let pause = action == .pause
        guard let vm, pause ? vm.machine.canPause : vm.machine.canResume else {
            client.respond(control_reply("invalid_state \(phase)", 1))
            return
        }
        phase = pause ? "pausing" : "resuming"
        let completed: (Result<Void, Error>) -> Void = { [weak self, weak vm] result in
            guard let self, let vm else { return }
            defer { vm.stop_if_ready() }
            switch result {
            case .success:
                self.phase = pause ? "paused" : "running"
                if stopping {
                    self.phase = "stopping"
                    self.stop_client = client
                    vm.sync_and_stop()
                } else {
                    client.respond(control_reply(self.description))
                }
            case .failure(let error):
                self.phase = vm.machine.state == .paused ? "paused" : "running"
                client.respond(control_reply("virtualization_error \(error_summary(error))", 1))
            }
        }
        if pause { vm.machine.pause(completionHandler: completed) }
        else { vm.machine.resume(completionHandler: completed) }
    }

    // Called after the VM and the machine file lock have been released.
    func complete(_ status: Int32) {
        console.close()
        let error = failure ?? xew_error("agent_closed VM stopped sync=unconfirmed", 125)
        active?.respond(control_reply(error.message, error.status))
        if status == 0 || (forced && status == 128 + SIGTERM) {
            let sync = forced ? "unconfirmed" : "confirmed"
            stop_client?.respond(control_reply("state=stopped generation=\(generation) sync=\(sync)"))
        } else {
            stop_client?.respond(control_reply(error.message, error.status))
        }
        server?.close()
        server = nil
    }
}
