// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation
import Virtualization

@MainActor
final class resident_session {
    private let instance: managed_instance
    private let background: Bool
    private var server: control_server?
    private weak var vm: vm_session?
    private var generation = ""
    private var phase = "starting"
    private var active: control_peer?
    private var stop_client: control_peer?
    private var forced = false
    private var failure: xew_error?

    init(_ instance: managed_instance, background: Bool) {
        self.instance = instance
        self.background = background
    }

    private var description: String {
        "state=\(phase) generation=\(generation) pid=\(getpid()) activity=\(active == nil ? "idle" : "busy")"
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
            client.respond(control_reply("busy command in progress", 1))
            return
        }
        switch request.action {
        case .perform:
            guard phase == "running" else { client.respond(control_reply("invalid_state paused", 1)); return }
            guard let op = agent_operation(rawValue: request.operation), op != .shutdown else {
                client.respond(control_reply("invalid_config command", 2))
                return
            }
            active = client
            client.disconnected = { [weak vm] in vm?.abort(xew_error("agent_closed client disconnected", 125)) }
            client.finished = { [weak self] in self?.active = nil }
            vm.perform(agent_request(op, request.payload)) { [weak self, weak client] _, frame, id in
                guard let self, let client else { return }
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
