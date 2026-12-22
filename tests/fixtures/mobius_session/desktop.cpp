// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../../../src/ports/aurora_desktop/session_channel.hpp"
#include "window.hpp"

namespace {
using namespace mobius::session;
using namespace xos;
class peer {
public:
    connection channel;
    response last{};
    bool request(operation action, u64 id, error expected, const char* app = "", u64 target = 0) {
        const u64 deadline = clock_ns() + operation_budget_ns(action);
        command request{action, id, deadline, channel.peer_generation(), channel.self_generation(), target, {}};
        for (u32 i = 0; app[i] && i + 1 < app_id_capacity; ++i) request.app_id[i] = app[i];
        const auto frame = encode(request);
        if (sdk::channel_send_wait(channel.outgoing(), &frame, sizeof(frame), deadline)) return false;
        if (!receive(deadline)) return false;
        const auto expected_action = action == operation::hello ? operation::hello_result :
            action == operation::launch ? operation::launch_result :
            action == operation::list_running ? operation::running_snapshot : operation::request_result;
        return last.action == expected_action && last.request_id == id && last.deadline_ns == deadline &&
               last.result == expected;
    }
    bool receive(u64 deadline) {
        response_frame frame{};
        return sdk::channel_receive_wait(channel.incoming(), &frame, sizeof(frame), deadline) == sizeof(frame) &&
               decode(frame, last) && channel.live() && last.controller_generation == channel.peer_generation() &&
               last.desktop_generation == channel.self_generation();
    }
    bool started(u64 id, const char* app) const {
        const auto& started = last.records[0];
        return last.count == 1 && started.request_id == id && same_text(started.app_id, app) &&
               started.phase == state::running && started.pid && started.generation;
    }
};

bool responsive_apps(const record (&apps)[3], ipc_channel (&gates)[3]) {
    const u64 until = clock_ns() + request_ns;
    bool replied[3]{};
    for (u32 i = 0; i < 3; ++i) {
        ipc_channel gate{};
        i64 accepted = process_error_would_block;
        while (accepted == process_error_would_block && clock_ns() < until) {
            accepted = sdk::ipc_name_try_accept(gate);
            if (accepted == process_error_would_block)
                (void)sdk::syscall(sys_sleep_until, clock_ns() + 10000000ULL);
        }
        u64 pid = 0;
        if (accepted || sdk::ipc_endpoint_peer(gate.send, pid)) return false;
        u32 index = 0;
        while (index < 3 && apps[index].pid != pid) ++index;
        if (index == 3 || replied[index]) return false;
        const u8 token = 1;
        u8 ack = 0;
        if (sdk::ipc_send(gate.send, &token, sizeof(token)) ||
            sdk::ipc_wait_until(gate.receive, ipc_wait_mode::receive, until) ||
            sdk::ipc_recv(gate.receive, &ack, sizeof(ack)) != sizeof(ack) || ack != token)
            return false;
        replied[index] = true;
        gates[index] = gate;
    }
    return true;
}

int check() {
    peer desktop;
    if (desktop.channel.adopt() || !desktop.request(operation::hello, 1, error::ok)) return 1;
    interactium::client window;
    u64 object = 0;
    if (mu1_fixture::open_window(window, object)) return 2;
    if (sdk::ipc_name_publish("mu1.fixture.gate")) return 22;
    sdk::print("MU1_FIXTURE_HELLO_WINDOW\n");
    if (!desktop.request(operation::launch, 2, error::not_found, "unknown.app")) return 3;
    if (!desktop.request(operation::launch, 3, error::ok, "xos.notes") || !desktop.started(3, "xos.notes")) return 4;
    const auto notes = desktop.last.records[0];
    if (!desktop.request(operation::launch, 3, error::ok, "xos.notes") ||
        desktop.last.records[0].pid != notes.pid || desktop.last.records[0].generation != notes.generation) return 5;
    if (!desktop.request(operation::query_request, 4, error::ok, "", 3) ||
        desktop.last.records[0].pid != notes.pid || desktop.last.records[0].generation != notes.generation) return 6;
    sdk::print("MU1_FIXTURE_REPLAY_QUERY\n");
    if (!desktop.request(operation::launch, 5, error::ok, "xos.clarke") || !desktop.started(5, "xos.clarke")) return 7;
    const auto clarke = desktop.last.records[0];
    if (!desktop.request(operation::launch, 6, error::ok, "xos.studio") || !desktop.started(6, "xos.studio")) return 8;
    const auto studio = desktop.last.records[0];
    if (studio.pid == clarke.pid || notes.pid == clarke.pid || notes.pid == studio.pid) return 9;
    if (!desktop.request(operation::launch, 7, error::resources, "friends.qt_demo") ||
        desktop.last.count != 1 || desktop.last.records[0].phase != state::failed) return 10;
    if (!desktop.request(operation::list_running, 8, error::ok) || desktop.last.count != 3) return 11;
    const record apps[]{notes, clarke, studio};
    ipc_channel gates[3]{};
    if (!responsive_apps(apps, gates)) return 17;
    if (window.configure(object, {0, 48, 48, 64, 64, interactium::flag_visible, 0},
                         clock_ns() + request_ns)) return 18;
    sdk::print("MU1_FIXTURE_AT_CAPACITY\n");
#ifdef XOS_MU1_FIXTURE_HOLD
    // The host and the test service owner can interrupt this live state.
    (void)sdk::syscall(sys_sleep_until, clock_ns() + 2'000'000'000ULL);
#endif
    const u8 token = 1;
    if (sdk::ipc_send(gates[0].send, &token, sizeof(token))) return 12;
    if (!desktop.receive(clock_ns() + request_ns) || desktop.last.action != operation::application_event) return 13;
#ifdef XOS_MU1_FIXTURE_FAULT
    constexpr auto expected = process_outcome::faulted;
#else
    constexpr auto expected = process_outcome::exited;
#endif
    const auto ended = desktop.last.records[0];
    if (desktop.last.count != 1 || ended.request_id != 3 || ended.pid != notes.pid || ended.generation != notes.generation ||
        ended.phase != state::exited || ended.outcome != u32(expected) || (expected == process_outcome::exited && ended.exit_code != 7)) return 14;
    if (!desktop.request(operation::query_request, 9, error::ok, "", 3) || desktop.last.records[0].exit_code != ended.exit_code || desktop.last.records[0].outcome != ended.outcome) return 15;
    if (!desktop.request(operation::list_running, 10, error::ok) || desktop.last.count != 2 ||
        desktop.last.records[0].pid != clarke.pid || desktop.last.records[1].pid != studio.pid) return 16;
    if (!desktop.request(operation::launch, 11, error::denied, "friends.qt_demo") ||
        desktop.last.count != 1 || desktop.last.records[0].pid || desktop.last.records[0].phase != state::failed) return 19;
    if (!desktop.request(operation::query_request, 12, error::denied, "", 11) ||
        desktop.last.records[0].pid || desktop.last.records[0].phase != state::failed) return 20;
    if (!desktop.request(operation::list_running, 13, error::ok) || desktop.last.count != 2) return 21;
    sdk::print("MU1_FIXTURE_PIN_MISMATCH_DENIED\n");
    for (u32 i = 1; i < 3; ++i) {
        u8 ack = 0;
        if (sdk::ipc_send(gates[i].send, &token, sizeof(token)) ||
            sdk::ipc_wait_until(gates[i].receive, ipc_wait_mode::receive, clock_ns() + request_ns) ||
            sdk::ipc_recv(gates[i].receive, &ack, sizeof(ack)) != sizeof(ack) || ack != token) return 23;
    }
#ifdef XOS_MU1_FIXTURE_FAULT
    sdk::print("MU1_FIXTURE_FAULT_ISOLATED\n");
#endif
    sdk::print("MU1_FIXTURE_EXIT_ISOLATED\n");
    return 0;
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    if (startup->argc != 4 || !xos::sdk::equal(argv[3], "--mu1")) return 99;
    const int result = check();
    if (result) {
        char number[]{char('0' + result / 10), char('0' + result % 10), '\n', 0};
        xos::sdk::print("MU1_FIXTURE_FAILED step="); xos::sdk::print(number);
    } else {
        xos::sdk::print("MU1_FIXTURE_PASSED\n");
    }
    return result;
}
