// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Execute the real recipient and SDK helpers. The boundary deliberately leaves
// its final result unread until its next receive, then models the parent's ACK.
// Closing the pair drops pending data, as sys84 close and process exit require.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifndef XOS_DELEGATION_PROBE_SOURCE
#define XOS_DELEGATION_PROBE_SOURCE "delegation_probe.cpp"
#endif
#include XOS_DELEGATION_PROBE_SOURCE

namespace {
constexpr xos::u64 parent_pid = 11;
constexpr char test_nonce[] = "0123456789abcdef0123456789abcdef";
xos::u64 clock_value = 100, next_reference = 100, next_permission = 1;
xos::u64 references[xos::ipc_v1_max_handles_per_process]{};
xos::u64 permission_id, receipt_handle;
xos::u32 permission_kind;
xos::test_ipc::packet incoming{};
bool connected, incoming_pending, terminal_pending, terminal_consumed, acknowledged;
bool discarded_terminal;
unsigned peer_queries, quota_failures, received_references;

xos::u64 allocate_reference() {
    for (auto& reference : references) if (!reference) return reference = next_reference++;
    return 0;
}
xos::i64 release_reference(xos::u64 handle) {
    for (auto& reference : references) if (reference == handle) { reference = 0; return 0; }
    return static_cast<xos::i64>(xos::ipc_v1_error::invalid_handle);
}
void parent_reply(xos::u32 stage, xos::u64 value = 0) {
    assert(!incoming_pending);
    incoming = {stage, 0, {}, value, 0};
    std::memcpy(incoming.nonce, test_nonce, 32); incoming_pending = true;
}
}

namespace xos::sdk {
i64 syscall(u64 number, u64 first, u64 second, u64 third) {
    if (number == sys_clock_monotonic) return static_cast<i64>(clock_value);
    if (number == sys_sleep_until) { clock_value = first; return 0; }
    if (number == sys_ipc_name) {
        assert(first == static_cast<u64>(ipc_name_action::connect) && !connected);
        assert(!std::strcmp(reinterpret_cast<const char*>(second), test_ipc::parent_name));
        connected = true; *reinterpret_cast<ipc_channel*>(third) = {71, 72}; return 0;
    }
    if (number == sys_ipc_endpoint) {
        assert(second == 71 || second == 72);
        if (!connected) return process_error_denied;
        if (first == static_cast<u64>(ipc_endpoint_action::query_peer)) {
            ++peer_queries; *reinterpret_cast<u64*>(third) = parent_pid; return 0;
        }
        assert(first == static_cast<u64>(ipc_endpoint_action::close) && !third);
        discarded_terminal |= terminal_pending;
        terminal_pending = incoming_pending = connected = false; return 0;
    }
    if (number == 4) {
        assert(connected && first == 71 && third == sizeof(test_ipc::packet));
        const auto& value = *reinterpret_cast<const test_ipc::packet*>(second);
        assert(!value.reserved && !std::memcmp(value.nonce, test_nonce, 32));
        if (value.stage == 1) parent_reply(2);
        else if (value.stage == 3) parent_reply(10, 1000);
        else if (value.stage == 13 || value.stage == 23 || value.stage == 33)
            parent_reply(value.stage + 7, 1000 + (value.stage - 3) / 10);
        else if (value.stage == 11 || value.stage == 21 || value.stage == 31 || value.stage == 41) {
            assert(permission_id && !receipt_handle && permission_kind == (value.stage - 1) / 10);
            receipt_handle = allocate_reference(); assert(receipt_handle); ++received_references;
            parent_reply(value.stage + 1);
        } else {
            assert(value.stage == 43 && !terminal_pending && !incoming_pending);
            terminal_pending = true; // Parent has not run yet. send is only enqueue.
        }
        return 0;
    }
    if (number == 5) {
        if (!connected) return -1;
        assert(first == 72 && third == sizeof(test_ipc::packet));
        if (terminal_pending) {
            // Delay the parent through the child's entire final send. Only a
            // receive can now run the parent, consume stage43, and return ACK50.
            terminal_pending = false; terminal_consumed = true; parent_reply(50);
        }
        if (!incoming_pending) return -3;
        acknowledged |= incoming.stage == 50;
        std::memcpy(reinterpret_cast<void*>(second), &incoming, sizeof(incoming));
        incoming_pending = false; return sizeof(incoming);
    }
    assert(number == sys_ipc_v1 && !third);
    const auto action = static_cast<ipc_v1_action>(first);
    if (action == ipc_v1_action::endpoint_create) {
        auto& request = *reinterpret_cast<ipc_v1_endpoint_create*>(second);
        assert(request.rights == 1);
        const auto value = allocate_reference();
        if (!value) { ++quota_failures; return static_cast<i64>(ipc_v1_error::resources); }
        request.handle_out = value; return 0;
    }
    if (action == ipc_v1_action::delegation_authorize) {
        auto& request = *reinterpret_cast<ipc_v1_delegation_authorize*>(second);
        if (request.mode == static_cast<u32>(ipc_v1_delegation_mode::authorize)) {
            if (permission_id) return static_cast<i64>(ipc_v1_error::busy);
            assert(request.source_pid == parent_pid && request.rights == 1 &&
                   request.object_kind >= 1 && request.object_kind <= 4 &&
                   request.source_handle == 999 + request.object_kind &&
                   request.badge == (request.object_kind == 4 ? 0u : 7u));
            permission_kind = request.object_kind;
            request.authorization_id = permission_id = next_permission++; return 0;
        }
        assert(request.mode == static_cast<u32>(ipc_v1_delegation_mode::finish));
        if (request.authorization_id != permission_id) return static_cast<i64>(ipc_v1_error::stale_token);
        request.handle_out = receipt_handle; permission_id = receipt_handle = 0; return 0;
    }
    if (action == ipc_v1_action::handle_release)
        return release_reference(reinterpret_cast<ipc_v1_handle_release*>(second)->handle);
    if (action == ipc_v1_action::grant_release)
        return release_reference(reinterpret_cast<ipc_v1_object_close*>(second)->handle);
    assert(action == ipc_v1_action::endpoint_close || action == ipc_v1_action::notification_close ||
           action == ipc_v1_action::wait_set_close || action == ipc_v1_action::grant_close);
    return static_cast<i64>(ipc_v1_error::denied);
}
void print(const char* text, u32) { std::fputs(text, stderr); }
void signed_decimal(i64 value) { std::fprintf(stderr, "%lld", static_cast<long long>(value)); }
[[noreturn]] void exit(i32) { std::abort(); }
}

int main() {
    assert(!recipient(parent_pid, test_nonce));
    const bool terminal_result_consumed_before_close = terminal_consumed && acknowledged && !discarded_terminal;
    assert(terminal_result_consumed_before_close);
    assert(!connected && !incoming_pending && !terminal_pending && !permission_id && !receipt_handle);
    assert(peer_queries == 2 && quota_failures == 5 && received_references == 4);
    for (auto reference : references) assert(!reference);
    std::puts("PASS actual delegation recipient: delayed final result survives until authenticated parent ACK; no live references");
}
