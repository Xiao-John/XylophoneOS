// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../src/ports/aurora_desktop/session_client.hpp"
#include <cstdio>
#include <cstdlib>

namespace {
using namespace mobius::session;
unsigned checks = 0;
void check(bool value, const char* reason) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL %s\n", reason);
        std::exit(1);
    }
}

// The production SDK, channel discovery, client and wire run against a
// deterministic clock and a pair of bounded, nonblocking transport endpoints.
struct fake_controller {
    u64 now = 1000;
    u64 generation = 2;
    bool full = false;
    bool bad_hello = false;
    bool readable = false;
    unsigned launches = 0;
    command last{};
    response_frame incoming{};

    response result(operation action) const {
        return {action, last.request_id, last.deadline_ns, generation, 1, error::ok, 0, {}};
    }
    void deliver(response value) {
        incoming = encode(value);
        readable = true;
    }
} peer;

void late_snapshot() {
    client desktop;
    check(!desktop.open(), "snapshot client handshake");
    response reply{};
    u64 reconcile = 0;
    check(desktop.request(operation::list_running) && !desktop.poll(reply, reconcile),
          "submit snapshot before UI delay");
    peer.deliver(peer.result(operation::running_snapshot));
    peer.now += request_ns;
    check(desktop.poll(reply, reconcile) == i64(error::timeout) && !reconcile && !desktop.busy(),
          "snapshot expires before queued reply is read");
    check(desktop.request(operation::list_running), "request fresh snapshot");
    check(!desktop.poll(reply, reconcile) && desktop.connected() && desktop.busy() && !peer.readable,
          "expired snapshot is drained without completing the fresh request");
    const auto fresh = peer.result(operation::running_snapshot);
    peer.deliver(fresh);
    check(desktop.poll(reply, reconcile) == 1 && !desktop.busy() && reply.request_id == fresh.request_id,
          "fresh snapshot completes the pending request");
    peer.deliver(fresh);
    check(desktop.poll(reply, reconcile) == i64(error::closed) && !desktop.connected(),
          "duplicate snapshot before its deadline still disconnects");
}

void exercise() {
    client desktop;
    check(!desktop.open(), "authenticated startup");
    response reply{};
    u64 reconcile = 0;

    peer.full = true;
    check(desktop.request(operation::launch, "xos.notes"), "enqueue first launch");
    check(!desktop.poll(reply, reconcile), "queue full leaves request pending");
    peer.now += launch_ns;
    check(desktop.poll(reply, reconcile) == i64(error::timeout) && !reconcile && !peer.launches,
          "unsent timeout causes no launch or reconciliation");

    peer.full = false;
    check(desktop.request(operation::launch, "xos.notes"), "enqueue second launch");
    check(!desktop.poll(reply, reconcile) && peer.launches == 1, "launch sent once");
    const u64 launch_id = peer.last.request_id;
    auto late = peer.result(operation::launch_result);
    late.result = error::not_found;
    peer.deliver(late);
    peer.now += launch_ns;
    check(desktop.poll(reply, reconcile) == i64(error::unknown_outcome) && reconcile == launch_id,
          "expired submitted launch must be queried");
    check(desktop.request(operation::query_request, nullptr, launch_id), "queue reconciliation");
    check(!desktop.poll(reply, reconcile) && desktop.busy() && peer.last.target == launch_id,
          "late launch reply does not complete the query");
    auto answer = peer.result(operation::request_result);
    answer.count = 1;
    answer.records[0] = {launch_id, 12, 1, state::running, 0, 0, 0, "xos.notes"};
    peer.deliver(answer);
    check(desktop.poll(reply, reconcile) == 1 && !desktop.busy() && peer.launches == 1,
          "reconciliation reports the admitted launch without resubmitting it");

    check(desktop.request(operation::list_running) && !desktop.poll(reply, reconcile),
          "submit running-app snapshot");
    auto snapshot = peer.result(operation::running_snapshot);
    snapshot.count = 1;
    snapshot.records[0] = answer.records[0];
    peer.deliver(snapshot);
    check(desktop.poll(reply, reconcile) == 1 && !desktop.busy() && reply.records[0].pid == 12,
          "snapshot reports a running application");
    check(!desktop.request(operation::list_running, "xos.notes"), "snapshot rejects app arguments");

    check(desktop.request(operation::launch, "xos.clarke"), "enqueue pending launch");
    check(!desktop.poll(reply, reconcile) && peer.launches == 2, "pending launch sent");
    auto event = answer;
    event.action = operation::application_event;
    event.request_id = launch_id;
    event.records[0].phase = state::exited;
    peer.deliver(event);
    check(desktop.poll(reply, reconcile) == 1 && desktop.busy(), "event preserves unrelated request");

    auto wrong = peer.result(operation::request_result);
    wrong.result = error::not_found;
    peer.deliver(wrong);
    check(desktop.poll(reply, reconcile) == i64(error::unknown_outcome) &&
          reconcile == peer.last.request_id && !desktop.connected(),
          "wrong reply operation disconnects and preserves launch uncertainty");
}
}

xos::i64 xos::sdk::syscall(u64 number, u64 first, u64 second, u64 third) {
    if (number == sys_clock_monotonic) return i64(peer.now);
    if (number == sys_observe) {
        const auto& request = *reinterpret_cast<const observe_native::request*>(first);
        auto& result = *reinterpret_cast<observe_native::snapshot*>(second);
        result.pid = request.kind == observe_native::query::service ? 8 : 9;
        result.parent_pid = 8;
        result.image_generation = request.kind == observe_native::query::service ? peer.generation : 1;
        return 0;
    }
    if (number == sys_channel) {
        if (first == u64(channel_action::wait) || first == u64(channel_action::close)) return 0;
        if (first == u64(channel_action::enumerate)) {
            if (second >= 2) return thread_error_not_found;
            *reinterpret_cast<channel_info*>(third) = {channel_version, sizeof(channel_info), u32(10 + second),
                                                        second ? channel_send : channel_receive, 8, 8};
            return 0;
        }
    }
    if (number == 4) { // sdk::ipc_send
        if (peer.full) return ipc_error_full;
        check(first == 11 && third == sizeof(request_frame), "outgoing frame");
        check(decode(*reinterpret_cast<const request_frame*>(second), peer.last), "valid outgoing request");
        if (peer.last.action == operation::hello) {
            auto hello = peer.result(operation::hello_result);
            if (peer.bad_hello) ++hello.controller_generation;
            peer.deliver(hello);
        }
        if (peer.last.action == operation::launch) ++peer.launches;
        return 0;
    }
    if (number == 5) { // sdk::ipc_recv
        if (!peer.readable) return ipc_error_empty;
        check(first == 10 && third == sizeof(response_frame), "incoming frame");
        *reinterpret_cast<response_frame*>(second) = peer.incoming;
        peer.readable = false;
        return sizeof(response_frame);
    }
    std::abort();
}

int main() {
    exercise();
    peer = {};
    late_snapshot();
    peer = {};
    peer.bad_hello = true;
    client bad;
    check(bad.open() && !bad.connected(), "hello with wrong generation closes channel");
    peer.bad_hello = false;
    client changed;
    check(!changed.open(), "fresh client handshake");
    ++peer.generation;
    response reply{};
    u64 reconcile = 0;
    check(changed.poll(reply, reconcile) == i64(error::closed) && !changed.connected(),
          "controller generation change closes idle client");
    std::printf("MOBIUS_SESSION_CHECKS=%u\n", checks);
}
