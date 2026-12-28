// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <xos/audio_abi.hpp>
#include <xos/device_abi.hpp>
#include <xos/ipc_v1_abi.hpp>
#include <xos/memory.hpp>
#include <xos/process_budget_abi.hpp>
#include "core/anonymous_reservations.hpp"
#include "core/cpu_accounting.hpp"
#include "core/scheduler_core.hpp"
#include "core/device_grants.hpp"
#include "core/object_table.hpp"
#include "core/thread_lifecycle.hpp"
#include "core/user_copyout.hpp"
#include "core/vm_continuation.hpp"
#include "core/vm_pin.hpp"
#include "arch/x86_64/frame.hpp"

namespace xos {
void* physical_pointer(u64 physical) { return reinterpret_cast<void*>(physical); }
u64 physical_address(const void* pointer) { return reinterpret_cast<u64>(pointer); }
memory_result allocate_kernel_pages(u32 count, u64* physical) {
    auto* value = std::aligned_alloc(page_size, static_cast<size_t>(count) * page_size);
    assert(value); *physical = reinterpret_cast<u64>(value); return memory_result::none;
}
memory_result release_kernel_pages(u64 physical, u32) {
    std::free(physical_pointer(physical)); return memory_result::none;
}
memory_result release_user_page(u64) { std::abort(); }
}

namespace xos::arch {
namespace {
#include "delegation_records.inc"
object_table<anonymous_vm::reservations, process_capacity> vm1_probe_regions;
process_record* current;
process_record*& active_process() { return current; }
u32 scenarios, notified;
u64 bad_address;
bool budget_available = true;
[[noreturn]] void halt() { std::abort(); }
void expire_waiters() {}
void commit_user_output() {}
bool user_range_ok(u64 address, u64, bool) { return address && address != bad_address; }
void copy_from_user(void* destination, u64 address, u64 length) {
    std::memcpy(destination, reinterpret_cast<const void*>(address), length);
}
bool budget_admit(const process_record&, process_budget_vector) { return budget_available; }
void copy_ipc_payload(void* output, const void* input, u32 count) { std::memcpy(output, input, count); }
void ready_with(thread_record& thread, i64 result) {
    thread.state = thread_state::ready; thread.result = static_cast<u64>(result);
}
void ipc_v1_notify_wait_sets() { ++notified; }
i64 ipc_v1_remove_grant_mappings(u32, u64, u32) {
    // Mapping behavior is outside this consent fixture; do not silently fake
    // removal if a future scenario accidentally installs one.
    for (const auto& mapping : ipc_v1_grant_mappings) assert(!mapping.used);
    return 0;
}
void ipc_v1_unpin(thread_record& thread) { for (auto& pin : thread.ipc_v1_pins) pin.clear(); }

#include "delegation_implementation.inc"

constexpr i64 denied = static_cast<i64>(ipc_v1_error::denied);
constexpr i64 resources = static_cast<i64>(ipc_v1_error::resources);
constexpr i64 busy = static_cast<i64>(ipc_v1_error::busy);
constexpr i64 stale = static_cast<i64>(ipc_v1_error::stale_token);
constexpr i64 invalid = static_cast<i64>(ipc_v1_error::invalid_argument);
constexpr i64 invalid_handle = static_cast<i64>(ipc_v1_error::invalid_handle);
constexpr i64 closed = static_cast<i64>(ipc_v1_error::closed);
constexpr ipc_v1_object_kind kinds[]{ipc_v1_object_kind::endpoint, ipc_v1_object_kind::notification,
                                    ipc_v1_object_kind::wait_set, ipc_v1_object_kind::grant};

void reset() {
    for (u32 i = 0; i < tasks.capacity; ++i) tasks.release(i);
    for (u32 i = 0; i < threads.capacity; ++i) threads.release(i);
    for (u32 i = 0; i < 3; ++i) {
        assert(tasks.ensure(i)); tasks[i].pid = i + 11; tasks[i].image_generation = 1;
        tasks[i].state = task_state::ready;
    }
    for (auto& value : ipc_v1_handles) value = {};
    for (auto& value : ipc_v1_endpoint_handle_index) value = {};
    for (auto& value : ipc_v1_endpoints) value = {};
    for (auto& value : ipc_v1_notification_handles) value = {};
    for (auto& value : ipc_v1_notifications) value = {};
    for (auto& value : ipc_v1_wait_set_handles) value = {};
    for (auto& value : ipc_v1_wait_sets) value = {};
    for (auto& value : ipc_v1_grant_handles) value = {};
    for (auto& value : ipc_v1_grants) value = {};
    for (auto& value : ipc_v1_grant_mappings) value = {};
    for (auto& value : ipc_v1_calls) value = {};
    ipc_v1_next_handle = ipc_v1_next_authorization = 1;
    ipc_v1_next_reply_token = ipc_v1_next_wait_order = ipc_v1_next_map_id = 1;
    next_pager_binding = 1;
    bad_address = 0; budget_available = true; notified = 0; current = &tasks[0];
}
template<class T> i64 invoke(ipc_v1_action action, T& request, u64 flags = 0) {
    request.header = {ipc_v1_version, sizeof(T), 0};
    interrupt_frame frame{}; frame.first = static_cast<u64>(action);
    frame.second = reinterpret_cast<u64>(&request); frame.third = flags;
    assert(ipc_v1_syscall(&frame) == &frame);
    return static_cast<i64>(frame.result);
}
u64 create_endpoint(u32 rights) {
    ipc_v1_endpoint_create request{}; request.rights = rights;
    assert(!invoke(ipc_v1_action::endpoint_create, request)); return request.handle_out;
}
u64 make_source(ipc_v1_object_kind kind) {
    current = &tasks[0];
    if (kind == ipc_v1_object_kind::endpoint) return create_endpoint(13); // call/manage/delegate, no receiver
    if (kind == ipc_v1_object_kind::grant) {
        ipc_v1_grants[0].used = true;
        const auto slot = ipc_v1_allocate_grant_handle(0, current->pid, ipc_v1_grant_right_all);
        return ipc_v1_grant_handles[slot].value;
    }
    ipc_v1_object_create request{};
    request.rights = kind == ipc_v1_object_kind::notification ? ipc_v1_notification_right_all : ipc_v1_wait_set_right_all;
    assert(!invoke(kind == ipc_v1_object_kind::notification ? ipc_v1_action::notification_create :
                    ipc_v1_action::wait_set_create, request));
    return request.handle_out;
}
i64 delegate(ipc_v1_object_kind kind, u64 value, u64& output, u32 rights = 1, u64 badge = 0) {
    ipc_v1_object_delegate request{}; request.handle = value; request.target_pid = tasks[1].pid;
    request.rights = rights; request.badge = badge;
    const auto action = kind == ipc_v1_object_kind::endpoint ? ipc_v1_action::endpoint_delegate :
        kind == ipc_v1_object_kind::notification ? ipc_v1_action::notification_delegate :
        kind == ipc_v1_object_kind::wait_set ? ipc_v1_action::wait_set_delegate : ipc_v1_action::grant_delegate;
    const i64 result = invoke(action, request); output = request.handle_out; return result;
}
i64 authorize(ipc_v1_object_kind kind, u64 source, u64& id, u32 rights = 1, u64 badge = 0) {
    current = &tasks[1];
    ipc_v1_delegation_authorize request{}; request.source_pid = tasks[0].pid;
    request.source_handle = source; request.object_kind = static_cast<u32>(kind);
    request.rights = rights; request.badge = badge;
    const i64 result = invoke(ipc_v1_action::delegation_authorize, request);
    id = request.authorization_id; return result;
}
i64 finish(u64 id, u64& output) {
    current = &tasks[1];
    ipc_v1_delegation_authorize request{}; request.authorization_id = id;
    request.mode = static_cast<u32>(ipc_v1_delegation_mode::finish);
    const i64 result = invoke(ipc_v1_action::delegation_authorize, request);
    output = request.handle_out; return result;
}
i64 release(u64 value, ipc_v1_object_kind kind) {
    ipc_v1_handle_release request{}; request.handle = value; request.object_kind = static_cast<u32>(kind);
    return invoke(ipc_v1_action::handle_release, request);
}
void no_unsolicited_charge() {
    for (const auto kind : kinds) {
        reset(); const u64 source = make_source(kind); u64 output = 0;
        for (u32 i = 0; i < 16; ++i) assert(delegate(kind, source, output) == denied && !output);
        assert(!ipc_v1_handle_count(tasks[1].pid));
        current = &tasks[1]; u64 own[8]{};
        for (auto& value : own) value = create_endpoint(1);
        ipc_v1_endpoint_create request{}; request.rights = 1;
        assert(invoke(ipc_v1_action::endpoint_create, request) == resources && !request.handle_out);
        for (auto value : own) assert(!release(value, ipc_v1_object_kind::endpoint));
        assert(!ipc_v1_handle_count(tasks[1].pid)); ++scenarios;
    }
}
void permission_and_receipt() {
    for (const auto kind : kinds) {
        reset(); const u64 source = make_source(kind); u64 id = 0, other = 0, output = 0, receipt = 0;
        assert(!authorize(kind, source, id));
        assert(authorize(kind, source, other) == busy && !other);
        assert(finish(id + 1, receipt) == stale && !receipt);
        current = &tasks[0];
        assert(delegate(kind, source, output, 2) == denied && !output);
        current = &tasks[2];
        assert(delegate(kind, source, output) == invalid_handle && !output);
        current = &tasks[0];
        ++current->image_generation;
        assert(delegate(kind, source, output) == denied && !output);
        --current->image_generation;
        assert(!delegate(kind, source, output) && output && ipc_v1_handle_count(tasks[1].pid) == 1);
        assert(delegate(kind, source, receipt) == denied && !receipt);
        assert(authorize(kind, source, other) == busy && !other);
        // Source loss after transfer must not lose the handle recovery receipt.
        ipc_v1_revoke_process(tasks[0].pid);
        assert(!finish(id, receipt) && receipt == output);
        assert(finish(id, receipt) == stale && !receipt);
        assert(ipc_v1_handle_count(tasks[1].pid) == 1);
        if (kind != ipc_v1_object_kind::grant) {
            assert(!release(output, kind)); assert(release(output, kind) == invalid_handle);
        } else {
            assert(release(output, kind) == invalid); // action24 remains separate
            ipc_v1_revoke_process(tasks[1].pid);
        }
        assert(!ipc_v1_handle_count(tasks[1].pid)); ++scenarios;
    }
}
void failure_preserves_permission() {
    reset(); const auto source = make_source(ipc_v1_object_kind::endpoint);
    u64 id = 0, output = 0, receipt = 0;
    assert(!authorize(ipc_v1_object_kind::endpoint, source, id));
    u64 full[8]{}; for (auto& value : full) value = create_endpoint(1);
    current = &tasks[0];
    assert(delegate(ipc_v1_object_kind::endpoint, source, output) == resources && !output);
    assert(tasks[1].ipc_v1_permission.id == id && !tasks[1].ipc_v1_permission.received_handle);
    current = &tasks[1]; assert(!release(full[0], ipc_v1_object_kind::endpoint));
    current = &tasks[0]; assert(!delegate(ipc_v1_object_kind::endpoint, source, output));
    assert(!finish(id, receipt) && receipt == output);
    assert(!release(output, ipc_v1_object_kind::endpoint));
    for (u32 i = 1; i < 8; ++i) assert(!release(full[i], ipc_v1_object_kind::endpoint));
    assert(ipc_v1_handle_count(tasks[0].pid) == 1 && !ipc_v1_handle_count(tasks[1].pid)); ++scenarios;

    reset(); const auto first = make_source(ipc_v1_object_kind::endpoint), second = create_endpoint(13);
    assert(!authorize(ipc_v1_object_kind::endpoint, first, id, 1, 7));
    current = &tasks[0];
    assert(delegate(ipc_v1_object_kind::endpoint, second, output, 1, 7) == denied);
    assert(delegate(ipc_v1_object_kind::endpoint, first, output, 1, 8) == denied);
    assert(!finish(id, receipt) && !receipt);
    assert(!authorize(ipc_v1_object_kind::endpoint, 0, id));
    current = &tasks[0]; assert(!delegate(ipc_v1_object_kind::endpoint, second, output));
    assert(!finish(id, receipt) && receipt == output); ++scenarios;
}
void local_release_keeps_peers() {
    for (const auto kind : kinds) {
        if (kind == ipc_v1_object_kind::grant) continue;
        reset(); const auto source = make_source(kind); u64 id = 0, output = 0, receipt = 0;
        assert(!authorize(kind, source, id)); current = &tasks[0]; assert(!delegate(kind, source, output));
        assert(!finish(id, receipt) && receipt == output);
        assert(!release(output, kind));
        assert(ipc_v1_handle_count(tasks[0].pid) == 1 && !ipc_v1_handle_count(tasks[1].pid));
        assert(release(source, kind) == invalid_handle);
        assert(!authorize(kind, source, id)); current = &tasks[0]; assert(!delegate(kind, source, output));
        assert(!finish(id, receipt));
        current = &tasks[0]; assert(!release(source, kind));
        assert(ipc_v1_handle_count(tasks[1].pid) == 1); current = &tasks[1]; assert(!release(output, kind));
        ++scenarios;
    }
}
void invalidation_and_waiters() {
    reset(); const auto source = make_source(ipc_v1_object_kind::endpoint); u64 id = 0, output = 0;
    assert(!authorize(ipc_v1_object_kind::endpoint, source, id));
    ipc_v1_revoke_process(tasks[0].pid); assert(!tasks[1].ipc_v1_permission.id);
    assert(finish(id, output) == stale); ++scenarios;
    reset(); const auto live = make_source(ipc_v1_object_kind::endpoint);
    assert(!authorize(ipc_v1_object_kind::endpoint, live, id));
    ++tasks[1].image_generation; current = &tasks[0];
    assert(delegate(ipc_v1_object_kind::endpoint, live, output) == denied);
    ipc_v1_revoke_process(tasks[1].pid); assert(!tasks[1].ipc_v1_permission.id); ++scenarios;

    reset(); current = &tasks[1]; const auto receiver = create_endpoint(ipc_v1_right_all);
    assert(threads.ensure(0)); auto& waiter = threads[0]; waiter.process = current;
    waiter.state = thread_state::blocked; waiter.wait_kind = thread_wait_kind::ipc_v1_receive;
    waiter.wait_target = receiver; waiter.ipc_v1_call_slot = 0;
    assert(!release(receiver, ipc_v1_object_kind::endpoint));
    assert(waiter.state == thread_state::ready && static_cast<i64>(waiter.result) == closed); ++scenarios;

    reset(); const auto note = make_source(ipc_v1_object_kind::notification);
    assert(!authorize(ipc_v1_object_kind::notification, note, id, 2)); current = &tasks[0];
    assert(!delegate(ipc_v1_object_kind::notification, note, output, 2));
    u64 receipt = 0; assert(!finish(id, receipt));
    assert(threads.ensure(0)); auto& note_waiter = threads[0]; note_waiter.process = current;
    note_waiter.state = thread_state::blocked; note_waiter.wait_kind = thread_wait_kind::ipc_v1_notification;
    note_waiter.wait_target = output; note_waiter.ipc_v1_call_slot = 0;
    assert(!release(output, ipc_v1_object_kind::notification));
    assert(note_waiter.state == thread_state::ready && static_cast<i64>(note_waiter.result) == closed);
    assert(ipc_v1_notifications[0].used); ++scenarios;
}
void malformed_and_rollback() {
    reset(); const auto source = make_source(ipc_v1_object_kind::endpoint);
    current = &tasks[1]; ipc_v1_delegation_authorize request{};
    request.source_pid = tasks[0].pid; request.source_handle = source;
    request.object_kind = 1; request.rights = 1; request.reserved32 = 1;
    assert(invoke(ipc_v1_action::delegation_authorize, request) == invalid);
    assert(!current->ipc_v1_permission.id);
    request.reserved32 = 0; request.handle_out = 1;
    assert(invoke(ipc_v1_action::delegation_authorize, request) == invalid);
    request.handle_out = 0; bad_address = reinterpret_cast<u64>(&request);
    assert(invoke(ipc_v1_action::delegation_authorize, request) == static_cast<i64>(ipc_v1_error::address));
    bad_address = 0;
    assert(invoke(ipc_v1_action::delegation_authorize, request, 4) == invalid);
    assert(!current->ipc_v1_permission.id && !ipc_v1_handle_count(current->pid));
    assert(!invoke(ipc_v1_action::delegation_authorize, request));
    const auto id = request.authorization_id; u64 receipt = 0;
    assert(!finish(id, receipt) && !receipt);
    assert(invoke(ipc_v1_action::delegation_authorize, request) == invalid); // nonzero input id rejected
    assert(!current->ipc_v1_permission.id); ++scenarios;
}
void receipt_recovery_and_copyout() {
    reset(); const auto source = make_source(ipc_v1_object_kind::endpoint);
    u64 id = 0, received = 0; assert(!authorize(ipc_v1_object_kind::endpoint, source, id));
    ipc_v1_delegation_authorize query{}; query.mode = static_cast<u32>(ipc_v1_delegation_mode::query);
    const auto before = current->ipc_v1_permission;
    assert(!invoke(ipc_v1_action::delegation_authorize, query) && query.authorization_id == id && !query.handle_out);
    assert(!std::memcmp(&before, &current->ipc_v1_permission, sizeof(before)));
    current = &tasks[2]; query = {}; query.mode = static_cast<u32>(ipc_v1_delegation_mode::query);
    assert(!invoke(ipc_v1_action::delegation_authorize, query) && !query.authorization_id && !query.handle_out);
    current = &tasks[0]; assert(!delegate(ipc_v1_object_kind::endpoint, source, received));
    current = &tasks[1];
    ipc_v1_delegation_authorize ending{}; ending.mode = static_cast<u32>(ipc_v1_delegation_mode::finish);
    ending.authorization_id = id; bad_address = reinterpret_cast<u64>(&ending);
    assert(invoke(ipc_v1_action::delegation_authorize, ending) == static_cast<i64>(ipc_v1_error::address));
    assert(current->ipc_v1_permission.id == id && current->ipc_v1_permission.received_handle == received);
    bad_address = 0; query = {}; query.mode = static_cast<u32>(ipc_v1_delegation_mode::query);
    assert(!invoke(ipc_v1_action::delegation_authorize, query) && query.handle_out == received);
    assert(!invoke(ipc_v1_action::delegation_authorize, ending) && ending.handle_out == received);
    assert(!current->ipc_v1_permission.id && !release(received, ipc_v1_object_kind::endpoint)); ++scenarios;
}
void revoke_does_not_retarget_receipt() {
    reset(); const auto source = make_source(ipc_v1_object_kind::endpoint);
    u64 id = 0, received = 0, receipt = 0; assert(!authorize(ipc_v1_object_kind::endpoint, source, id));
    current = &tasks[0]; assert(!delegate(ipc_v1_object_kind::endpoint, source, received));
    ipc_v1_close_endpoint(0, closed); const auto fresh = create_endpoint(13);
    assert(fresh != source && fresh != received);
    assert(!finish(id, receipt) && receipt == received && release(receipt, ipc_v1_object_kind::endpoint) == invalid_handle);
    assert(ipc_v1_handle_for(fresh, tasks[0].pid) && !ipc_v1_handle_count(tasks[1].pid)); ++scenarios;
}
void duplicate_grant_is_atomic() {
    reset(); const auto source = make_source(ipc_v1_object_kind::grant);
    u64 id = 0, received = 0, receipt = 0; assert(!authorize(ipc_v1_object_kind::grant, source, id));
    current = &tasks[0]; assert(!delegate(ipc_v1_object_kind::grant, source, received));
    assert(!finish(id, receipt) && receipt == source);
    assert(!authorize(ipc_v1_object_kind::grant, source, id)); current = &tasks[0];
    assert(delegate(ipc_v1_object_kind::grant, source, received) == resources && !received);
    assert(ipc_v1_handle_count(tasks[1].pid) == 1 && !finish(id, receipt) && !receipt);
    ipc_v1_revoke_process(tasks[1].pid); ipc_v1_revoke_process(tasks[0].pid);
    assert(!ipc_v1_grants[0].used); ++scenarios;
}
void last_receiver_closes_pending_calls() {
    reset(); current = &tasks[0]; const auto source = create_endpoint(ipc_v1_right_all);
    u64 id = 0, receiver = 0, receipt = 0;
    assert(!authorize(ipc_v1_object_kind::endpoint, source, id, 2)); current = &tasks[0];
    assert(!delegate(ipc_v1_object_kind::endpoint, source, receiver, 2)); assert(!finish(id, receipt));
    current = &tasks[0]; assert(!release(source, ipc_v1_object_kind::endpoint) && ipc_v1_endpoints[0].used);
    for (u32 i = 0; i < 2; ++i) {
        assert(threads.ensure(i)); threads[i].process = &tasks[2]; threads[i].state = thread_state::blocked;
        threads[i].wait_kind = thread_wait_kind::ipc_v1_call; threads[i].ipc_v1_call_slot = i;
        ipc_v1_calls[i].state = i ? ipc_v1_call_state::delivered : ipc_v1_call_state::queued;
        ipc_v1_calls[i].endpoint_slot = 0; ipc_v1_calls[i].caller_thread_slot = i;
        ipc_v1_calls[i].caller_pid = tasks[2].pid; ipc_v1_calls[i].reply_token = i + 1;
    }
    ipc_v1_wait_sets[0].used = true;
    ipc_v1_wait_sets[0].sources[0] = {true, false, 1, static_cast<u32>(ipc_v1_wait_source::endpoint), 0};
    current = &tasks[1]; assert(!release(receiver, ipc_v1_object_kind::endpoint));
    for (u32 i = 0; i < 2; ++i) {
        assert(threads[i].state == thread_state::ready && static_cast<i64>(threads[i].result) == closed);
        assert(threads[i].ipc_v1_phase == i && ipc_v1_calls[i].state == ipc_v1_call_state::free);
    }
    assert(!ipc_v1_endpoints[0].used && ipc_v1_wait_sets[0].sources[0].closed); ++scenarios;
}
void self_transfer_and_wrong_kind() {
    reset(); const auto source = make_source(ipc_v1_object_kind::endpoint);
    ipc_v1_endpoint_delegate self{}; self.handle = source; self.target_pid = current->pid; self.rights = 1;
    assert(!invoke(ipc_v1_action::endpoint_delegate, self) && self.handle_out);
    assert(ipc_v1_handle_count(current->pid) == 2 && !ipc_v1_handle_count(tasks[1].pid)); ++scenarios;
    const auto note = make_source(ipc_v1_object_kind::notification); u64 id = 0, output = 0;
    assert(!authorize(ipc_v1_object_kind::endpoint, 0, id)); current = &tasks[0];
    assert(delegate(ipc_v1_object_kind::notification, note, output) == denied && !output);
    assert(!finish(id, output) && !output && !ipc_v1_handle_count(tasks[1].pid)); ++scenarios;
}
void extended_target_quota() {
    for (const auto kind : kinds) {
      for (u32 sender_extended = 0; sender_extended < 2; ++sender_extended) {
        reset(); const auto source = make_source(kind);
        if (sender_extended) {
            ipc_v1_handle_profile source_profile{}; source_profile.limit = ipc_v1_extended_handles_per_process;
            assert(!invoke(ipc_v1_action::handle_profile, source_profile));
        }
        current = &tasks[1];
        for (u32 i = 0; i < ipc_v1_max_handles_per_process; ++i) create_endpoint(13);
        u64 authorization = 0, received = 0, receipt = 0;
        assert(!authorize(kind, source, authorization));
        current = &tasks[0];
        assert(delegate(kind, source, received) == resources && !received);
        assert(tasks[1].ipc_v1_permission.id == authorization && !tasks[1].ipc_v1_permission.received_handle);
        current = &tasks[1];
        ipc_v1_handle_profile profile{}; profile.limit = ipc_v1_extended_handles_per_process;
        assert(!invoke(ipc_v1_action::handle_profile, profile));
        current = &tasks[0]; assert(!delegate(kind, source, received) && received);
        assert(!finish(authorization, receipt) && receipt == received);
        current = &tasks[1];
        for (u32 i = 9; i < ipc_v1_extended_handles_per_process; ++i) create_endpoint(13);
        assert(ipc_v1_handle_count(current->pid) == ipc_v1_extended_handles_per_process);
        ipc_v1_endpoint_create extra{}; extra.rights = 13;
        assert(invoke(ipc_v1_action::endpoint_create, extra) == resources && !extra.handle_out);
        assert(ipc_v1_handle_count(current->pid) == ipc_v1_extended_handles_per_process);
        ipc_v1_revoke_process(current->pid); ipc_v1_revoke_process(tasks[0].pid);
        assert(!ipc_v1_handle_count(tasks[1].pid) && !ipc_v1_handle_count(tasks[0].pid));
        ++scenarios;
      }
    }
}
void global_handle_tables() {
    reset();
    for (u32 i = 0; i < 17; ++i) {
        assert(tasks.ensure(i));
        tasks[i].pid = i + 11; tasks[i].state = task_state::ready;
        tasks[i].ipc_v1_handle_capacity = ipc_v1_extended_handles_per_process;
    }
    ipc_v1_endpoints[0].used = true;
    for (u32 i = 0; i < 16; ++i) {
        for (u32 j = 0; j < 16; ++j)
            assert(ipc_v1_allocate_handle(0, tasks[i].pid, 1, 0) < ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process);
    }
    const auto next = ipc_v1_next_handle;
    assert(ipc_v1_allocate_handle(0, tasks[16].pid, 1, 0) == ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process);
    assert(ipc_v1_next_handle == next && !ipc_v1_handle_count(tasks[16].pid));
    const auto old = ipc_v1_handles[0].value, old_holder = ipc_v1_handles[0].holder_pid;
    ipc_v1_clear_endpoint_handle(0);
    assert(!ipc_v1_handle_for(old, old_holder));
    const auto replacement = ipc_v1_allocate_handle(0, tasks[16].pid, 1, 0);
    assert(replacement == 0 && ipc_v1_handle_for(ipc_v1_handles[replacement].value, tasks[16].pid));
    ++scenarios;

    reset();
    for (u32 i = 0; i < 9; ++i) {
        assert(tasks.ensure(i)); tasks[i].pid = i + 11; tasks[i].state = task_state::ready;
        tasks[i].ipc_v1_handle_capacity = ipc_v1_extended_handles_per_process;
    }
    for (u32 slot = 0; slot < ipc_v1_max_grants_system; ++slot) ipc_v1_grants[slot].used = true;
    for (u32 i = 0; i < 8; ++i) {
        for (u32 slot = 0; slot < ipc_v1_max_grants_system; ++slot)
            assert(ipc_v1_allocate_grant_handle(slot, tasks[i].pid, 1, slot + 1) <
                   ipc_v1_max_grants_system * ipc_v1_max_handles_per_process);
    }
    assert(ipc_v1_allocate_grant_handle(0, tasks[8].pid, 1, 1) ==
           ipc_v1_max_grants_system * ipc_v1_max_handles_per_process);
    assert(!ipc_v1_handle_count(tasks[8].pid));
    ipc_v1_grant_handles[0] = {};
    assert(ipc_v1_allocate_grant_handle(0, tasks[8].pid, 1, 1) == 0);
    ++scenarios;
}
}
}

int main() {
    using namespace xos::arch;
    no_unsolicited_charge(); permission_and_receipt(); failure_preserves_permission();
    local_release_keeps_peers(); invalidation_and_waiters(); malformed_and_rollback();
    receipt_recovery_and_copyout(); revoke_does_not_retarget_receipt(); duplicate_grant_is_atomic();
    last_receiver_closes_pending_calls(); self_transfer_and_wrong_kind(); extended_target_quota(); global_handle_tables();
    for (xos::u32 i = 0; i < tasks.capacity; ++i) tasks.release(i);
    for (xos::u32 i = 0; i < threads.capacity; ++i) threads.release(i);
    std::printf("IPC_V1_DELEGATION_SCENARIOS_PASSED=%u\n", scenarios);
}
