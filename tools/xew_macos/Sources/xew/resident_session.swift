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
    private var active: control_peer? {
        didSet { schedule_rest() }
    }
    private var current_mib: UInt32 = 0
    private var working_mib: UInt32 = 0
    private var free_before: UInt32 = 0
    private var free_after: UInt32 = 0
    private let idle_mib: UInt32
    private let idle_seconds: Int
    private let stop_on_idle: Bool
    private let pressure_policy: String
    private var pressure_source: DispatchSourceMemoryPressure?
    private var pressure: DispatchSource.MemoryPressureEvent = .normal
    private var pressure_handled = false
    private var idle_task: Task<Void, Never>?
    private var waiting: (control_request, control_peer)?
    private var stop_client: control_peer?
    private var forced = false
    private var failure: xew_error?

    init(_ instance: managed_instance, background: Bool) throws {
        let environment = ProcessInfo.processInfo.environment
        let action = environment["XEW_IDLE_ACTION"] ?? "pause"
        guard action == "pause" || action == "stop" else { throw xew_error("invalid_config XEW_IDLE_ACTION=pause|stop") }
        stop_on_idle = action == "stop"
        guard let seconds = Int(environment["XEW_IDLE_SECONDS"] ?? "5"),
              (0...86400).contains(seconds) else { throw xew_error("invalid_config XEW_IDLE_SECONDS=0...86400") }
        guard let idle = UInt32(environment["XEW_IDLE_MEMORY_MIB"] ?? "512"),
              idle == 0 || (512...49152).contains(idle) else { throw xew_error("invalid_config XEW_IDLE_MEMORY_MIB") }
        pressure_policy = environment["XEW_MEMORY_PRESSURE"] ?? "auto"
        guard ["auto", "balloon", "off"].contains(pressure_policy) else {
            throw xew_error("invalid_config XEW_MEMORY_PRESSURE=auto|balloon|off")
        }
        idle_mib = idle
        idle_seconds = seconds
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
        current_mib = session.maximum_mib
        working_mib = current_mib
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
        observe_pressure()
        phase = "running"
        schedule_rest()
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

    private func observe_pressure() {
        guard pressure_policy != "off" else { return }
        let source = DispatchSource.makeMemoryPressureSource(eventMask: [.normal, .warning, .critical], queue: .main)
        pressure_source = source
        source.setEventHandler { [weak self] in
            guard let self, let event = self.pressure_source?.data else { return }
            self.pressure_changed(event)
        }
        source.activate()
    }

    private func pressure_changed(_ event: DispatchSource.MemoryPressureEvent) {
        pressure = event.contains(.critical) ? .critical : event.contains(.warning) ? .warning : .normal
        pressure_handled = false
        schedule_rest()
    }

    private var release_instance: Bool { pressure == .critical && pressure_policy == "auto" }

    // Only sleep a parked agent. An attached or detached shell may have
    // background jobs, and input may still be on its way to the guest.
    private func schedule_rest() {
        idle_task?.cancel()
        idle_task = nil
        guard let vm, active == nil, !console.capturing else { return }
        let urgent = pressure != .normal && !pressure_handled &&
            (release_instance || ((!stop_on_idle || idle_seconds == 0) && current_mib > 512 && !vm.machine.memoryBalloonDevices.isEmpty))
        guard (phase == "running" && idle_seconds > 0) ||
              (urgent && (phase == "running" || phase == "asleep")) else { return }
        let seconds = urgent ? 1 : idle_seconds
        idle_task = Task { [weak self] in
            do { try await Task.sleep(for: .seconds(seconds)) } catch { return }
            guard !Task.isCancelled, let self else { return }
            if urgent && self.phase == "asleep" { self.reclaim_asleep() }
            else { self.rest(urgent: urgent) }
        }
    }

    // VZ needs a running guest to service either the balloon or Files sync.
    // A request arriving during resume takes precedence over reclamation.
    private func reclaim_asleep() {
        guard let vm, vm.machine.canResume else { return }
        phase = "waking"
        vm.machine.resume { [weak self, weak vm] result in
            guard let self, let vm, self.phase == "waking" else { return }
            if case .failure(let error) = result {
                self.phase = "asleep"
                self.waiting?.1.respond(control_reply("virtualization_error \(error_summary(error))", 1))
                self.waiting = nil
            } else if self.waiting != nil {
                self.restore_working_set(vm)
            } else if self.pressure == .normal {
                self.phase = "sleeping"
                self.pause_idle(vm)
            } else {
                self.phase = "running"
                self.rest(urgent: true)
            }
            vm.stop_if_ready()
        }
    }

    private func memory_status(_ vm: vm_session) -> String {
        let enabled = !vm.machine.memoryBalloonDevices.isEmpty
        return "balloon=\(enabled ? "on" : "off") memory_mib=\(current_mib) maximum_mib=\(vm.maximum_mib) working_mib=\(working_mib) loan_pages=\((vm.maximum_mib - current_mib) * 256) free_before=\(free_before) free_after=\(free_after) pressure=\(pressure.rawValue)"
    }

    private func resize(_ vm: vm_session, _ target: UInt32, then: @escaping () -> Void) {
        guard target != current_mib else { then(); return }
        guard let device = vm.machine.memoryBalloonDevices.first as? VZVirtioTraditionalMemoryBalloonDevice else {
            vm.abort(xew_error("unsupported_profile balloon", 125))
            return
        }
        let pages = (vm.maximum_mib - target) * 256
        device.targetVirtualMachineMemorySize = UInt64(target) << 20
        var data = Data()
        data.put(pages)
        vm.perform(agent_request(.memory, data)) { [weak self, weak vm] reply, _, _ in
            guard let self, let vm else { return }
            guard reply.result == 0, reply.output.count == 12 else {
                vm.abort(xew_error("balloon unconfirmed", 125))
                return
            }
            let actual: UInt32 = reply.output.number(0)
            let previous = (vm.maximum_mib - self.current_mib) * 256
            // A fragmented guest may have fewer aligned free extents than
            // requested. Deflation must always return the exact target.
            guard actual == pages || (pages > previous && actual >= previous && actual < pages && actual % 256 == 0) else {
                vm.abort(xew_error("balloon invalid page count", 125))
                return
            }
            self.current_mib = vm.maximum_mib - actual / 256
            if actual != pages { device.targetVirtualMachineMemorySize = UInt64(self.current_mib) << 20 }
            self.free_before = reply.output.number(4)
            self.free_after = reply.output.number(8)
            then()
        }
    }

    private func rest(urgent: Bool) {
        guard let vm, phase == "running", active == nil, !console.capturing else { return }
        guard !console.pending_input else { schedule_rest(); return }
        if urgent { pressure_handled = true }
        let should_stop = urgent ? release_instance : stop_on_idle
        if should_stop {
            phase = "stopping"
            vm.sync_and_stop()
            return
        }
        guard vm.machine.canPause else { schedule_rest(); return }
        phase = "sleeping"
        let limit: UInt32 = urgent ? 512 : idle_mib
        let target = limit == 0 || vm.machine.memoryBalloonDevices.isEmpty ? current_mib : min(current_mib, limit)
        resize(vm, target) { [weak self, weak vm] in
            guard let self, let vm, self.phase == "sleeping" else { return }
            self.pause_idle(vm)
        }
    }

    private func pause_idle(_ vm: vm_session) {
        vm.machine.pause { [weak self, weak vm] _ in
            guard let self, let vm, self.phase == "sleeping" else { return }
            self.phase = vm.machine.state == .paused ? "asleep" : "running"
            if self.phase == "running" {
                self.phase = "waking"
                self.restore_working_set(vm)
                return
            }
            self.schedule_rest()
            if let (request, peer) = self.waiting {
                self.waiting = nil
                if !peer.closed { self.handle(request, peer) }
            }
            vm.stop_if_ready()
        }
    }

    private func wake(_ request: control_request, _ client: control_peer, _ vm: vm_session) {
        phase = "waking"
        waiting = (request, client)
        vm.machine.resume { [weak self, weak vm] result in
            guard let self, let vm, self.phase == "waking", let (_, peer) = self.waiting else { return }
            if case .failure(let error) = result {
                self.waiting = nil
                self.phase = "asleep"
                peer.respond(control_reply("virtualization_error \(error_summary(error))", 1))
                vm.stop_if_ready()
            } else {
                self.restore_working_set(vm)
            }
        }
    }

    private func restore_working_set(_ vm: vm_session) {
        resize(vm, working_mib) { [weak self, weak vm] in
            guard let self, let vm, self.phase == "waking" else { return }
            self.phase = "running"
            self.pressure_handled = false
            self.schedule_rest()
            defer { vm.stop_if_ready() }
            guard let (next, peer) = self.waiting else { return }
            self.waiting = nil
            guard !peer.closed else { return }
            if next.action == .resume { peer.respond(control_reply(self.description)) }
            else { self.handle(next, peer) }
        }
    }

    func stopping() {
        idle_task?.cancel()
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
        schedule_rest()
    }

    private func open_console(_ vm: vm_session, _ client: control_peer) {
        console.capture()
        // The terminal can vanish during the exchange. Finish it in order
        // so a replacement terminal can still use this generation.
        vm.perform(agent_request(.open_console)) { [weak self, weak client] reply, _, _ in
            guard let self, let client else { return }
            guard reply.result == 0 else {
                self.active = nil
                self.console.parked()
                self.schedule_rest()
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
              request.action == .perform || ((request.action == .memory || request.operation == 0) && request.payload.isEmpty) else {
            client.respond(control_reply("invalid_config control request", 2))
            return
        }
        if let expected = request.generation, expected != generation {
            client.respond(control_reply("invalid_state stale generation", 1))
            return
        }
        if request.action == .status { client.respond(control_reply(description)); return }
        if request.action == .memory && request.operation == 0 {
            client.respond(control_reply(memory_status(vm)))
            return
        }
        if phase == "sleeping" || phase == "waking" {
            if waiting == nil { waiting = (request, client) }
            else { client.respond(control_reply("busy wake in progress", 1)) }
            return
        }
        if phase == "paused" && request.action == .resume && current_mib != working_mib {
            wake(request, client, vm)
            return
        }
        if phase == "asleep" {
            if request.action == .pause {
                phase = "paused"
                client.respond(control_reply(description))
                return
            }
            if request.action != .force { wake(request, client, vm); return }
            phase = "paused"
        }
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
        case .memory:
            let target = request.operation
            guard phase == "running", !console.capturing else { client.respond(control_reply("busy memory", 1)); return }
            guard !vm.machine.memoryBalloonDevices.isEmpty, target >= 512, target <= vm.maximum_mib else {
                client.respond(control_reply("invalid_config memory", 1)); return
            }
            active = client
            resize(vm, target) { [weak self, weak vm] in
                guard let self, let vm else { return }
                self.working_mib = self.current_mib
                self.active = nil
                client.respond(control_reply(self.memory_status(vm), self.current_mib == target ? 0 : 1))
            }
        case .attach:
            guard phase == "running" else { client.respond(control_reply("invalid_state paused", 1)); return }
            active = client
            vm.supports("console") { [weak self, weak vm, weak client] available in
                guard let self, let client, let vm else { return }
                guard available else {
                    self.active = nil
                    client.respond(control_reply("unsupported_profile guest does not offer a resident console", 1))
                    return
                }
                self.open_console(vm, client)
            }
        case .perform:
            guard phase == "running" else { client.respond(control_reply("invalid_state paused", 1)); return }
            guard let op = agent_operation(rawValue: request.operation), op != .shutdown, op != .open_console, op != .memory else {
                client.respond(control_reply("invalid_config command", 2))
                return
            }
            active = client
            client.disconnected = { [weak vm] in vm?.abort(xew_error("agent_closed client disconnected", 125)) }
            client.finished = { [weak self] in self?.active = nil }
            let submit = { [weak self, weak vm, weak client] in
                vm?.perform(agent_request(op, request.payload)) { [weak self, weak client] reply, frame, id in
                    guard let self, let client else { return }
                    if op != .ping && op != .query && reply.result != 8 { self.console.parked() }
                    client.respond(control_reply(self.description, frame: frame, sequence: id))
                }
            }
            if op == .exec_stdin {
                vm.supports("stdin") { [weak client] available in
                    if available { submit() }
                    else { client?.respond(control_reply("unsupported_profile guest does not offer stdin", 1)) }
                }
            } else {
                submit()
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
            defer { self.schedule_rest(); vm.stop_if_ready() }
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
        pressure_source?.cancel()
        pressure_source = nil
        idle_task?.cancel()
        waiting?.1.respond(control_reply("agent_closed VM stopped", 125))
        waiting = nil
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
