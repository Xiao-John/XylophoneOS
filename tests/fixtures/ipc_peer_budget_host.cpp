// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <xos/sdk.hpp>

namespace fixture {
using namespace xos;
constexpr u32 max_endpoints = 16, file_message_bytes = 4096;
constexpr i64 pipe_error_broken = ipc_error_broken;
#include "peer_budget_records.inc"
// Address spaces and process inventory are harness seams. Endpoint allocation,
// authorization, generation checks, domain selection and sys84 dispatch below
// are extracted unchanged from production tasks.cpp.
struct process_record {
    task_state state;
    u64 pid, parent, image_generation, budget_mask;
    bool closing, replacement_pending;
};
process_record tasks[4];
process_record* current;
process_record* active_process() { return current; }
endpoint_record endpoints[max_endpoints];
ipc_connection_record ipc_connections[4];
ipc_name_record ipc_names[4];
process_budget_domain process_budgets[32];
u64 next_endpoint_handle = 1;
bool readable = true, writable = true;
u32 copies = 0, wakes = 0;
bool user_range_ok(u64 address, u64 size, bool write) {
    assert(size == sizeof(ipc_peer_budget_snapshot) || size == sizeof(ipc_channel) || size == sizeof(u64));
    return address && (write ? writable : readable);
}
void copy_from_user(void* output, u64 input, u64 size) { std::memcpy(output, reinterpret_cast<void*>(input), size); }
void copy_to_user(u64 output, const void* input, u64 size) {
    ++copies; std::memcpy(reinterpret_cast<void*>(output), input, size);
}
bool budget_admit(const process_record&, process_budget_vector) { return true; }
void wake_ipc_waiters(u32, i64) { ++wakes; }
void wake_ipc_acceptors(u64, i64) {}
#include "peer_budget_implementation.inc"

ipc_peer_budget_snapshot request() {
    ipc_peer_budget_snapshot value{};
    value.version = ipc_peer_budget_version; value.size = sizeof(value); return value;
}
i64 raw(u64 handle, ipc_peer_budget_snapshot& value) {
    return dispatch(static_cast<u64>(ipc_endpoint_action::query_peer_budget), handle,
                    reinterpret_cast<u64>(&value));
}
void denied(u64 handle, ipc_peer_budget_snapshot value, i64 error) {
    const auto original = value; const auto count = copies;
    assert(raw(handle, value) == error);
    assert(!std::memcmp(&value, &original, sizeof(value)) && count == copies);
}
ipc_channel setup() {
    for (auto& item : tasks) item = {};
    for (auto& item : endpoints) item = {};
    for (auto& item : process_budgets) item = {};
    for (auto& item : ipc_connections) item = {};
    for (auto& item : ipc_names) item = {};
    tasks[0] = {task_state::running, 10, 1, 2, 0, false, false};
    tasks[1] = {task_state::ready, 20, 10, 5, 0, false, false};
    tasks[2] = {task_state::ready, 30, 1, 3, 0, false, false};
    current = &tasks[0]; readable = writable = true; copies = wakes = 0;
    ipc_channel channel{}, other{};
    assert(create_generic_channel(10, 20, 10, channel, other));
    assert(channel.send == other.receive && channel.receive == other.send);
    return channel;
}
void identity_and_ancestors() {
    const auto channel = setup();
    auto value = request(); assert(!raw(channel.send, value));
    assert(value.peer_pid == 20 && value.image_generation == 5 && !value.domain_count);
    for (const auto id : value.domain_ids) assert(!id);
    tasks[1].budget_mask = (u64{1} << 31) | (u64{1} << 7) | 1;
    process_budgets[31].id = 41; process_budgets[7].id = 2; process_budgets[0].id = 19;
    value = request(); assert(!raw(channel.receive, value));
    assert(value.domain_count == 3 && value.domain_ids[0] == 2 && value.domain_ids[1] == 19 && value.domain_ids[2] == 41);
    for (u32 i = 3; i < ipc_peer_budget_max_domains; ++i) assert(!value.domain_ids[i]);
    // A nested restriction adds its domain; it never hides the outer domains.
    tasks[1].budget_mask |= 2; process_budgets[1].id = 55;
    assert(!sdk::ipc_endpoint_peer_budget(channel.send, value) && value.domain_count == 4 && value.domain_ids[3] == 55);
    current = &tasks[1]; value = request(); assert(!raw(channel.send, value));
    assert(value.peer_pid == 10 && value.image_generation == 2 && !value.domain_count);
    current = &tasks[0]; tasks[1].budget_mask = 0xffffffffull;
    for (u32 i = 0; i < 32; ++i) process_budgets[i].id = 64 - i;
    value = request(); assert(!raw(channel.send, value) && value.domain_count == 32);
    for (u32 i = 0; i < 32; ++i) assert(value.domain_ids[i] == 33 + i);
    std::puts("PASS IPC peer budget: both endpoint directions, no-domain peer, all ancestors, slot reuse ordering and 32 domains");
}
void format_and_authority() {
    const auto channel = setup();
    for (u32 field = 0; field < 7; ++field) {
        auto value = request();
        if (field == 0) ++value.version;
        else if (field == 1) --value.size;
        else if (field == 2) value.peer_pid = 20;
        else if (field == 3) value.image_generation = 5;
        else if (field == 4) value.domain_count = 1;
        else if (field == 5) value.reserved = 1;
        else value.domain_ids[31] = 42;
        denied(channel.send, value, process_error_invalid);
    }
    readable = false; denied(channel.send, request(), process_error_invalid); readable = true;
    writable = false; denied(channel.send, request(), process_error_invalid); writable = true;
    denied(0, request(), process_error_denied);
    denied(u64{1} << 32 | channel.send, request(), process_error_denied);
    current = &tasks[2]; denied(channel.send, request(), process_error_denied); current = &tasks[0];
    endpoint_for(channel.send)->generic = false; denied(channel.send, request(), process_error_denied);
    endpoint_for(channel.send)->generic = true;
    auto untouched = request(); untouched.peer_pid = 0xfeed; const auto original = untouched;
    assert(sdk::ipc_endpoint_peer_budget(0, untouched) == process_error_denied);
    assert(!std::memcmp(&untouched, &original, sizeof(original)));
    tasks[1].budget_mask = 1; denied(channel.send, request(), process_error_state);
    process_budgets[0].id = 9; tasks[1].budget_mask |= u64{1} << 32;
    denied(channel.send, request(), process_error_state);
    tasks[1].budget_mask = 3; process_budgets[1].id = 9;
    denied(channel.send, request(), process_error_state);
    std::puts("PASS IPC peer budget: strict input, foreign/non-generic/stale token denial, invalid domain state and unchanged output");
}
void lifecycle() {
    const auto channel = setup();
    for (const auto state : {task_state::free, task_state::building, task_state::dead}) {
        tasks[1].state = state; denied(channel.send, request(), process_error_denied);
    }
    tasks[1].state = task_state::ready;
    tasks[1].closing = true; denied(channel.send, request(), process_error_denied); tasks[1].closing = false;
    tasks[1].replacement_pending = true; denied(channel.send, request(), process_error_denied); tasks[1].replacement_pending = false;
    ++tasks[1].image_generation; denied(channel.send, request(), process_error_denied); --tasks[1].image_generation;
    ++tasks[0].image_generation; denied(channel.receive, request(), process_error_denied); --tasks[0].image_generation;
    // The same production teardown is used by successful exec and exit/fault.
    revoke_generic_ipc_process(20); assert(wakes == 2);
    denied(channel.send, request(), process_error_denied); denied(channel.receive, request(), process_error_denied);
    ++tasks[1].image_generation;
    ipc_channel next{}, peer{}; assert(create_generic_channel(10, 20, 10, next, peer));
    assert(next.send != channel.send && next.receive != channel.receive);
    auto value = request(); assert(!raw(next.send, value) && value.image_generation == 6);
    assert(!dispatch(static_cast<u64>(ipc_endpoint_action::close), next.receive, 0));
    denied(next.send, request(), process_error_denied);
    std::puts("PASS IPC peer budget: live peer and current image required, exec/exit teardown, reconnect and peer close");
}
}
namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    assert(number == sys_ipc_endpoint); return fixture::dispatch(first, second, third);
}
}
int main() {
    fixture::identity_and_ancestors(); fixture::format_and_authority(); fixture::lifecycle();
}
