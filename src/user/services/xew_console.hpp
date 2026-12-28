// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/channel_io.hpp>

namespace xos::xew {
// The two bootstrap processes each enumerate exactly this private sys81 pair.
// The agent controls both endpoints. Its children inherit neither endpoint.
struct console_link {
    u32 incoming{}, outgoing{};

    bool discover(bool agent) {
        channel_info a{}, b{}, extra{};
        const auto first = sdk::channel_get(0, a);
        if (first == thread_error_not_found && !agent) return true; // Standalone Xsh.
        if (first || sdk::channel_get(1, b) || sdk::channel_get(2, extra) != thread_error_not_found ||
            a.version != channel_version || b.version != channel_version ||
            a.size != sizeof(a) || b.size != sizeof(b) || !a.handle || !b.handle ||
            a.handle == b.handle || !a.peer_pid || a.peer_pid != b.peer_pid ||
            a.controller_pid != b.controller_pid || a.controller_pid != (agent ? sdk::pid() : a.peer_pid) ||
            a.rights != (agent ? channel_send : channel_receive) ||
            b.rights != (agent ? channel_receive : channel_send)) return false;
        incoming = agent ? b.handle : a.handle;
        outgoing = agent ? a.handle : b.handle;
        return true;
    }

    struct request { u64 id, deadline; }; // Zero deadline wakes or refreshes Xsh.
    struct reply { u64 id, parked; };
    static_assert(sizeof(request) == 16 && sizeof(reply) == 16);
    static u64 now() { return static_cast<u64>(sdk::syscall(sys_clock_monotonic)); }
};

enum class input_phase { parked, prompt, editor };

struct shell_gate : console_link {
    bool begin() {
        if (!discover(false)) return false;
        if (!incoming) return true;
        // Announce the parked state before touching Files or the console.
        const reply ready{0, 1};
        return !sdk::ipc_send(outgoing, &ready, sizeof(ready)) && poll(input_phase::parked) == 1;
    }

    // Only Xsh at the command prompt can park. The editor can refresh the
    // current line and explicitly refuse handoff while it owns the terminal.
    int poll(input_phase phase) {
        if (!incoming) return 0;
        bool parked = phase == input_phase::parked;
        for (;;) {
            request message{};
            const auto count = parked
                ? sdk::channel_receive_wait(incoming, &message, sizeof(message), thread_deadline_infinite)
                : sdk::ipc_recv(incoming, &message, sizeof(message));
            if (!parked && count == sdk::ipc_error_empty) return 0;
            if (count != sizeof(message) || !message.id) return -1;
            if (!message.deadline) return 1;
            // A foreground job may complete long after the host saw "busy".
            // An expired request must never suspend that later prompt.
            if (now() >= message.deadline) continue;
            const auto state = sdk::stats();
            // Files, agent, supervisor and console only. Each live or unwaited
            // child also holds a completion. No new launch can race this handoff.
            const bool idle = phase != input_phase::editor && state.tasks == 4 && state.completions == 0;
            const reply response{message.id, idle ? 1ull : 0ull};
            const auto sent = sdk::channel_send_wait(outgoing, &response, sizeof(response), message.deadline);
            if (sent == thread_error_timeout) continue;
            if (sent) return -1;
            if (idle) parked = true;
        }
    }
};

#if XOS_HOST_AGENT
inline shell_gate host_console{};
#endif

struct agent_gate : console_link {
    bool active{};

    bool begin() {
        reply ready{};
        return discover(true) &&
               sdk::channel_receive_wait(incoming, &ready, sizeof(ready), now() + 3'000'000'000ull) == sizeof(ready) &&
               !ready.id && ready.parked == 1;
    }

    bool open(u64 id) {
        const request wake{id, 0};
        const auto sent = sdk::ipc_send(outgoing, &wake, sizeof(wake));
        // A full slot while already active holds a previous refresh or an
        // expired park request that Xsh will discard when its command returns.
        if (sent && !(active && sent == sdk::ipc_error_full)) return false;
        active = true;
        return true;
    }

    bool park(u64 id) {
        if (!active) return true;
        const request message{id, now() + 1'000'000'000ull};
        if (sdk::channel_send_wait(outgoing, &message, sizeof(message), message.deadline)) return false;
        while (now() < message.deadline) {
            reply response{};
            if (sdk::channel_receive_wait(incoming, &response, sizeof(response), message.deadline) != sizeof(response))
                return false;
            if (response.id < id) continue; // A delayed reply cannot authorize a later request.
            if (response.id != id || response.parked != 1) return false;
            active = false;
            return true;
        }
        return false;
    }
};
}
