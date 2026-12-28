// SPDX-License-Identifier: MIT AND LicenseRef-MITNC-1.0
// Historical MIT base and pre-migration Apache-2.0 grants are retained.
#include <xos/task.hpp>
#include <xos/display.hpp>
#include <xos/thread_abi.hpp>
#include <xos/observation_abi.hpp>
#include <xos/process_budget_abi.hpp>
#include <xos/ipc_peer_budget_abi.hpp>
#include "../core/thread_lifecycle.hpp"
#include "../core/execution_domain.hpp"
#include "../core/object_table.hpp"
#include <xos/resource_capacity.h>
#include "../core/stream_lease.hpp"
#include "../core/vm_pin.hpp"
#include "../core/user_copyout.hpp"
#include "../core/local_vm_update.hpp"
#include "../core/cpu_accounting.hpp"
#include "../core/scheduler_core.hpp"
#include "../core/vm_continuation.hpp"
#include <xos/block.hpp>
#include <xos/syscall.hpp>
#include <xos/memory.hpp>
#include <xos/format.hpp>
#include <xos/platform.hpp>
#include <xos/task_backend.hpp>
#if XOS_PC_RUNTIME
#include "platform/pc/runtime.hpp"
#include <xos/audio_abi.hpp>
#endif
#if XOS_USER_CONSOLE
#include <xos/console_transport.hpp>
#endif
#include "build_info.hpp"
#include <xos/cow_pages.hpp>
#ifndef XOS_COW_FORK
#define XOS_COW_FORK 1
#endif
#include "../core/anonymous_reservations.hpp"
#include <xos/clock.hpp>
static_assert(xos::clock::resolution_ns == xos::thread_tick_ns);
#include "user_blobs.hpp"
#include "user_images.hpp"
#include <xos/device_abi.hpp>
#include <xos/ipc_v1_abi.hpp>
#include "../core/device_grants.hpp"

namespace xos {
extern const u8* boot_payload;
extern u64 boot_payload_size;
}

extern "C" void enter_frame(void* frame) __attribute__((noreturn));
extern "C" void enter_scheduler_idle(xos::u64 stack_top) __attribute__((noreturn));

namespace xos::arch {
namespace {
constexpr u64 user_base = 0x40000000ull;
constexpr u64 user_data_address = 0x40010000ull;
constexpr u64 user_stack_top = 0x40020000ull;
constexpr u64 user_stack_bottom = user_stack_top - 4 * page_size;
constexpr u64 user_limit = process_user_end;
// E03 receiver, supervisor/files bootstrap channels, and bounded generic IPC.
constexpr u32 process_capacity = XOS_PROCESS_CAPACITY;
constexpr u32 system_thread_capacity = XOS_SYSTEM_THREAD_CAPACITY;
constexpr u32 completion_capacity = process_capacity * 2;
constexpr u32 max_endpoints = process_capacity * 2 + 21;
constexpr u32 file_session_count = process_capacity;
constexpr u32 default_message_bytes = 64;
constexpr u32 file_message_bytes = 4096;
constexpr u32 kernel_stack_bytes = 4096;
#if XOS_PC_RUNTIME
// Must outlast the longest legal note (audio::max_note_ms) plus worker
// startup and scheduling delay, otherwise a max-length note expires first.
constexpr u64 pc_speaker_lease_ns = u64{audio::max_note_ms} * 1000000ull + 500000000ull;
#endif
enum class task_state : u32 { free, building, fresh, ready, running, waiting, dead };

struct stdio_route { bool valid; bool console; bool writable; u8 pipe_index; };
struct pipe_reference { bool used; u32 token; u8 pipe_index; bool writable; };
struct pipe_object {
    bool used;
    u64 owner_pid, budget_mask;
    u32 references;
    u32 reader_references;
    u32 writer_references;
    u32 head;
    u32 length;
    u8 data[process_pipe_bytes];
};

struct ipc_v1_delegation_permission {
    u64 id, source_pid, source_generation, target_generation, source_handle, badge;
    u32 object_kind, rights;
    u64 received_handle;
};

struct vm2_release_transaction {
    u64 begin, end, cursor;
    u32 operation, remaining_pages;
    bool trace;
    u64 pager_owner = 0;
};

execution_bindings domains;
#if XOS_FOREIGN_DOMAIN
void domain_release(struct process_record*);
void domain_expire();
bool domain_capture_scheduled(struct thread_record&, interrupt_frame&);
#endif

struct process_record {
    u32 scheduler_cpu = 0;
    bool remote_exit_pending = false;
#if XOS_COW1_PROBE
    bool cow1_probe_enabled;
    u32 cow1_probe_faults;
    bool cow1_probe_fail_fault;
    bool cow1_probe_fail_files_ack;
    bool cow1_probe_inject_retain;
    u32 cow1_probe_retain_after;
#endif
    u64 cr3;
    u64 pid;
    u64 image_generation;
    ipc_v1_delegation_permission ipc_v1_permission;
    u32 ipc_v1_handle_capacity = ipc_v1_max_handles_per_process;
    u64 ticks;
    cpu_totals cpu;
    cpu_totals child_cpu;
#if XOS_PC_RUNTIME
    // Fixed, kernel-authenticated device grants loaded into the TSS bitmap.
    u32 io_window_first, io_window_length;
    bool pc_speaker_io;
    bool pc_speaker_controller;
    bool pc_speaker_lease_started;
    u64 pc_speaker_deadline_ns;
#endif
    task_state state;
    char name[12];
    u32 send_handle;
    u32 recv_handle;
    u32 session_request_handle;
    u32 session_response_handle;
    bool supervisor;
    bool block_access;
    u32 spawn_depth;
    // SL1 identity-carried create authority (shell_launch contract §3).
    // Separate from spawn_depth: set only via sys_process_authority on a
    // building child; copied by fork and exec; never increased by the child.
    bool can_create;
    i32 exit_code;
    u64 parent;
    u64 cancel_parent;
    u64 entry;
    u64 initial_stack;
    u64 startup;
    u32 stdio_mask;
    stdio_route stdio[3];
    pipe_reference pipe_references[process_max_pipe_refs];
    u32 pipe_reference_count;
    u32 user_pages;
    u32 demand_zero_resident;
    u64 budget_mask, budget_domain_id;
    u32 budget_reserved_pages;
    u32 completion_slot;
    u64 heap_break;
    bool threads_enabled;
    bool threads_prepared;
    u32 thread_limit = thread_max_per_process;
    u64 thread_arena_base = thread_arena_begin;
    u32 primary_thread_slot = system_thread_capacity;
    bool closing;
    u64 exit_owner;
    // A live cleanup window keeps IPC/VM usable; closing denotes forced stop.
    u64 exit_cleanup_deadline_ns;
    i32 exit_cleanup_timeout_status;
    process_foreground foreground;
    bool foreground_active, foreground_cancelled;
    // A fork child resumes a copied syscall frame only after the files service
    // authenticates/clones its session. Depth bounds nested isolated shells;
    // ordinary spawn delegation remains a separate capability.
    u64 fork_source;
    u32 fork_depth;
    bool fork_pending, fork_files_ack;
    // Private, never-runnable image constructor for exec. It owns pages and a
    // temporary kernel stack, but no completion, file session, or pipe routes.
    bool replacement_pending;
    vm_continuation continuation;
    local_vm_update vm_update;
    vm2_release_transaction vm_release;
    process_outcome deferred_outcome;
    i64 deferred_code;
    u64 deferred_vector, deferred_address, deferred_instruction;
};

struct completion_record { bool used; bool ready; bool published; u64 parent; process_status status; cpu_totals cpu; };
object_table<completion_record, completion_capacity> completions;

struct endpoint_record {
    bool used;
    u32 handle;
    u32 derived_from;
    u64 receiver_pid;
    u64 sender_pid;
    u64 receiver_generation, sender_generation;
    u64 owner_pid;
    u32 capacity;
    bool session_response;
    bool generic_channel;
    bool generic;
    u32 channel_id;
    bool pending;
    u32 length;
    u8 data[file_message_bytes];
};
struct ipc_name_record { bool used; u64 owner_pid; char name[32]; };
struct ipc_connection_record {
    bool used;
    u64 service_pid;
    u64 client_pid;
    u32 channel_id;
    ipc_channel service_channel;
};

struct thread_record : thread_lifetime {
    bool pager_call_reserved = false;
    u64 wake_generation = 0;
    i64 wake_result = 0;
    process_record* process;
    u32 arena_slot;
    u64 kernel_rsp;
    u64 kernel_stack_top;
    u64 thread_pointer;
    u64 entry;
    u64 argument;
    u64 initial_stack;
    u32 wait_channels[channel_wait_many_max], wait_channel_count;
    vm_pin user_pin;
    vm_pin ipc_v1_pins[3];
    user_copyout output;
    cpu_totals cpu;
    device_output device_result;
    u64 device_event_token;
    u64 ipc_v1_request_address;
    u64 ipc_v1_payload_address;
    u64 ipc_v1_reply_address;
    u64 ipc_v1_label;
    u64 ipc_v1_badge;
    u64 ipc_v1_token;
    u32 ipc_v1_payload_capacity;
    u32 ipc_v1_call_slot;
    u32 ipc_v1_length;
    u32 ipc_v1_phase;
    u32 ipc_v1_reply_consumed;
    u32 ipc_v1_wait_action;
    u32 ipc_v1_event_count;
    u8 ipc_v1_payload[ipc_v1_max_message_bytes];
    ipc_v1_wait_event ipc_v1_events[ipc_v1_max_wait_set_sources];
    alignas(16) u8 fpu_state[fpu_state_bytes];
};

enum class ipc_v1_call_state : u32 { free, queued, delivered, replied };
struct ipc_v1_endpoint_record {
    bool used;
    bool closed;
    u64 owner_pid, budget_mask;
    bool page_fault = false;
    bool pager_accepts_grant = false;
    u64 pager_generation = 0;
    u64 binding = 0;
    u64 client_pid = 0;
    u64 client_generation = 0;
    u64 pager_cookie = 0;
    u64 pager_timeout_ns = 0;
    u64 pager_badge = 0;
};
struct ipc_v1_handle_record {
    bool used;
    u32 endpoint_slot;
    u32 rights;
    u64 value;
    u64 holder_pid;
    u64 badge;
};
struct ipc_v1_notification_record { bool used; u64 pending_bits; u64 owner_pid, budget_mask; };
struct ipc_v1_notification_handle_record {
    bool used; u32 object_slot; u32 rights; u64 value; u64 holder_pid; u64 badge;
};
struct ipc_v1_wait_set_source_record {
    bool used; bool closed; u32 source_id; u32 source_kind; u32 object_slot;
};
struct ipc_v1_wait_set_record {
    bool used; u32 next_source_id;
    ipc_v1_wait_set_source_record sources[ipc_v1_max_wait_set_sources];
    u64 owner_pid, budget_mask;
};
struct ipc_v1_wait_set_handle_record {
    bool used; u32 object_slot; u32 rights; u64 value; u64 holder_pid; u64 badge;
};
struct ipc_v1_grant_record {
    bool used, immutable; u32 page_count; u64 length; u64 pages[ipc_v1_max_grant_pages];
    u64 owner_pid, owner_generation, budget_mask;
};
struct ipc_v1_grant_handle_record {
    bool used; u32 object_slot; u32 rights; u64 value; u64 holder_pid;
};
struct ipc_v1_grant_mapping_record {
    bool used; u32 grant_slot; u32 page_count; u32 access; u64 map_id; u64 holder_pid; u64 address;
    // Failed construction can retain only a prefix of the full reserved VMA.
    u32 reserved_pages = 0;
    bool cleanup_pending = false;
};
struct ipc_v1_call_record {
    ipc_v1_call_state state;
    u32 endpoint_slot;
    u32 caller_thread_slot;
    u64 order;
    u64 caller_pid;
    u64 receiver_pid;
    u64 reply_token;
    u64 deadline_ns;
    u64 label;
    u64 badge;
    u64 reply_label;
    u32 payload_length;
    u32 reply_capacity;
    u32 reply_length;
    u8 payload[ipc_v1_max_message_bytes];
    u8 reply[ipc_v1_max_message_bytes];
    u64 pager_binding = 0;
    u64 pager_caller_generation = 0;
    u64 pager_caller_tid = 0;
};

object_table<process_record, process_capacity> tasks;
struct fork_copy_transaction {
    process_record* owner=nullptr;
    process_record* child=nullptr;
    interrupt_frame* frame=nullptr;
    u64 copy_cursor=0, release_cursor=0;
    u32 released=0;
    i64 fail_after=-1;
    bool cow=false;
    u64 publish_cursor=0;
    i64 prepared_pid=0;
    i64 fail_retain=-1;
};
object_table<fork_copy_transaction, process_capacity> fork_copies;
bool fork_child_staged(const process_record* task) {
    for (const auto& tx : fork_copies)
        if (tx.child==task && tx.owner && tx.owner->continuation.active()) return true;
    return false;
}
object_table<anonymous_vm::reservations, process_capacity> vm1_probe_regions;
// Close preflight is serialized by the syscall gate; its 4 KiB scratch must not
// consume the thread's 4 KiB kernel stack.
anonymous_vm::reservations ipc_v1_close_regions;
struct vm2_failure_injection { i64 page=-1, table=-1, fork=-1; bool trace=false; };
object_table<vm2_failure_injection, process_capacity> vm2_failures;
#if XOS_VM1_PROBE
struct vm2_probe_state {
    u64 pages[4096];
    u32 target, count, fail_after;
    bool prepare_reported, publish_reported, rollback_reported;
    i64 error;
    const u64* process_ticks;
    u64 initial_ticks;
};
object_table<vm2_probe_state, process_capacity> vm2_probe_states;
vm_step vm2_probe_step(void* opaque, vm_phase phase, u32 budget, i64& result) {
    auto& state = *static_cast<vm2_probe_state*>(opaque);
    if (*state.process_ticks != state.initial_ticks) { state.error=process_error_state; }
    if (phase == vm_phase::preparing) {
        if (!state.prepare_reported) { format::text("[vm2-probe] preparing\r\n"); state.prepare_reported=true; }
        while (budget-- && state.count < state.target) {
            if (state.fail_after && state.count == state.fail_after) {
                state.error=process_error_resources; result=state.error; return vm_step::failed;
            }
            u64 physical=0;
            if (allocate_user_page(&physical) != memory_result::none) { state.error=process_error_resources; result=state.error; return vm_step::failed; }
            state.pages[state.count++]=physical;
        }
        return state.count==state.target ? vm_step::prepared : vm_step::again;
    }
    if (phase == vm_phase::publishing || phase == vm_phase::rolling_back) {
        if (phase == vm_phase::publishing && !state.publish_reported) {
            format::text("[vm2-probe] publishing\r\n"); state.publish_reported=true;
        }
        if (phase == vm_phase::rolling_back && !state.rollback_reported) {
            format::text("[vm2-probe] rolling_back\r\n"); state.rollback_reported=true;
        }
        while (budget-- && state.count) {
            if (release_user_page(state.pages[--state.count]) != memory_result::none) { halt(); }
        }
        if (!state.count) { result=state.error; return vm_step::finished; }
        return vm_step::again;
    }
    halt();
}

#endif
object_table<thread_record, system_thread_capacity> threads;
constinit ipc_v1_endpoint_record ipc_v1_endpoints[ipc_v1_max_endpoints_system]{};
ipc_v1_handle_record ipc_v1_handles[ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process];
struct ipc_v1_endpoint_handle_index_entry { u64 value; u32 slot; u8 state; };
inline constexpr u32 ipc_v1_endpoint_handle_index_capacity = 512;
ipc_v1_endpoint_handle_index_entry ipc_v1_endpoint_handle_index[ipc_v1_endpoint_handle_index_capacity];
constinit ipc_v1_call_record ipc_v1_calls[ipc_v1_max_pending_calls]{};
// Each admitted consumer thread can block on one fault across all its ranges.
u32 ipc_v1_pager_reservations;
u64 ipc_v1_next_authorization = 1;
ipc_v1_notification_record ipc_v1_notifications[ipc_v1_max_notifications_system];
ipc_v1_notification_handle_record ipc_v1_notification_handles[
    ipc_v1_max_notifications_system * ipc_v1_max_handles_per_process];
ipc_v1_wait_set_record ipc_v1_wait_sets[ipc_v1_max_wait_sets_system];
ipc_v1_wait_set_handle_record ipc_v1_wait_set_handles[
    ipc_v1_max_wait_sets_system * ipc_v1_max_handles_per_process];
ipc_v1_grant_record ipc_v1_grants[ipc_v1_max_grants_system];
ipc_v1_grant_handle_record ipc_v1_grant_handles[
    ipc_v1_max_grants_system * ipc_v1_max_handles_per_process];
constinit ipc_v1_grant_mapping_record ipc_v1_grant_mappings[ipc_v1_max_grant_mappings_system]{};
u64 ipc_v1_next_handle = 1;
u64 ipc_v1_next_reply_token = 1;
u64 ipc_v1_direct_switch_count = 0;
u64 ipc_v1_next_wait_order = 1;
u64 ipc_v1_next_map_id = 1;
u64 next_pager_binding = 1;
constinit device_grants::store device_store;
// Shared task/IPC/VM records are serialized by the kernel gate. The current
// frame, scan cursor and accounting owner are private to the executing CPU.
constexpr u32 scheduler_wake_capacity = 32;
using scheduler_core = scheduler::core_state<thread_record, process_record, scheduler_wake_capacity>;
constinit scheduler_core scheduler_cores[cpu_capacity]{
    scheduler_core{0}, scheduler_core{1}, scheduler_core{2}, scheduler_core{3},
#if !XOS_PC_RUNTIME
    scheduler_core{4}, scheduler_core{5}, scheduler_core{6}, scheduler_core{7},
    scheduler_core{8}, scheduler_core{9}, scheduler_core{10}, scheduler_core{11},
    scheduler_core{12}, scheduler_core{13}, scheduler_core{14}, scheduler_core{15},
#endif
};
scheduler_core& local_core() { return scheduler_cores[current_cpu_id()]; }
thread_record*& active_thread() { return local_core().current_thread; }
process_record*& active_process() { return local_core().current_process; }
cpu_accounting& local_accounting() { return local_core().accounting; }
u32& local_cursor() { return local_core().cursor; }
[[maybe_unused]] u64 wake_backpressure;
u64 scheduler_migrations;
bool process_on_cpu(const process_record* process, bool remote_only = false) {
    const u32 local = current_cpu_id();
    for (u32 cpu = 0; cpu < cpu_capacity; ++cpu)
        if ((!remote_only || cpu != local) && scheduler_cores[cpu].current_process == process) return true;
    return false;
}
u32 process_cpu_mask(const process_record* process) {
    u32 mask = 0;
    for (u32 cpu = 0; cpu < cpu_capacity; ++cpu)
        if (scheduler_cores[cpu].current_process == process) mask |= 1u << cpu;
    return mask;
}
bool thread_on_cpu(const thread_record* thread) {
    for (const auto& core : scheduler_cores) if (core.current_thread == thread) return true;
    return false;
}
u64 next_vm_continuation_generation = 1;
[[maybe_unused]] bool begin_vm_continuation(process_record& owner, thread_record& thread,
                                             void* context, vm_step_function step) {
    if (thread.process != &owner || thread.state != thread_state::running || owner.closing ||
        !next_vm_continuation_generation || owner.continuation.active()) return false;
    if (begin_local_vm_update(owner.cr3, owner.vm_update) != memory_result::none) return false;
    if (!owner.continuation.begin(thread.tid, next_vm_continuation_generation, context, step)) {
        if (!end_local_vm_update(owner.vm_update)) halt();
        return false;
    }
    ++next_vm_continuation_generation;
    return true;
}
u64 next_tid = 1;
u64 next_wait_order = 1;
thread_record& main_thread(process_record* process) {
    return threads[process->primary_thread_slot];
}

u32 task_total;
u64 next_pid = 1;
endpoint_record endpoints[max_endpoints];
u64 next_endpoint_handle = 1;
ipc_name_record ipc_names[8];
ipc_connection_record ipc_connections[16];
u64 files_pid;
#if XOS_USER_CONSOLE
u64 console_pid;
#if XOS_HOST_AGENT
u64 host_agent_pid;
#endif
#endif
object_table<pipe_object, process_max_pipes> pipes;
u64 next_pipe_token = process_pipe_token_min;
bool reap_pending[process_capacity];
#if XOS_PC_RUNTIME
u8 block_buffer[4096];
#endif
alignas(16) u8 fpu_template[fpu_state_bytes];
bool process_trace_enabled = true;
process_guard_info admission_guard{};
stream_lease input_lease{};
#if XOS_PC_RUNTIME
u64 pio_com1_owner, pio_com1_controller;
bool pio_com1_quarantined;
u64 pio_speaker_owner, pio_speaker_controller;
u64 pio_speaker_delegated_controller;
u64 irq_owner, irq_token, irq_next_token = 1, irq_sequence;
bool irq_pending, irq_quarantined;
#endif
void ready_with(thread_record& thread, i64 result);
void drain_scheduler_wakes();
void arm_thread_wait(thread_record& thread) {
    thread.wake_generation = 0;
    if (!thread.scheduler_wait.arm()) {
        format::text("[sched] wait generation exhausted\r\n");
        halt();
    }
    thread.state = thread_state::blocked;
}
bool ipc_v1_revoke_process(u64 pid);
void ipc_v1_retry_grant_cleanup();
void ipc_v1_wake_call(u32 slot, i64 result);
bool ipc_v1_call_room(u32 count);
bool pager_client_has_binding(u64 pid, u64 generation);
void device_revoke_process(u64 pid);
void* device_authorize_syscall(interrupt_frame* frame);
void ipc_v1_notify_wait_sets();
u32 ipc_v1_consume_wait_set(u32 object_slot, ipc_v1_wait_event* output, u32 capacity);

#if XOS_PC_RUNTIME
void wake_irq_waiters(i64 result) {
    for (auto& thread : threads) {
        if (thread.state == thread_state::blocked && thread.wait_kind == thread_wait_kind::irq_event &&
            thread.wait_target == irq_token) { ready_with(thread, result); }
    }
}
#endif
process_record* task_by_pid(u64 pid);
u32 task_index(process_record* task);
void finish_task(process_record* task, process_outcome outcome, i64 code,
                 u64 vector = 0, u64 address = 0, u64 instruction = 0);
bool valid_user_return(const process_record* task, const interrupt_frame& frame);
void reject_user_return();

bool owns_pager_endpoint(const process_record& owner) {
    for (const auto& endpoint : ipc_v1_endpoints)
        if (endpoint.used && endpoint.page_fault && endpoint.owner_pid == owner.pid) return true;
    return false;
}

bool has_pager_mapping(const process_record& owner) {
    const auto* regions = vm1_probe_regions.get(slot_index(tasks, &owner));
    return regions && regions->areas().count(vma::kind::pager);
}

bool has_pager_role(const process_record& owner) {
    return has_pager_mapping(owner) || owns_pager_endpoint(owner);
}

bool pager_process_live(const process_record* process) {
    return process && !process->closing &&
        process->state != task_state::free && process->state != task_state::building &&
        process->state != task_state::dead;
}

bool pager_provider_live(const process_record* process) {
    return pager_process_live(process) && !process->threads_enabled;
}

bool pager_thread_live(const thread_record& thread, const process_record& owner) {
    return thread.process == &owner && thread.state != thread_state::free && thread.state != thread_state::dead;
}

u32 pager_thread_count(const process_record& owner) {
    u32 count = 0;
    for (const auto& thread : threads) if (pager_thread_live(thread, owner)) ++count;
    return count;
}

bool pager_thread_prepare_allowed(const process_record& owner) {
    return !pager_client_has_binding(owner.pid, owner.image_generation) ||
        (pager_thread_count(owner) < ipc_v1_max_queue_per_endpoint && ipc_v1_call_room(1));
}

void pager_reserve_thread(thread_record& thread) {
    if (thread.pager_call_reserved || ipc_v1_pager_reservations == ipc_v1_max_pending_calls) halt();
    thread.pager_call_reserved = true;
    ++ipc_v1_pager_reservations;
}

void pager_release_thread(thread_record& thread) {
    if (!thread.pager_call_reserved) return;
    if (!ipc_v1_pager_reservations) halt();
    thread.pager_call_reserved = false;
    --ipc_v1_pager_reservations;
}

#if XOS_PC_RUNTIME
void release_irq() {
    if (irq_token == 0) { return; }
    platform::irq_mask(platform::pc::com1_irq);
    wake_irq_waiters(process_error_denied);
    irq_owner = irq_token = 0;
    irq_pending = false;
    irq_quarantined = true;
}

void quarantine_com1(process_record* task) {
    if (task == nullptr || pio_com1_owner != task->pid) { return; }
    platform::irq_mask(platform::pc::com1_irq);
    release_irq();
    task->io_window_first = task->io_window_length = 0;
    synchronize_user_io_permissions(process_cpu_mask(task), task->io_window_first,
                                    task->io_window_length, task->pc_speaker_io);
    pio_com1_owner = 0;
    pio_com1_controller = 0;
    pio_com1_quarantined = true;
}

void release_pc_speaker(process_record* task) {
    if (task == nullptr || pio_speaker_owner != task->pid) { return; }
    task->pc_speaker_io = false;
    synchronize_user_io_permissions(process_cpu_mask(task), task->io_window_first,
                                    task->io_window_length, task->pc_speaker_io);
    platform::pc_speaker_stop();
    task->pc_speaker_lease_started = false;
    task->pc_speaker_deadline_ns = 0;
    pio_speaker_owner = 0;
    pio_speaker_controller = 0;
}

void revoke_pc_speaker_controller(process_record* task) {
    if (task == nullptr || pio_speaker_delegated_controller != task->pid) { return; }
    if (pio_speaker_owner != 0 && pio_speaker_controller == task->pid) {
        process_record* owner = task_by_pid(pio_speaker_owner);
        release_pc_speaker(owner);
        if (owner != nullptr && owner != task && owner->state != task_state::dead)
            finish_task(owner, process_outcome::killed, -9);
    }
    task->pc_speaker_controller = false;
    pio_speaker_delegated_controller = 0;
}

void expire_pc_speaker_lease() {
    if (pio_speaker_owner == 0) { return; }
    process_record* owner = task_by_pid(pio_speaker_owner);
    if (owner == nullptr || !owner->pc_speaker_lease_started ||
        clock::monotonic_ns() < owner->pc_speaker_deadline_ns) { return; }
    release_pc_speaker(owner);
}

bool display_endpoint(u64 handle);
void display_wake(u64 handle,i64 result);
void display_release(u64 pid);
extern u64 display_service_pid;
extern u32 display_request_handle,display_response_handle;
extern bool display_delivered,display_presented;
#endif
void wake_ipc_waiters(u32 handle, i64 result,
                      thread_wait_kind kind = thread_wait_kind::none);


// Pipe wait keys use a live kernel pipe slot. Closing the final route wakes
// every sleeper before that slot may be reused; no pending I/O pointer is held.
void wake_pipe_waiters(u32 pipe_index, bool readers, bool writers) {
    for (auto& thread : threads) {
        if (thread.state != thread_state::blocked || thread.wait_target != pipe_index) { continue; }
        if ((readers && thread.wait_kind == thread_wait_kind::pipe_read) ||
            (writers && thread.wait_kind == thread_wait_kind::pipe_write)) {
            ready_with(thread, 0);
        }
    }
}

void wake_channel_waiters(u32 handle, bool readers, bool writers, i64 result) {
    for (auto& thread : threads) {
        if (thread.state != thread_state::blocked) { continue; }
        if (thread.wait_kind == thread_wait_kind::channel_many) {
            for (u32 i = 0; i < thread.wait_channel_count; ++i) {
                if (thread.wait_channels[i] == handle) { ready_with(thread, 0); break; }
            }
            continue;
        }
        if (thread.wait_target != handle) { continue; }
        if ((readers && thread.wait_kind == thread_wait_kind::channel_read) ||
            (writers && thread.wait_kind == thread_wait_kind::channel_write)) {
            ready_with(thread, result);
        }
    }
}

void close_channel(endpoint_record& endpoint) {
    wake_channel_waiters(endpoint.handle, true, true, sys_error_invalid_handle);
    endpoint = endpoint_record{};
}

void release_channels(u64 pid, const u32* preserved = nullptr, u32 count = 0) {
    for (auto& endpoint : endpoints) {
        if (endpoint.used && endpoint.generic_channel &&
            (endpoint.owner_pid == pid || endpoint.sender_pid == pid || endpoint.receiver_pid == pid)) {
            bool keep = false;
            for (u32 i = 0; i < count; ++i) if (preserved[i] == endpoint.handle) keep = true;
            if (keep) continue;
            close_channel(endpoint);
        }
    }
}

void load_address_space(u64 cr3) {
    if (!activate_address_space(cr3)) {
        format::text("[vm] address space admission failed\r\n");
        halt();
    }
}

void copy_name(char (&destination)[12], const char* source) {
    u32 index = 0;
    while (index + 1 < sizeof(destination) && source[index] != '\0') {
        destination[index] = source[index];
        ++index;
    }
    destination[index] = '\0';
}

void copy_bytes(void* destination, const void* source, u64 length) {
    auto* to = static_cast<u8*>(destination);
    auto* from = static_cast<const u8*>(source);
    for (u64 i = 0; i < length; ++i) { to[i] = from[i]; }
}

// IPC and user RAM snapshots do not overlap. Copy full machine words with
// unaligned-safe compiler memcpy lowering, then handle the tail bytewise.
void copy_ipc_payload(void* destination, const void* source, u32 length) {
    auto* to = static_cast<u8*>(destination);
    auto* from = static_cast<const u8*>(source);
    u32 offset = 0;
    while (length - offset >= sizeof(u64)) {
        u64 word = 0;
        __builtin_memcpy(&word, from + offset, sizeof(word));
        __builtin_memcpy(to + offset, &word, sizeof(word));
        offset += sizeof(word);
    }
    while (offset < length) { to[offset] = from[offset]; ++offset; }
}

void append_text(char* buffer, u32& used, u32 capacity, const char* text) {
    for (u32 i = 0; text[i] != '\0' && used + 1 < capacity; ++i) {
        buffer[used++] = text[i];
    }
}

void append_decimal(char* buffer, u32& used, u32 capacity, u64 value) {
    char digits[20];
    u32 count = 0;
    do {
        digits[count++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    } while (value != 0 && count < sizeof(digits));
    while (count > 0 && used + 1 < capacity) {
        buffer[used++] = digits[--count];
    }
}

char state_label(const process_record& task) {
    if (task.state != task_state::free && task.state != task_state::dead && task.state != task_state::building) {
        bool ready = false, fresh = false, blocked = false;
        for (const auto& thread : threads) {
            if (thread.process != &task) { continue; }
            if (thread.state == thread_state::running) { return 'R'; }
            ready = ready || thread.state == thread_state::ready;
            fresh = fresh || thread.state == thread_state::fresh;
            blocked = blocked || thread.state == thread_state::blocked;
        }
        if (ready) { return 'r'; }
        if (fresh) { return 'N'; }
        if (blocked) { return 'W'; }
    }
    switch (task.state) {
    case task_state::running: return 'R';
    case task_state::ready: return 'r';
    case task_state::fresh: return 'N';
    case task_state::building: return 'B';
    case task_state::waiting: return 'W';
    case task_state::dead: return 'D';
    case task_state::free: return '-';
    }
    return '?';
}

u32 tasklist_line(char (&buffer)[128], const process_record& task) {
    // Even two full u64 decimals and an 11-byte process name need only 77
    // bytes. Keep one row on the kernel stack, independent of process count.
    u32 used = 0;
    append_text(buffer, used, sizeof(buffer), "pid=");
    append_decimal(buffer, used, sizeof(buffer), task.pid);
    append_text(buffer, used, sizeof(buffer), " name=");
    append_text(buffer, used, sizeof(buffer), task.name);
    append_text(buffer, used, sizeof(buffer), " state=");
    buffer[used++] = state_label(task);
    append_text(buffer, used, sizeof(buffer), " ticks=");
    append_decimal(buffer, used, sizeof(buffer), task.ticks);
    buffer[used++] = '\n';
    return used;
}

vma::area demand_zero_area(const process_record& owner, u64 address) {
    if (address < anonymous_vm::arena_begin || address >= anonymous_vm::arena_end) return {};
    const auto* regions = vm1_probe_regions.get(slot_index(tasks, &owner));
    return regions ? regions->areas().find(address) : vma::area{};
}

bool demand_zero_access(const process_record& owner, u64 address, bool write) {
    const auto area = demand_zero_area(owner, address);
    return area.demand_zero && (area.protection == 3 || (!write && area.protection == 1));
}

bool demand_zero_writable(void* context, u64 address) {
    return demand_zero_access(*static_cast<process_record*>(context), address, true);
}

bool reserve_demand_zero_page(void* context);
void settle_demand_zero_pages(void* context, u32 count, bool publish);

// The full source range has been checked before this transfer. An untouched
// readable anonymous page contributes zero bytes without committing a PTE.
void copy_from_user(void* destination, u64 source, u64 length) {
    if (!active_process() || source < anonymous_vm::arena_begin || source >= anonymous_vm::arena_end) {
        if (source >= user_base && source < user_limit && length <= page_size)
            copy_ipc_payload(destination, reinterpret_cast<const void*>(source), static_cast<u32>(length));
        else
            copy_bytes(destination, reinterpret_cast<const void*>(source), length);
        return;
    }
    auto* output = static_cast<u8*>(destination);
    while (length) {
        const u64 page = source & ~(page_size - 1);
        const u64 available = page_size - (source - page);
        const u64 amount = length < available ? length : available;
        if (demand_zero_access(*active_process(), page, false) && vm_empty_user_leaf_in(active_process()->cr3, page, false)) {
            for (u64 offset = 0; offset < amount; ++offset) output[offset] = 0;
        } else {
            copy_ipc_payload(output, reinterpret_cast<const void*>(source), static_cast<u32>(amount));
        }
        output += amount;
        source += amount;
        length -= amount;
    }
}

void commit_user_output() {
    if (active_thread()->output.commit() != memory_result::none) {
        format::text("[vm] copyout mapping changed before publication\r\n");
        halt();
    }
}

void copy_to_user(u64 destination, const void* source, u64 length) {
    commit_user_output();
    copy_bytes(reinterpret_cast<void*>(destination), source, length);
}

bool user_range_ok(u64 address, u64 length, bool write) {
    if (length == 0) { return true; }
    const bool low = address >= user_base && address < user_limit && length <= user_limit-address;
    const bool arena = address >= 0x100000000000ull && address < 0x200000000000ull &&
                       length <= 0x200000000000ull-address;
    const bool device = address >= device_window_begin && address < device_window_end &&
                        length <= device_window_end - address;
    const u64 worker_end = active_process()->thread_arena_base + u64{active_process()->thread_limit} * thread_slot_bytes;
    const bool worker = active_process()->threads_enabled && address >= active_process()->thread_arena_base &&
                        address < worker_end && length <= worker_end - address;
    if (!low && !arena && !device && !worker) { return false; }
    const u64 first = address & ~(page_size - 1);
    const u64 last = (address + length - 1) & ~(page_size - 1);
    if (write) {
        const user_copyout_lazy lazy{active_process(), demand_zero_writable, reserve_demand_zero_page, settle_demand_zero_pages};
        return active_thread()->output.prepare(active_process()->cr3, first, last, &lazy) == memory_result::none;
    }
    for (u64 page = first; page <= last; page += page_size) {
        u64 physical = 0;
        page_permissions permissions{};
        const auto result = query_page(page, &physical, &permissions);
        if (result == memory_result::none && permissions.user) continue;
        if (result != memory_result::not_mapped || !demand_zero_access(*active_process(), page, false) ||
            !vm_empty_user_leaf_in(active_process()->cr3, page, false)) return false;
    }
    return true;
}

i64 query_vm_capacity(const anonymous_vm::request& request, const anonymous_vm::reservations& regions,
                      bool process_closing, u32 demand_zero_resident = 0) {
    if (request.version != vm_abi_version || request.size != sizeof(request) ||
        request.operation != static_cast<u32>(vm_operation::capacity) || request.flags ||
        request.length != sizeof(vm_capacity_info) || request.alignment || request.protection ||
        request.reserved0 || request.reserved1 || request.reserved2) return vm_error_invalid;
    if (process_closing) return vm_error_closing;
    if ((request.address & 7) || !user_range_ok(request.address, sizeof(vm_capacity_info), true))
        return vm_error_address;
    // All destination pages, including COW replacements, are prepared before
    // the first byte is published. Logical commitment is independent of COW.
    const auto output = regions.capacity_info(demand_zero_resident);
    copy_to_user(request.address, &output, sizeof(output));
    return 0;
}


#include "process_budget_tasks.inc"

bool reserve_demand_zero_page(void* context) {
    auto& owner = *static_cast<process_record*>(context);
    if (owner.user_pages + owner.budget_reserved_pages >= process_max_pages ||
        !budget_admit(owner, {0, 1, 0, 0, 0, 0})) return false;
    ++owner.budget_reserved_pages;
    return true;
}

void settle_demand_zero_pages(void* context, u32 count, bool publish) {
    auto& owner = *static_cast<process_record*>(context);
    if (count > owner.budget_reserved_pages) halt();
    owner.budget_reserved_pages -= count;
    if (publish) {
        owner.user_pages += count;
        owner.demand_zero_resident += count;
    }
}

memory_result materialize_demand_zero_page(process_record& owner, u64 page, bool write) {
    const auto area = demand_zero_area(owner, page);
    if (!area.demand_zero || (area.protection != 3 && (write || area.protection != 1)) ||
        !vm_empty_user_leaf_in(owner.cr3, page, false)) return memory_result::invalid;
    if (!reserve_demand_zero_page(&owner)) return memory_result::out_of_memory;
    u64 physical = 0;
    auto result = allocate_user_page(&physical);
    if (result == memory_result::none) result = vm_prepare_page_in(owner.cr3, page);
    if (result == memory_result::none) {
        result = vm_install_page_in(owner.cr3, page, physical, static_cast<vm_page_protection>(area.protection));
    }
    const bool installed = result == memory_result::none;
    if (!installed && physical != 0) {
        if (release_user_page(physical) != memory_result::none) halt();
        vm_prune_empty_page_tables_in(owner.cr3, page);
    }
    settle_demand_zero_pages(&owner, 1, installed);
    return result;
}

i64 random_bytes(u64 destination, u64 length) {
    if (length > 256) { return random_error_invalid; }
    if (length == 0) { return 0; }
    if (!user_range_ok(destination, length, true)) { return random_error_fault; }
    if (!random_word_supported()) { return random_error_unsupported; }

    // Stage the complete request so a transient hardware failure never
    // returns a buffer that looks fully initialized but contains a prefix.
    u8 bytes[256];
    for (u64 offset = 0; offset < length;) {
        u64 word = 0;
        if (!random_word(word)) { return random_error_io; }
        const u64 amount = length - offset < sizeof(word) ? length - offset : sizeof(word);
        for (u64 index = 0; index < amount; ++index) {
            bytes[offset + index] = static_cast<u8>(word >> (index * 8));
        }
        offset += amount;
    }
    copy_to_user(destination, bytes, length);
    return 0;
}

pipe_reference* pipe_reference_for(process_record* task, u64 token) {
    if (task == nullptr || token < process_pipe_token_min || token > 0xffffffffull) {
        return nullptr;
    }
    for (auto& reference : task->pipe_references) {
        if (reference.used && reference.token == token) { return &reference; }
    }
    return nullptr;
}

void pipe_retain(u32 pipe_index, bool writable) {
    if (pipe_index >= process_max_pipes || pipes.get(pipe_index) == nullptr || !pipes[pipe_index].used) { return; }
    ++pipes[pipe_index].references;
    if (writable) { ++pipes[pipe_index].writer_references; }
    else { ++pipes[pipe_index].reader_references; }
}

void pipe_release(u32 pipe_index, bool writable) {
    if (pipe_index >= process_max_pipes || pipes.get(pipe_index) == nullptr || !pipes[pipe_index].used) { return; }
    pipe_object& pipe = pipes[pipe_index];
    if (pipe.references != 0) { --pipe.references; }
    if (writable) {
        if (pipe.writer_references != 0) { --pipe.writer_references; }
    } else if (pipe.reader_references != 0) { --pipe.reader_references; }
    // A raw close may invalidate a sleeping token/route even when another
    // reference of that direction survives. Wake all and require revalidation.
    wake_pipe_waiters(pipe_index, true, true);
    // This also covers EOF/EPIPE, before a final release can reuse the slot.
    if (pipe.references == 0) { pipes.release(pipe_index); }
}

void stdio_route_release(process_record* owner, stdio_route& route) {
    if (route.valid && !route.console) {
        pipe_release(route.pipe_index, route.writable);
        if (owner != nullptr && owner->pipe_reference_count != 0) { --owner->pipe_reference_count; }
    }
    route = stdio_route{};
}

void task_pipe_release_all(process_record* task) {
    for (auto& reference : task->pipe_references) {
        if (!reference.used) { continue; }
        pipe_release(reference.pipe_index, reference.writable);
        if (task->pipe_reference_count != 0) { --task->pipe_reference_count; }
        reference = pipe_reference{};
    }
    for (auto& route : task->stdio) { stdio_route_release(task, route); }
}

bool stdio_route_copy(process_record* owner, stdio_route& destination, const stdio_route& source) {
    if (!source.valid) { return false; }
    if (!source.console &&
        (owner == nullptr || owner->pipe_reference_count >= process_max_pipe_refs)) { return false; }
    destination = source;
    if (!source.console) {
        pipe_retain(source.pipe_index, source.writable);
        ++owner->pipe_reference_count;
    }
    return true;
}

bool inherit_stdio(process_record* child, process_record* parent, u32 mask) {
    child->stdio_mask = 0;
    for (auto& route : child->stdio) { route = stdio_route{}; }
    for (u32 fd = 0; fd < 3; ++fd) {
        if ((mask & (1u << fd)) == 0) { continue; }
        if (!stdio_route_copy(child, child->stdio[fd], parent->stdio[fd])) { return false; }
        child->stdio_mask |= 1u << fd;
    }
    return true;
}

bool primary_thread_record(const thread_record& thread, const process_record* except = nullptr) {
    const u32 slot = slot_index(threads, &thread);
    for (const auto& task : tasks)
        if (&task != except && task.state != task_state::free && task.primary_thread_slot == slot) return true;
    return false;
}
thread_record* free_thread(process_record* owner) {
    return threads.find_free([&](const thread_record& thread) {
        return thread.state == thread_state::free && !primary_thread_record(thread, owner);
    });
}
void release_process_metadata(process_record* task);
void collect_vm_metadata();
process_record* free_slot() {
    auto* task = tasks.find_free([](const process_record& item) { return item.state == task_state::free; });
    if (!task) return nullptr;
    const u32 index = slot_index(tasks, task);
    if (!fork_copies.ensure(index) || !vm1_probe_regions.ensure(index) || !vm2_failures.ensure(index)) {
        release_process_metadata(task);
        return nullptr;
    }
    return task;
}
completion_record* free_completion() {
    return completions.find_free([](const completion_record& item) { return !item.used; });
}

bool map_user(u64 cr3, u64 virtual_address, u64 physical, page_permissions permissions) {
    return map_page_in(cr3, virtual_address, physical, permissions) == memory_result::none;
}

void destroy_task(process_record* task);

vma::map& process_areas(process_record* process) {
    return vm1_probe_regions[slot_index(tasks, process)].areas();
}
bool initialize_process_areas(process_record* process) {
    auto& areas = process_areas(process);
    return !areas.insert({process_heap_begin, process_heap_end, 0, vma::kind::heap}) &&
        !areas.insert({process_tls_begin, process_tls_end, 0, vma::kind::tls}) &&
        !areas.insert({process_stack_guard, process_stack_bottom, 0, vma::kind::guard}) &&
        !areas.insert({process_stack_bottom, process_startup_begin, 0, vma::kind::stack}) &&
        !areas.insert({process_startup_begin, process_user_end, 0, vma::kind::startup});
}
vma::kind image_page_kind(u64 address) {
    if (address >= process_heap_begin && address < process_heap_end) return vma::kind::heap;
    if (address >= process_tls_begin && address < process_tls_end) return vma::kind::tls;
    if (address >= process_startup_begin && address < process_user_end) return vma::kind::startup;
    if (address >= process_stack_bottom && address < process_startup_begin) return vma::kind::stack;
    return vma::kind::image;
}
bool claim_area_page(process_record* process, u64 address, vma::kind type, u64 owner,
                     u8 protection, vma::area& previous) {
    auto& areas = process_areas(process);
    previous = areas.find(address);
    if (!previous.end) return !areas.insert({address, address + page_size, owner, type, protection, true});
    return !previous.committed && previous.type == type && previous.owner == owner &&
        !areas.change(address, page_size, type, owner, protection, true);
}
void restore_area_page(process_record* process, u64 address, const vma::area& previous) {
    auto& areas = process_areas(process);
    const auto now = areas.find(address);
    const auto result = previous.end
        ? areas.change(address, page_size, previous.type, previous.owner, previous.protection, previous.committed)
        : areas.erase(address, page_size, now.type, now.owner);
    if (result) halt();
}
void decommit_area_page(process_record* process, u64 address) {
    auto& areas = process_areas(process);
    const auto area = areas.find(address);
    if (!area.end || areas.change(address, page_size, area.type, area.owner, 0, false)) halt();
}
void release_thread_areas(thread_record& thread) {
    auto& areas = process_areas(thread.process);
    areas.erase_owner(vma::kind::stack, thread.tid);
    areas.erase_owner(vma::kind::tls, thread.tid);
    areas.erase_owner(vma::kind::guard, thread.tid);
}
bool reserve_thread_areas(thread_record& thread) {
    auto& areas = process_areas(thread.process);
    if (areas.insert({thread.tls_begin, thread.tls_end, thread.tid, vma::kind::tls}) ||
        areas.insert({thread.tls_end, thread.stack_bottom, thread.tid, vma::kind::guard}) ||
        areas.insert({thread.stack_bottom, thread.stack_top, thread.tid, vma::kind::stack})) {
        release_thread_areas(thread); return false;
    }
    return true;
}
bool reserve_device_vma(process_record* process, u64 address, bool write, bool dma) {
    return process && !process_areas(process).insert({address, address + page_size, address,
        dma ? vma::kind::dma : vma::kind::device, static_cast<u8>(write ? 3 : 1), true});
}
void release_device_vma(process_record* process, u64 address) {
    auto& areas = process_areas(process);
    const auto area = areas.find(address);
    if ((area.type != vma::kind::dma && area.type != vma::kind::device) ||
        areas.erase(address, page_size, area.type, area.owner)) halt();
}

process_record* prepare_task(const char* name) {
    process_record* task = free_slot();
    if (task == nullptr) return nullptr;
    if (next_pid == 0 || next_pid > 0x7fffffffffffffff ||
        next_tid == 0 || next_tid > 0x7fffffffffffffff) { release_process_metadata(task); return nullptr; }
    *task = process_record{};
    vm1_probe_regions[slot_index(tasks, task)].clear();
    vm2_failures[slot_index(tasks, task)] = vm2_failure_injection{};
    if (!initialize_process_areas(task)) { release_process_metadata(task); return nullptr; }
    task->pid = next_pid++;
    task->image_generation = 1;
    copy_name(task->name, name);
    task->cr3 = create_address_space();
    if (task->cr3 == 0) { release_process_metadata(task); return nullptr; }
    u64 kernel_stack = 0;
    if (allocate_page(&kernel_stack) != memory_result::none) {
        (void)destroy_address_space(task->cr3); release_process_metadata(task); return nullptr;
    }
    auto* selected = free_thread(task);
    if (!selected) {
        (void)release_page(kernel_stack);
        (void)destroy_address_space(task->cr3);
        release_process_metadata(task);
        return nullptr;
    }
    task->primary_thread_slot = slot_index(threads, selected);
    auto& thread = *selected;
    thread = thread_record{};
    thread.process = task;
    task->scheduler_cpu = current_cpu_id();
    thread.scheduler_wait.owner_cpu = task->scheduler_cpu;
    thread.tid = next_tid++;
    thread.main = true;
    thread.state = thread_state::fresh;
    thread.kernel_stack_top = reinterpret_cast<u64>(physical_pointer(kernel_stack)) + kernel_stack_bytes;
    thread.stack_bottom = process_stack_bottom;
    thread.stack_top = process_startup_begin;
    copy_bytes(thread.fpu_state, fpu_template, sizeof(fpu_template));
    task->state = task_state::building;
    task->entry = user_base;
    task->initial_stack = user_stack_top;
    task->stdio_mask = 7;
    task->heap_break = process_heap_begin;
    for (u32 fd = 0; fd < 3; ++fd) {
        task->stdio[fd] = {true, true, fd != 0, 0};
    }
    ++task_total;
    return task;
}

bool add_user_page(process_record* task, u64 address, const u8* bytes, u32 size,
                   u32 offset, page_permissions permissions, vma::kind type = vma::kind::image,
                   u64 owner = 0, bool user_source = false) {
    if (type == vma::kind::image) type = image_page_kind(address);
    if (task->user_pages + task->budget_reserved_pages >= process_max_pages ||
        offset > page_size || size > page_size - offset ||
        !budget_admit(*task, {0, 1, 0, 0, 0, 0})) {
        return false;
    }
    vma::area previous{};
    const u8 protection = permissions.executable ? 5 : permissions.writable ? 3 : 1;
    if (!claim_area_page(task, address, type, owner, protection, previous)) return false;
    u64 physical = 0;
    if (allocate_user_page(&physical) != memory_result::none) {
        restore_area_page(task, address, previous); return false;
    }
    if (size != 0) {
        auto* destination = static_cast<u8*>(physical_pointer(physical)) + offset;
        if (user_source) copy_from_user(destination, reinterpret_cast<u64>(bytes), size);
        else copy_bytes(destination, bytes, size);
    }
    if (!map_user(task->cr3, address, physical, permissions)) {
        (void)release_user_page(physical);
        vm_prune_empty_page_tables_in(task->cr3, address);
        restore_area_page(task, address, previous); return false;
    }
    ++task->user_pages;
    return true;
}

process_record* create_task(const char* name, const u8* blob, u32 size) {
    if (size == 0 || size > 32 * 1024) { return nullptr; }
    process_record* task = prepare_task(name);
    if (task == nullptr) { return nullptr; }

    const u32 code_pages = static_cast<u32>((size + page_size - 1) / page_size);
    for (u32 i = 0; i < code_pages; ++i) {
        const u32 offset = i * static_cast<u32>(page_size);
        const u32 chunk = (size - offset) > page_size
                              ? static_cast<u32>(page_size)
                              : size - offset;
        if (!add_user_page(task, user_base + offset, blob + offset, chunk, 0, {false, true, true})) {
            destroy_task(task); return nullptr;
        }
    }

    if (!add_user_page(task, user_data_address, nullptr, 0, 0, {true, false, true})) {
        destroy_task(task); return nullptr;
    }

    for (u32 i = 0; i < 4; ++i) {
        if (!add_user_page(task, user_stack_bottom + i * page_size, nullptr, 0, 0, {true, false, true}, vma::kind::stack)) {
            destroy_task(task); return nullptr;
        }
    }

    main_thread(task).stack_bottom = user_stack_bottom;
    main_thread(task).stack_top = user_stack_top;
    task->state = task_state::fresh;
    format::text("[task] event=created pid=");
    format::decimal(task->pid);
    format::text(" name=");
    format::text(task->name);
    format::text("\r\n");
    return task;
}

template<usize count>
process_record* create_bootstrap(const char* name, const u8* image,
                                 const user_images::segment (&segments)[count], u64 entry) {
    process_record* task = prepare_task(name);
    if (task == nullptr) { return nullptr; }
    for (const auto& segment : segments) {
        const u64 first = segment.address & ~(page_size - 1);
        const u64 end = (segment.address + segment.memory + page_size - 1) & ~(page_size - 1);
        for (u64 address = first; address < end; address += page_size) {
            const u64 from = address > segment.address ? address : segment.address;
            u64 to = segment.address + segment.files;
            if (to > address + page_size) { to = address + page_size; }
            const u32 length = from < to ? static_cast<u32>(to - from) : 0;
            const auto* source = length == 0 ? nullptr : image + segment.offset + from - segment.address;
            if (!add_user_page(task, address, source, length, static_cast<u32>(from - address),
                               {(segment.permissions & 2) != 0, (segment.permissions & 1) != 0, true})) {
                destroy_task(task); return nullptr;
            }
        }
    }
    for (u64 address = process_stack_bottom; address < process_stack_top; address += page_size) {
        if (!add_user_page(task, address, nullptr, 0, 0, {true, false, true})) {
            destroy_task(task); return nullptr;
        }
    }
    task->entry = entry;
    task->initial_stack = process_stack_top - 16;
    main_thread(task).stack_top = process_stack_top;
    return task;
}

process_record* create_supervisor() {
    using namespace user_images;
    auto* task = create_bootstrap("supervisor", supervisor, bootstrap_segments, bootstrap_entry);
    if (!task) return nullptr;
    task->supervisor = true;
    task->can_create = true;
    task->state = task_state::fresh;
    format::text("[task] event=created pid="); format::decimal(task->pid);
    format::text(" name=supervisor bootstrap=trusted_segments\r\n");
    return task;
}

process_record* create_files_service() {
    using namespace user_images;
    auto* task = create_bootstrap("files", files, bootstrap_segments_files, bootstrap_entry_files);
    if (!task) return nullptr;
    task->stdio_mask = 0;
    for (auto& route : task->stdio) { route = stdio_route{}; }
#if XOS_FILES_UNCERTAIN_PROBE
    // Isolated qualification image only: expose the post-commit injection
    // receipt without adding a production Files control/debug operation.
    task->stdio_mask = 2;
    task->stdio[1] = {true, true, true, 0};
#endif
    task->block_access = true;
    task->state = task_state::fresh;
    format::text("[task] event=created pid="); format::decimal(task->pid);
    format::text(" name=files bootstrap=trusted_segments\r\n");
    return task;
}

u32 endpoint_attach(u64 receiver_pid, u64 sender_pid, u64 owner_pid, u32 capacity,
                    bool session_response = false) {
    if (next_endpoint_handle > 0xffffffffull) { return 0; }
    for (u32 i = 0; i < max_endpoints; ++i) {
        if (!endpoints[i].used) {
            endpoints[i] = endpoint_record{};
            endpoints[i].used = true;
            endpoints[i].handle = static_cast<u32>(next_endpoint_handle++);
            endpoints[i].receiver_pid = receiver_pid;
            endpoints[i].sender_pid = sender_pid;
            endpoints[i].owner_pid = owner_pid;
            endpoints[i].capacity = capacity;
            endpoints[i].session_response = session_response;
            return endpoints[i].handle;
        }
    }
    return 0;
}

endpoint_record* endpoint_for(u64 handle) {
    if (handle == 0 || handle > 0xffffffffull) { return nullptr; }
    for (auto& endpoint : endpoints) {
        if (endpoint.used && endpoint.handle == handle) { return &endpoint; }
    }
    return nullptr;
}

void wake_ipc_waiters(u32 handle, i64 result, thread_wait_kind kind) {
    for (auto& thread : threads) {
        if (thread.state == thread_state::blocked && thread.wait_target == handle &&
            (thread.wait_kind == thread_wait_kind::ipc_receive ||
             thread.wait_kind == thread_wait_kind::ipc_send) &&
            (kind == thread_wait_kind::none || thread.wait_kind == kind)) {
            ready_with(thread, result);
        }
    }
}

void revoke_ipc_channel(u32 channel_id, i64 wake_result) {
    for (auto& connection : ipc_connections) {
        if (connection.used && connection.channel_id == channel_id) {
            connection = ipc_connection_record{};
        }
    }
    for (auto& endpoint : endpoints) {
        if (!endpoint.used || !endpoint.generic || endpoint.channel_id != channel_id) { continue; }
        wake_ipc_waiters(endpoint.handle, wake_result);
        endpoint = endpoint_record{};
    }
}

process_record* task_by_pid(u64 pid) {
    for (auto& task : tasks) {
        if (task.state != task_state::free && task.pid == pid) { return &task; }
    }
    return nullptr;
}

bool copy_ipc_name(u64 address, char (&name)[32]) {
    if (address == 0) return false;
    for (u32 i = 0; i < sizeof(name); ++i) {
        if (address > ~u64{0} - i || !user_range_ok(address + i, 1, false)) return false;
        copy_from_user(&name[i], address + i, 1);
        const char value = name[i];
        if (value == '\0') return i != 0;
        if (!((value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') ||
              value == '-' || value == '_' || value == '.')) return false;
    }
    return false;
}

ipc_name_record* find_ipc_name(const char* name) {
    for (auto& entry : ipc_names) {
        if (!entry.used) continue;
        u32 i = 0;
        while (name[i] != '\0' && entry.name[i] == name[i]) ++i;
        if (name[i] == '\0' && entry.name[i] == '\0') return &entry;
    }
    return nullptr;
}

bool ipc_service_published(u64 pid) {
    for (const auto& entry : ipc_names) if (entry.used && entry.owner_pid == pid) return true;
    return false;
}

// Fixed-size, read-only P1-A observation. Authorization precedes identity
// comparisons so an unrelated PID or guessed endpoint reveals no state.
observe_native::result observe_snapshot(const observe_native::request& request,
                                        observe_native::snapshot& output) {
    using namespace observe_native;
    output = {};
    if (request.version != version || request.size != sizeof(request) || request.reserved ||
        request.kind < query::process || request.kind > query::service ||
        request.deadline_ns == 0 || request.deadline_ns == ~u64{0}) return result::invalid;
    const u64 observed_at = clock::monotonic_ns();
    if (observed_at >= request.deadline_ns) return result::deadline;
    process_record* target = nullptr;
    if (request.kind == query::service) {
        const auto* endpoint = endpoint_for(request.target);
        if (endpoint == nullptr || (!endpoint->generic && !endpoint->generic_channel))
            return result::denied;
        u64 peer = 0;
        if (endpoint->sender_pid == active_process()->pid) peer = endpoint->receiver_pid;
        else if (endpoint->receiver_pid == active_process()->pid) peer = endpoint->sender_pid;
        else return result::denied;
        target = task_by_pid(peer);
        if (target == nullptr || target->state == task_state::dead ||
            target->state == task_state::building || target->closing) return result::unavailable;
    } else {
        target = request.target ? task_by_pid(request.target) : active_process();
        if (target == nullptr || (target != active_process() && target->parent != active_process()->pid))
            return result::denied;
    }
    if ((request.expected_pid && request.expected_pid != target->pid) ||
        (request.expected_generation && request.expected_generation != target->image_generation))
        return result::stale;
    snapshot value{};
    value.version = version;
    value.size = sizeof(value);
    value.kind = request.kind;
    value.observed_at_ns = observed_at;
    value.pid = target->pid;
    value.image_generation = target->image_generation;
    if (target->closing) value.flags |= flag_closing;
    // Process records can retain "running" while their last runnable thread
    // blocks. Use the existing thread-aware scheduler view, not that old mark.
    switch (state_label(*target)) {
    case 'B': value.process_state = state::building; break;
    case 'N': value.process_state = state::fresh; break;
    case 'r': value.process_state = state::ready; break;
    case 'R': value.process_state = state::running; break;
    case 'W': value.process_state = state::waiting; break;
    case 'D': value.process_state = state::dead; break;
    default: return result::unavailable;
    }
    if (request.kind == query::service) {
        value.object_token = request.target;
        if (ipc_service_published(target->pid)) value.flags |= flag_service_published;
    } else {
        value.parent_pid = target->parent;
        value.ticks = target->ticks;
        for (const auto& thread : threads) {
            if (thread.process != target || thread.state == thread_state::free) continue;
            ++value.threads;
            if (thread.state == thread_state::blocked) ++value.blocked_threads;
        }
        if (request.kind == query::resources) {
            value.pages = target->user_pages;
            value.page_limit = process_max_pages;
            value.pipe_references = target->pipe_reference_count;
            value.pipe_reference_limit = process_max_pipe_refs;
            value.channel_limit = ipc_max_owned_channels;
            value.name_limit = ipc_max_owned_names;
            for (const auto& endpoint : endpoints) {
                if (endpoint.used && endpoint.generic && endpoint.owner_pid == target->pid &&
                    endpoint.handle == endpoint.channel_id) ++value.owned_channels;
            }
            for (const auto& name : ipc_names)
                if (name.used && name.owner_pid == target->pid) ++value.owned_names;
        }
    }
    value.completed_at_ns = clock::monotonic_ns();
    if (value.completed_at_ns >= request.deadline_ns) return result::deadline;
    output = value;
    return result::ok;
}

bool create_generic_channel(u64 sender_pid, u64 receiver_pid, u64 owner_pid,
                            ipc_channel& sender_channel, ipc_channel& receiver_channel) {
    if (sender_pid == 0 || receiver_pid == 0 || sender_pid == receiver_pid ||
        next_endpoint_handle > 0xfffffffeull) return false;
    const auto* budget_owner = task_by_pid(owner_pid);
    if (!budget_owner || !budget_admit(*budget_owner, {0, 0, 0, 1, 0, 0})) return false;
    const auto* sender = task_by_pid(sender_pid);
    const auto* receiver = task_by_pid(receiver_pid);
    if (!sender || !receiver || !sender->image_generation || !receiver->image_generation) return false;
    u32 free_count = 0, owned_count = 0;
    for (const auto& endpoint : endpoints) {
        if (!endpoint.used) ++free_count;
        // One canonical endpoint per pair. Accepted connections remain in
        // this table, so draining the accept queue cannot evade the budget.
        if (endpoint.used && endpoint.generic && endpoint.owner_pid == owner_pid &&
            endpoint.handle == endpoint.channel_id) ++owned_count;
    }
    if (owned_count >= ipc_max_owned_channels || free_count < 2) return false;
    const u32 request = endpoint_attach(receiver_pid, sender_pid, owner_pid, file_message_bytes);
    const u32 response = endpoint_attach(sender_pid, receiver_pid, owner_pid, file_message_bytes);
    if (request == 0 || response == 0) {
        if (auto* endpoint = endpoint_for(request)) *endpoint = endpoint_record{};
        if (auto* endpoint = endpoint_for(response)) *endpoint = endpoint_record{};
        return false;
    }
    auto* request_endpoint = endpoint_for(request);
    auto* response_endpoint = endpoint_for(response);
    request_endpoint->generic = true;
    request_endpoint->channel_id = request;
    request_endpoint->sender_generation = sender->image_generation;
    request_endpoint->receiver_generation = receiver->image_generation;
    response_endpoint->generic = true;
    response_endpoint->channel_id = request;
    response_endpoint->sender_generation = receiver->image_generation;
    response_endpoint->receiver_generation = sender->image_generation;
    sender_channel = {request, response};
    receiver_channel = {response, request};
    return true;
}

i64 query_ipc_peer_budget(u64 handle, u64 address) {
    if (!user_range_ok(address, sizeof(ipc_peer_budget_snapshot), false)) return process_error_invalid;
    ipc_peer_budget_snapshot request{};
    copy_from_user(&request, address, sizeof(request));
    if (request.version != ipc_peer_budget_version || request.size != sizeof(request) ||
        request.peer_pid || request.image_generation || request.domain_count || request.reserved)
        return process_error_invalid;
    for (const auto id : request.domain_ids) if (id) return process_error_invalid;

    const auto* endpoint = endpoint_for(handle);
    if (!endpoint || !endpoint->generic) return process_error_denied;
    u64 peer_pid = 0, peer_generation = 0, caller_generation = 0;
    if (endpoint->sender_pid == active_process()->pid) {
        peer_pid = endpoint->receiver_pid; peer_generation = endpoint->receiver_generation;
        caller_generation = endpoint->sender_generation;
    } else if (endpoint->receiver_pid == active_process()->pid) {
        peer_pid = endpoint->sender_pid; peer_generation = endpoint->sender_generation;
        caller_generation = endpoint->receiver_generation;
    } else return process_error_denied;
    const auto* peer = task_by_pid(peer_pid);
    if (caller_generation != active_process()->image_generation || !peer || !peer_generation ||
        peer_generation != peer->image_generation || peer->state == task_state::building ||
        peer->state == task_state::dead || peer->closing || peer->replacement_pending)
        return process_error_denied;

    ipc_peer_budget_snapshot output{};
    output.version = ipc_peer_budget_version; output.size = sizeof(output);
    output.peer_pid = peer->pid; output.image_generation = peer->image_generation;
    static_assert(sizeof(process_budgets) / sizeof(process_budgets[0]) == ipc_peer_budget_max_domains);
    if (peer->budget_mask >> ipc_peer_budget_max_domains) return process_error_state;
    for (u32 i = 0; i < ipc_peer_budget_max_domains; ++i) {
        if (!(peer->budget_mask & (u64{1} << i))) continue;
        const u64 id = process_budgets[i].id;
        if (!id) return process_error_state;
        // Table slots may be reused; stable IDs, not slot order or the newest
        // child domain, define the service's complete ancestor charge set.
        u32 slot = output.domain_count;
        while (slot && output.domain_ids[slot - 1] > id) {
            output.domain_ids[slot] = output.domain_ids[slot - 1]; --slot;
        }
        if (slot && output.domain_ids[slot - 1] == id) return process_error_state;
        output.domain_ids[slot] = id; ++output.domain_count;
    }
    if (!user_range_ok(address, sizeof(output), true)) return process_error_invalid;
    copy_to_user(address, &output, sizeof(output));
    return 0;
}

void wake_ipc_acceptors(u64 service_pid, i64 result) {
    for (auto& thread : threads) {
        if (thread.state == thread_state::blocked && thread.process != nullptr &&
            thread.process->pid == service_pid && thread.wait_kind == thread_wait_kind::ipc_accept) {
            ready_with(thread, result);
        }
    }
}

// sys84--86 channels belong to the current image. PID preservation on exec
// does not retain endpoints, pending requests/replies or published services.
// sys81's explicit quiescent-channel inheritance is a separate mechanism.
void revoke_generic_ipc_process(u64 pid) {
    for (auto& entry : ipc_names) {
        if (entry.used && entry.owner_pid == pid) entry = ipc_name_record{};
    }
    wake_ipc_acceptors(pid, pipe_error_broken);
    for (auto& connection : ipc_connections) {
        if (!connection.used || (connection.service_pid != pid && connection.client_pid != pid)) continue;
        revoke_ipc_channel(connection.channel_id, pipe_error_broken);
    }
    for (auto& endpoint : endpoints) {
        if (endpoint.used && endpoint.generic &&
            (endpoint.owner_pid == pid || endpoint.sender_pid == pid || endpoint.receiver_pid == pid)) {
            revoke_ipc_channel(endpoint.channel_id, pipe_error_broken);
        }
    }
}

bool files_service_live() {
    process_record* service = task_by_pid(files_pid);
    return files_pid != 0 && service != nullptr && service->block_access &&
           service->state != task_state::building && service->state != task_state::dead;
}

i64 ipc_send(u64 handle, u64 address, u64 length) {
    endpoint_record* endpoint = endpoint_for(handle);
    if (endpoint == nullptr || active_process() == nullptr || endpoint->sender_pid != active_process()->pid ||
        (active_process()->send_handle != handle &&
         !(active_process()->block_access && endpoint->session_response) &&
#if XOS_PC_RUNTIME
         !display_endpoint(handle) &&
#endif
         !endpoint->generic_channel && !endpoint->generic)) {
        return sys_error_invalid_handle;
    }
    if (endpoint->receiver_pid == active_process()->pid || length == 0 || length > endpoint->capacity) {
        return sys_error_invalid_argument;
    }
    process_record* receiver = task_by_pid(endpoint->receiver_pid);
    if (receiver == nullptr || receiver->state == task_state::dead ||
        receiver->state == task_state::building ||
        ((endpoint->generic_channel || endpoint->generic) && receiver->closing)) {
        return (endpoint->generic_channel || endpoint->generic) ? pipe_error_broken : sys_error_invalid_handle;
    }
    if (endpoint->pending) { return sys_error_full; }
#if XOS_PC_RUNTIME
    if (handle==display_request_handle && display_delivered) { return sys_error_full; }
    if (handle==display_response_handle && !display_delivered) {return sys_error_invalid_argument;}
#endif
    if (!user_range_ok(address, length, false)) { return sys_error_invalid_argument; }
    copy_from_user(endpoint->data, address, length);
    endpoint->length = static_cast<u32>(length);
    endpoint->pending = true;
    if (endpoint->generic_channel) { wake_channel_waiters(endpoint->handle, true, false, 0); }
    if (endpoint->generic || endpoint->session_response) {
        wake_ipc_waiters(endpoint->handle, 0, thread_wait_kind::ipc_receive);
    }
#if XOS_PC_RUNTIME
    if(handle==display_response_handle){display_delivered=false;display_presented=false;}
    if(display_endpoint(handle)){display_wake(handle,0);}
#endif
    return 0;
}

i64 ipc_recv(u64 handle, u64 address, u64 length) {
    endpoint_record* endpoint = endpoint_for(handle);
    if (endpoint == nullptr || active_process() == nullptr || endpoint->receiver_pid != active_process()->pid ||
        (active_process()->recv_handle != handle && !active_process()->block_access &&
#if XOS_PC_RUNTIME
         !display_endpoint(handle) &&
#endif
         !endpoint->generic_channel && !endpoint->generic)) {
        return sys_error_invalid_handle;
    }
    if (endpoint->generic && !endpoint->pending) {
        const process_record* sender = task_by_pid(endpoint->sender_pid);
        if (sender == nullptr || sender->state == task_state::dead || sender->closing) {
            return pipe_error_broken;
        }
    }
    if (!endpoint->pending) { return sys_error_empty; }
    if (length < endpoint->length) { return sys_error_invalid_argument; }
    if (!user_range_ok(address, endpoint->length, true)) { return sys_error_invalid_argument; }
    copy_to_user(address, endpoint->data, endpoint->length);
    const u32 length_received = endpoint->length;
    endpoint->pending = false;
    if (endpoint->generic_channel) { wake_channel_waiters(endpoint->handle, false, true, 0); }
    if (endpoint->generic) { wake_ipc_waiters(endpoint->handle, 0, thread_wait_kind::ipc_send); }
#if XOS_PC_RUNTIME
    if (handle == display_request_handle) {
        display_delivered = true;
        display_presented = false;
        return static_cast<i64>(length_received);
    }
#endif
    endpoint->length = 0;
    return static_cast<i64>(length_received);
}

i64 pipe_read_from(u32 pipe_index, u64 address, u64 length) {
    if (pipe_index >= process_max_pipes || pipes.get(pipe_index) == nullptr || !pipes[pipe_index].used) {
        return process_error_invalid;
    }
    if (length == 0) { return 0; }
    pipe_object& pipe = pipes[pipe_index];
    if (pipe.length == 0) {
        return pipe.writer_references == 0 ? 0 : process_error_would_block;
    }
    const u64 amount64 = length < pipe.length ? length : pipe.length;
    const u32 amount = static_cast<u32>(amount64);
    if (!user_range_ok(address, amount, true)) { return process_error_invalid; }
    for (u32 i = 0; i < amount; ++i) {
        const u32 offset = (pipe.head + i) % process_pipe_bytes;
        copy_to_user(address + i, &pipe.data[offset], 1);
    }
    pipe.head = (pipe.head + amount) % process_pipe_bytes;
    pipe.length -= amount;
    wake_pipe_waiters(pipe_index, false, true);
    return amount;
}

i64 pipe_write_to(u32 pipe_index, u64 address, u64 length, bool atomic = false) {
    if (pipe_index >= process_max_pipes || pipes.get(pipe_index) == nullptr || !pipes[pipe_index].used) {
        return process_error_invalid;
    }
    if (length == 0) { return 0; }
    pipe_object& pipe = pipes[pipe_index];
    if (pipe.reader_references == 0) { return pipe_error_broken; }
    const u32 available = process_pipe_bytes - pipe.length;
    if (atomic && length > process_pipe_bytes) { return process_error_invalid; }
    if (available == 0 || (atomic && length > available)) {
        return process_error_would_block;
    }
    const u64 amount64 = length < available ? length : available;
    const u32 amount = static_cast<u32>(amount64);
    if (!user_range_ok(address, amount, false)) { return process_error_invalid; }
    const u32 tail = (pipe.head + pipe.length) % process_pipe_bytes;
    for (u32 i = 0; i < amount; ++i) {
        copy_from_user(&pipe.data[(tail + i) % process_pipe_bytes], address + i, 1);
    }
    pipe.length += amount;
    wake_pipe_waiters(pipe_index, true, false);
    return amount;
}

i64 stdio_read(process_record* task, u32 fd, u64 address, u64 length,
               bool console_empty_is_error) {
    if (fd >= 3 || task == nullptr || (task->stdio_mask & (1u << fd)) == 0 ||
        !task->stdio[fd].valid || task->stdio[fd].writable) { return process_error_denied; }
    if (length == 0) { return 0; }
    const stdio_route& route = task->stdio[fd];
    if (!route.console) { return pipe_read_from(route.pipe_index, address, length); }
#if XOS_USER_CONSOLE
    if (task->pid == console_pid) {
        if (length > 256 || !user_range_ok(address, length, true)) return process_error_invalid;
        u8 bytes[256];
        const i64 count = platform::take_console_output(bytes, length);
        if (count > 0) copy_to_user(address, bytes, static_cast<u64>(count));
        return count;
    }
#endif
    if (!platform::debug_serial_attached()) { return process_error_denied; }
    if (input_lease.active() && input_lease.holder() != task->pid) { return process_error_denied; }
    if (!user_range_ok(address, 1, true)) { return process_error_invalid; }
    const int value = platform::debug_read();
    if (value < 0) { return console_empty_is_error ? process_error_would_block : 0; }
    const u8 byte = static_cast<u8>(value);
    copy_to_user(address, &byte, 1);
    return 1;
}

i64 stdio_write(process_record* task, u32 fd, u64 address, u64 length, bool atomic = false) {
    if (fd >= 3 || task == nullptr || (task->stdio_mask & (1u << fd)) == 0 ||
        !task->stdio[fd].valid || !task->stdio[fd].writable) { return process_error_denied; }
    if (length == 0) { return 0; }
    const stdio_route& route = task->stdio[fd];
    if (!route.console) { return pipe_write_to(route.pipe_index, address, length, atomic); }
    if (length > 256 || !user_range_ok(address, length, false)) { return process_error_invalid; }
    u8 bytes[256];
    copy_from_user(bytes, address, length);
#if XOS_USER_CONSOLE
    if (task->pid == console_pid) return platform::submit_console_input(bytes, length);
#endif
    return platform::debug_write_bytes(bytes, length);
}

void pipe_reference_close(process_record* task, pipe_reference* reference) {
    if (task == nullptr || reference == nullptr || !reference->used) { return; }
    pipe_release(reference->pipe_index, reference->writable);
    if (task->pipe_reference_count != 0) { --task->pipe_reference_count; }
    *reference = pipe_reference{};
}

#if XOS_PC_RUNTIME
i64 block_status(block::result result) {
    switch (result) {
    case block::result::none: return 0;
    case block::result::no_device: return block_error_no_device;
    case block::result::invalid: return block_error_invalid;
    case block::result::io: return block_error_io;
    case block::result::timeout: return block_error_timeout;
    }
    return block_error_io;
}
#endif

u32 task_index(process_record* task) {
    return slot_index(tasks, task);
}

void mark_reap(process_record* task) {
    if (task != nullptr) { reap_pending[task_index(task)] = true; }
}

// Runs on another process's stack. Each user mapping releases its own reference.
void destroy_task(process_record* task) {
    if (task == nullptr || task->state == task_state::free || process_on_cpu(task) || task->remote_exit_pending || task->continuation.active() || task->vm_update.root ||
        fork_child_staged(task)) { return; }
    if (task->cr3 != 0) {
        const u64 now = clock::monotonic_ns();
        const u64 deadline = now > ~u64{0} - clock::resolution_ns
            ? ~u64{0} : now + clock::resolution_ns;
        if (!address_space_reclaim_ready(task->cr3, now, deadline)) {
            // Keep the process, threads, page charges and owning root intact.
            // The next reap retries the same retirement; it cannot extend it.
            mark_reap(task);
            return;
        }
    }
#if XOS_FOREIGN_DOMAIN
    domain_release(task);
#endif
#if XOS_PC_RUNTIME
    release_pc_speaker(task);
    revoke_pc_speaker_controller(task);
    quarantine_com1(task);
#endif
    release_channels(task->pid);
    (void)input_lease.remove(task->pid);
    const u64 pid = task->pid;
    if (!ipc_v1_revoke_process(pid)) { mark_reap(task); return; }
    device_revoke_process(pid);
    if (device_store.retains_process(pid)) {
        // An aborted building child must not become startable again while its
        // already-retiring root is held for device cleanup.
        task->closing = true; task->state = task_state::dead;
        mark_reap(task); return;
    }
    reap_pending[task_index(task)] = false;
    revoke_generic_ipc_process(pid);
    for (auto& endpoint : endpoints) {
        if (!endpoint.used || (endpoint.owner_pid != pid && endpoint.receiver_pid != pid &&
                               endpoint.sender_pid != pid)) { continue; }
        if (endpoint.generic) { revoke_ipc_channel(endpoint.channel_id, pipe_error_broken); }
        else { endpoint = endpoint_record{}; }
    }
    task_pipe_release_all(task);
    u64 freed = 0;
    for (auto& thread : threads) {
        if (thread.process != task) { continue; }
        thread.output.reset();
        if (thread.kernel_stack_top != 0 &&
            release_page(physical_address(reinterpret_cast<void*>(thread.kernel_stack_top - kernel_stack_bytes))) == memory_result::none) { ++freed; }
        thread = thread_record{};
    }
    if (task->cr3 != 0) { freed += destroy_address_space(task->cr3); }
    vm1_probe_regions[slot_index(tasks, task)].clear();
    vm2_failures[slot_index(tasks, task)] = vm2_failure_injection{};
    *task = process_record{};
    release_process_metadata(task);
    if (task_total > 0) { --task_total; }
    if (process_trace_enabled) {
        format::text("[task] event=reclaimed pid="); format::decimal(pid);
        format::text(" pages="); format::decimal(freed); format::text("\r\n");
    }
}

void reap_dead() {
    for (u32 i = 0; i < process_capacity; ++i) {
        auto* task = tasks.get(i);
        if (task && reap_pending[i] && task != active_process()) destroy_task(task);
    }
    threads.collect([](const thread_record& thread) {
        return thread.state == thread_state::free && !thread_on_cpu(&thread) && !primary_thread_record(thread);
    });
    completions.collect([](const completion_record& item) { return !item.used; });
    collect_vm_metadata();
    ipc_v1_retry_grant_cleanup();
}

completion_record* completion_for(u64 parent, u64 pid) {
    for (auto& item : completions) {
        if (item.used && item.parent == parent && item.status.pid == pid) { return &item; }
    }
    return nullptr;
}

bool process_completion_claimed(u64 parent, u64 pid) {
    for (const auto& waiter : threads) {
        if (waiter.process != nullptr && waiter.process->pid == parent &&
            waiter.wait_kind == thread_wait_kind::process && waiter.wait_target == pid) return true;
    }
    return false;
}

completion_record* next_process_completion(u64 parent, bool& has_children) {
    has_children = false;
    for (auto& item : completions) {
        if (!item.used || !item.published || item.parent != parent) continue;
        has_children = true;
        if (item.ready && !process_completion_claimed(parent, item.status.pid)) return &item;
    }
    return nullptr;
}

void wake_process_waiters(u64 parent) {
    for (auto& waiter : threads) {
        if (waiter.process == nullptr || waiter.process->pid != parent ||
            waiter.state != thread_state::blocked ||
            waiter.wait_kind != thread_wait_kind::process || waiter.wait_target != 0) continue;
        bool has_children = false;
        completion_record* item = next_process_completion(parent, has_children);
        if (item != nullptr) {
            // Bind the real PID before publishing ready. This claim survives
            // until deferred copyout, exactly as for a precise PID waiter.
            waiter.wait_target = item->status.pid;
            waiter.state = thread_state::ready;
        } else if (!has_children) {
            // All native PIDs are positive and at most INT64_MAX. This private
            // sentinel tells deferred delivery to return no-child unchanged.
            waiter.wait_target = ~u64{0};
            waiter.state = thread_state::ready;
        }
    }
}

void finish_task(process_record* task, process_outcome outcome, i64 code,
                  u64 vector, u64 address, u64 instruction) {
    if (task->state == task_state::dead) { return; }
    if (process_on_cpu(task, true)) {
        // Revoke user execution before touching I/O authority, output buffers,
        // completion accounting, or thread stacks owned by a remote CPU.
        if (!task->remote_exit_pending) {
            task->deferred_outcome = outcome; task->deferred_code = code;
            task->deferred_vector = vector; task->deferred_address = address;
            task->deferred_instruction = instruction;
            task->remote_exit_pending = true;
            task->closing = true;
        }
        const u32 peers = process_cpu_mask(task) & ~(1u << current_cpu_id());
        for (u32 cpu = 0; cpu < cpu_capacity; ++cpu)
            if (peers & (1u << cpu)) (void)request_reschedule(cpu);
        return;
    }
    task->remote_exit_pending = false;
#if XOS_FOREIGN_DOMAIN
    domain_release(task);
#endif
#if XOS_USER_CONSOLE
    if (task->pid == console_pid) platform::stop_console_transport();
#endif
    if (task->pid == files_pid) {
        for (const auto& endpoint : endpoints) {
            if (endpoint.used && endpoint.session_response && endpoint.sender_pid == task->pid) {
                wake_ipc_waiters(endpoint.handle, pipe_error_broken, thread_wait_kind::ipc_receive);
            }
        }
    }
    if (local_accounting().process == &task->cpu) { local_accounting().stop(execution_counter()); }
    device_revoke_process(task->pid);
#if XOS_PC_RUNTIME
    release_pc_speaker(task);
    revoke_pc_speaker_controller(task);
#endif
    if (task->continuation.active()) {
        if (!task->continuation.cancelled) {
            task->deferred_outcome=outcome; task->deferred_code=code;
            task->deferred_vector=vector; task->deferred_address=address; task->deferred_instruction=instruction;
            task->closing=true; task->continuation.cancel();
            // Explicit cancellation still follows its ancestry while VM work
            // unwinds; committed children survive an ordinary parent exit.
            for (auto& child : tasks) {
                if (child.state != task_state::free && child.state != task_state::dead &&
                    ((outcome == process_outcome::killed && child.cancel_parent == task->pid) ||
                     (child.parent == task->pid && child.state == task_state::building))) {
                    finish_task(&child, process_outcome::killed, -9);
                }
            }
        }
        return;
    }
    // An anonymous transaction may have prepared empty tables next to a
    // shared-grant leaf. Revoking that leaf can prune those tables before
    // the publishing phase installs its staged pages. Keep IPC mappings
    // alive until cancellation finishes publishing or rolling back; the
    // closing process cannot return to user code in the meantime.
    ipc_v1_revoke_process(task->pid);
#if XOS_PC_RUNTIME
    quarantine_com1(task);
#endif
    release_channels(task->pid);
    (void)input_lease.remove(task->pid);
#if XOS_PC_RUNTIME
    display_release(task->pid);
#endif
    task->closing = true;
    task->state = task_state::dead;
    for (auto& thread : threads) {
        if (thread.process == task && thread.state != thread_state::free) {
            thread.output.reset();
            thread.state = thread_state::dead;
            thread.user_pin.clear();
            thread.wait_kind = thread_wait_kind::none;
        }
    }
    task->exit_code = static_cast<i32>(code);
    if (task->completion_slot != 0) {
        auto& item = completions[task->completion_slot - 1];
        item.status = {1, outcome, task->pid, code, vector, address, instruction};
        item.cpu = task->cpu;
        item.cpu.include(task->child_cpu);
        item.ready = true;
        for (auto& parent : threads) {
            if (parent.process != nullptr && parent.process->pid == task->parent &&
                parent.state == thread_state::blocked && parent.wait_kind == thread_wait_kind::process &&
                parent.wait_target == task->pid) { parent.state = thread_state::ready; }
        }
        wake_process_waiters(task->parent);
    }
    // Unstarted constructors lose their owner. Runnable children instead pass
    // to the kernel reaper; their cancellation ancestry follows the live tree.
    for (auto& child : tasks) {
        if (child.state == task_state::free || child.state == task_state::dead) { continue; }
        if ((outcome == process_outcome::killed && child.cancel_parent == task->pid) ||
            (child.parent == task->pid && child.state == task_state::building)) {
            finish_task(&child, process_outcome::killed, -9);
        } else {
            if (child.parent == task->pid) { child.parent = 0; child.completion_slot = 0; }
            if (child.cancel_parent == task->pid) { child.cancel_parent = task->cancel_parent; }
        }
    }
    for (auto& item : completions) {
        if (item.used && item.parent == task->pid) { item = completion_record{}; }
    }
    mark_reap(task);
}

void terminate_user_fault(const interrupt_frame& frame, u64 fault_address) {
    format::text("[task] event=fault pid=");
    format::decimal(active_process() != nullptr ? active_process()->pid : 0);
    format::text(" vector=");
    format::decimal(static_cast<u32>(frame.vector));
    format::text(instruction_label);
    format::hex(frame.instruction);
    if (frame.vector == 14) {
        format::text(fault_address_label);
        format::hex(fault_address);
    }
    format::text(" result=killed tid=");
    format::decimal(active_thread() != nullptr ? active_thread()->tid : 0);
    format::text("\r\n");
    if (active_process() != nullptr) {
        finish_task(active_process(), process_outcome::faulted, 0, frame.vector, fault_address, frame.instruction);
    }
}

void reject_user_return() {
    format::text("[task] event=invalid_user_return pid=");
    format::decimal(active_process() != nullptr ? active_process()->pid : 0);
    format::text(" result=killed tid=");
    format::decimal(active_thread() != nullptr ? active_thread()->tid : 0);
    format::text("\r\n");
    if (active_process() == nullptr) halt();
    finish_task(active_process(), process_outcome::killed, -9);
}

bool cancel_foreground() {
    if (platform::debug_peek() != 27) { return false; }
    for (auto& parent : threads) {
        if (parent.state != thread_state::blocked || parent.wait_kind != thread_wait_kind::process ||
            parent.process == nullptr || !parent.process->supervisor) { continue; }
        process_record* target = nullptr;
        u64 expected_parent = parent.process->pid;
        u64 expected_pid = parent.wait_target;
        for (u32 depth = 0; depth < process_capacity; ++depth) {
            process_record* next = nullptr;
            for (auto& child : tasks) {
                if (child.pid == expected_pid && child.parent == expected_parent &&
                    child.state != task_state::free && child.state != task_state::dead) {
                    next = &child; break;
                }
            }
            if (next == nullptr) { break; }
            target = next;
            if (next->foreground_active) {
                (void)platform::debug_read();
                next->foreground_cancelled = true;
                for (u32 i = 0; i < next->foreground.count; ++i) {
                    for (auto& member : tasks) {
                        if (member.pid == next->foreground.pids[i] && member.parent == next->pid &&
                            member.state != task_state::free && member.state != task_state::dead) {
                            finish_task(&member, process_outcome::killed, -27);
                        }
                    }
                }
                format::text("[process] event=cancelled_by_escape pipeline_parent=");
                format::decimal(next->pid); format::text("\r\n");
                return true;
            }
            thread_record* waiter = nullptr;
            for (auto& thread : threads) {
                if (thread.process == next && thread.state == thread_state::blocked &&
                    thread.wait_kind == thread_wait_kind::process && thread.wait_target != 0) {
                    waiter = &thread; break;
                }
            }
            if (waiter == nullptr) { break; }
            expected_parent = next->pid;
            expected_pid = waiter->wait_target;
        }
        if (target != nullptr) {
            (void)platform::debug_read();
            const u64 pid = target->pid;
            finish_task(target, process_outcome::killed, -27);
            format::text("[process] event=cancelled_by_escape pid="); format::decimal(pid);
            format::text("\r\n");
            return true;
        }
    }
    return false;
}

void deliver_wait(thread_record* thread, interrupt_frame* frame) {
    if (thread->wait_kind == thread_wait_kind::device_irq) {
        if (thread->ipc_v1_pins[0].active() && user_range_ok(thread->wait_buffer, sizeof(device_output), true))
            copy_to_user(thread->wait_buffer, &thread->device_result, sizeof(device_output));
        else frame->result = static_cast<u64>(device_fault);
        thread->ipc_v1_pins[0].clear();
        thread->device_result = {}; thread->device_event_token = 0;
        thread->wait_kind = thread_wait_kind::none;
        return;
    }
    if (thread->wait_kind == thread_wait_kind::ipc_v1_wait_set) {
        ipc_v1_wait_set_wait request{};
        const u32 count = frame->result == 0 ? thread->ipc_v1_event_count :
            (frame->result == static_cast<u64>(ipc_v1_error::buffer_too_small) ? thread->ipc_v1_event_count : 0);
        if (frame->result == 0 && count == 0) { frame->result = static_cast<u64>(ipc_v1_error::would_block); }
        if (user_range_ok(thread->ipc_v1_request_address, sizeof(request), true)) {
            copy_from_user(&request, thread->ipc_v1_request_address, sizeof(request));
            request.count_out = count;
            copy_to_user(thread->ipc_v1_request_address, &request, sizeof(request));
            if (frame->result == 0 && count != 0) {
                copy_to_user(thread->ipc_v1_payload_address, thread->ipc_v1_events,
                             static_cast<u64>(count) * sizeof(ipc_v1_wait_event));
            }
        } else { frame->result = static_cast<u64>(ipc_v1_error::address); }
        for (auto& pin : thread->ipc_v1_pins) { pin.clear(); }
        thread->ipc_v1_request_address = thread->ipc_v1_payload_address = 0;
        thread->ipc_v1_payload_capacity = thread->ipc_v1_event_count = 0;
        thread->wait_kind = thread_wait_kind::none;
        return;
    }
    if (thread->wait_kind == thread_wait_kind::ipc_v1_notification) {
        ipc_v1_notification_wait request{};
        if (user_range_ok(thread->ipc_v1_request_address, sizeof(request), true)) {
            copy_from_user(&request, thread->ipc_v1_request_address, sizeof(request));
            request.bits_out = frame->result == 0 ? thread->ipc_v1_label : 0;
            copy_to_user(thread->ipc_v1_request_address, &request, sizeof(request));
        } else { frame->result = static_cast<u64>(ipc_v1_error::address); }
        for (auto& pin : thread->ipc_v1_pins) { pin.clear(); }
        thread->ipc_v1_request_address = 0;
        thread->ipc_v1_label = 0;
        thread->wait_kind = thread_wait_kind::none;
        return;
    }
    if (thread->wait_kind == thread_wait_kind::ipc_v1_call) {
        ipc_v1_call request{};
        const bool valid = user_range_ok(thread->ipc_v1_request_address, sizeof(request), true) &&
            user_range_ok(thread->ipc_v1_reply_address, thread->ipc_v1_length, true);
        if (valid) {
            copy_from_user(&request, thread->ipc_v1_request_address, sizeof(request));
            request.reply_length_out = thread->ipc_v1_length;
            request.phase_out = thread->ipc_v1_phase;
            request.reply_label_out = thread->ipc_v1_label;
            copy_to_user(thread->ipc_v1_request_address, &request, sizeof(request));
            if (frame->result == 0 && thread->ipc_v1_phase == static_cast<u32>(ipc_v1_call_phase::replied) &&
                thread->ipc_v1_length != 0) {
                copy_ipc_payload(reinterpret_cast<void*>(thread->ipc_v1_reply_address),
                                 thread->ipc_v1_payload, thread->ipc_v1_length);
            }
        } else { frame->result = static_cast<u64>(ipc_v1_error::address); }
        for (auto& pin : thread->ipc_v1_pins) { pin.clear(); }
        thread->wait_kind = thread_wait_kind::none;
        thread->wait_target = 0;
        thread->ipc_v1_request_address = thread->ipc_v1_reply_address = 0;
        thread->ipc_v1_length = thread->ipc_v1_phase = 0;
        thread->ipc_v1_label = 0;
        return;
    }
    if (thread->wait_kind == thread_wait_kind::ipc_v1_receive) {
        bool valid = user_range_ok(thread->ipc_v1_request_address, sizeof(ipc_v1_receive), true) &&
            (frame->result != 0 || user_range_ok(thread->ipc_v1_payload_address, thread->ipc_v1_length, true));
        if (thread->ipc_v1_wait_action == static_cast<u32>(ipc_v1_action::reply_receive)) {
            ipc_v1_reply_receive request{};
            valid = user_range_ok(thread->ipc_v1_request_address, sizeof(request), true) &&
                (frame->result != 0 || user_range_ok(thread->ipc_v1_payload_address, thread->ipc_v1_length, true));
            if (valid) {
                copy_from_user(&request, thread->ipc_v1_request_address, sizeof(request));
                request.reply_consumed_out = thread->ipc_v1_reply_consumed;
                request.receive_length_out = thread->ipc_v1_length;
                request.label_out = thread->ipc_v1_label;
                request.badge_out = thread->ipc_v1_badge;
                request.next_reply_token_out = thread->ipc_v1_token;
                copy_to_user(thread->ipc_v1_request_address, &request, sizeof(request));
            }
        } else if (valid) {
            ipc_v1_receive request{};
            copy_from_user(&request, thread->ipc_v1_request_address, sizeof(request));
            request.message_length_out = thread->ipc_v1_length;
            request.label_out = thread->ipc_v1_label;
            request.badge_out = thread->ipc_v1_badge;
            request.reply_token_out = thread->ipc_v1_token;
            copy_to_user(thread->ipc_v1_request_address, &request, sizeof(request));
        }
        if (valid && frame->result == 0 && thread->ipc_v1_length != 0) {
            copy_ipc_payload(reinterpret_cast<void*>(thread->ipc_v1_payload_address), thread->ipc_v1_payload, thread->ipc_v1_length);
        }
        if (!valid) { frame->result = static_cast<u64>(ipc_v1_error::address); }
        for (auto& pin : thread->ipc_v1_pins) { pin.clear(); }
        thread->wait_kind = thread_wait_kind::none;
        thread->wait_target = 0;
        thread->ipc_v1_request_address = thread->ipc_v1_payload_address = 0;
        thread->ipc_v1_length = 0;
        thread->ipc_v1_label = thread->ipc_v1_badge = thread->ipc_v1_token = 0;
        thread->ipc_v1_wait_action = thread->ipc_v1_reply_consumed = 0;
        return;
    }
    if (thread->wait_kind != thread_wait_kind::process) { return; }
    completion_record* item = completion_for(thread->process->pid, thread->wait_target);
    if (item == nullptr) { frame->result = static_cast<u64>(process_error_denied); }
    else if (!item->ready) { frame->result = static_cast<u64>(process_error_state); }
    else if (user_range_ok(thread->wait_buffer, sizeof(process_status), true)) {
        copy_to_user(thread->wait_buffer, &item->status, sizeof(process_status));
        thread->process->child_cpu.include(item->cpu);
        *item = completion_record{};
        frame->result = 0;
    } else { frame->result = static_cast<u64>(process_error_invalid); }
    thread->user_pin.clear();
    thread->wait_kind = thread_wait_kind::none;
    thread->wait_target = 0;
    wake_process_waiters(thread->process->pid);
}

#if !XOS_PC_RUNTIME
// An idle secondary may be in its long WFI interval. Spread bursts of
// new threads across online CPUs even before the first SGI is serviced.
void place_fresh(thread_record& thread) {
    static u32 cursor;
    const u32 mask = online_cpu_mask();
    for (u32 i = 0; i < cpu_capacity; ++i) {
        const u32 cpu = (cursor + i) % cpu_capacity;
        if (cpu == current_cpu_id() || !(mask & (1u << cpu)) || !scheduler_cores[cpu].idle) continue;
        cursor = (cpu + 1) % cpu_capacity;
        thread.scheduler_wait.owner_cpu = cpu;
        if (thread.main) thread.process->scheduler_cpu = cpu;
        (void)request_reschedule(cpu);
        return;
    }
}
#endif

thread_record* pick_ready() {
    // A VM continuation pins its owner. Parallel user threads migrate
    // individually only when ready, with no live wait or executing frame.
    thread_record* steal = nullptr;
    for (u32 i = 0; i < system_thread_capacity; ++i) {
        const u32 index = (local_cursor() + i) % system_thread_capacity;
        auto* selected = threads.get(index);
        if (!selected) continue;
        thread_record& thread = *selected;
        if (thread.process == nullptr || thread.process->remote_exit_pending ||
            thread.process->state == task_state::building ||
            thread.process->state == task_state::dead) { continue; }
        if (thread.process->continuation.active() &&
            thread.tid != thread.process->continuation.owner_tid) { continue; }
        if (thread.state == thread_state::ready || thread.state == thread_state::fresh) {
            if (thread.scheduler_wait.owner_cpu != local_core().cpu_id) {
                if (!steal && !thread.process->closing && !thread.process->continuation.active() &&
                    (XOS_PC_RUNTIME ? !process_on_cpu(thread.process) : !thread_on_cpu(&thread))) steal = &thread;
                continue;
            }
            local_cursor() = (index + 1) % system_thread_capacity;
            return &thread;
        }
    }
    if (steal) {
        const u32 source = steal->scheduler_wait.owner_cpu;
#if XOS_PC_RUNTIME
        for (auto& thread : threads) {
            if (thread.process == steal->process) thread.scheduler_wait.owner_cpu = local_core().cpu_id;
        }
        steal->process->scheduler_cpu = local_core().cpu_id;
#else
        steal->scheduler_wait.owner_cpu = local_core().cpu_id;
        if (steal->main) steal->process->scheduler_cpu = local_core().cpu_id;
#endif
        local_cursor() = (slot_index(threads, steal) + 1) % system_thread_capacity;
        // Pending wake slots migrate with the thread. Old inbox records still
        // carry the former owner and cannot wake the transferred generation.
        ++scheduler_migrations;
        if (scheduler_migrations <= 16 && (XOS_PC_RUNTIME || process_trace_enabled)) {
            format::text("[sched] event=migrate pid="); format::decimal(steal->process->pid);
            format::text(" from="); format::decimal(source);
            format::text(" to="); format::decimal(local_core().cpu_id);
            format::text("\r\n");
        }
        return steal;
    }
    return nullptr;
}

void switch_to(thread_record* thread) {
    if (thread->scheduler_wait.owner_cpu != local_core().cpu_id ||
        !local_core().select(thread, thread->process, thread->tid)) {
        format::text("[sched] invalid core ownership\r\n");
        halt();
    }
    active_process()->state = task_state::running;
    thread->state = thread_state::running;
#if XOS_PC_RUNTIME
    if (active_process()->pc_speaker_io && !active_process()->pc_speaker_lease_started) {
        const u64 now = clock::monotonic_ns();
        active_process()->pc_speaker_lease_started = true;
        active_process()->pc_speaker_deadline_ns = now > ~u64{0} - pc_speaker_lease_ns
            ? ~u64{0} : now + pc_speaker_lease_ns;
    }
    if (!set_user_io_permissions(active_process()->io_window_first, active_process()->io_window_length,
                                 active_process()->pc_speaker_io)) {
        format::text("[sched] event=invalid_io_permissions result=halt\r\n");
        halt();
    }
    set_kernel_stack(thread->kernel_stack_top);
#endif
    load_address_space(active_process()->cr3);
    set_thread_pointer(thread->thread_pointer);
}

interrupt_frame* make_initial_frame(thread_record* thread) {
    auto* frame = reinterpret_cast<interrupt_frame*>(thread->kernel_stack_top - sizeof(interrupt_frame));
    initial_frame(*frame, thread->main ? thread->process->entry : thread->entry,
                  thread->main ? thread->process->initial_stack : thread->initial_stack,
                  thread->main ? thread->process->startup : thread->argument);
    return frame;
}

void reap_threads();
void expire_waiters();
void expire_process_cleanup();
interrupt_frame* schedule(interrupt_frame* frame, thread_record* preferred = nullptr) {
    if (active_process() && active_process()->remote_exit_pending) {
        auto* task = active_process();
        finish_task(task, task->deferred_outcome, task->deferred_code, task->deferred_vector,
                    task->deferred_address, task->deferred_instruction);
    }
    drain_scheduler_wakes();
    if (active_thread() != nullptr) { commit_user_output(); }
    if (local_accounting().valid) { local_accounting().stop(execution_counter()); }
#if XOS_FOREIGN_DOMAIN
    domain_expire();
#endif
    expire_process_cleanup();
    expire_waiters();
    reap_dead();
    reap_threads();
    if (active_thread() != nullptr && active_thread()->state != thread_state::dead) {
        auto& outgoing = *active_thread();
        const bool was_running = outgoing.state == thread_state::running;
        if (was_running) { outgoing.state = thread_state::ready; }
        if (frame != nullptr) { outgoing.kernel_rsp = reinterpret_cast<u64>(frame); }
        fpu_save(outgoing.fpu_state);
#if XOS_FOREIGN_DOMAIN
        if (was_running && frame && interrupted_user(*frame) && outgoing.domain_request.interrupt_requested)
            (void)domain_capture_scheduled(outgoing, *frame);
#endif
    }
    for (;;) {
        thread_record* next = nullptr;
        if (preferred != nullptr) {
            thread_record* candidate = preferred;
            preferred = nullptr;
            if (candidate != active_thread() && candidate->state == thread_state::ready &&
                candidate->scheduler_wait.owner_cpu == local_core().cpu_id &&
                candidate->process != nullptr && candidate->process->state != task_state::dead &&
                candidate->process->state != task_state::building &&
                (!candidate->process->continuation.active() ||
                 candidate->tid == candidate->process->continuation.owner_tid)) {
                next = candidate;
                ++ipc_v1_direct_switch_count;
                local_cursor() = (slot_index(threads, candidate) + 1) % system_thread_capacity;
            }
        }
        if (next == nullptr) { next = pick_ready(); }
        while (next == nullptr) {
            local_core().idle = true;
            if (active_thread()) {
                // Stop using the process's CR3 and its kernel stack before
                // another CPU may finalize it. The continuation runs afresh
                // on the permanent CPU stack, with no hidden stack reference.
                load_address_space(kernel_address_space());
                enter_scheduler_idle(scheduler_idle_stack());
            }
#if XOS_PC_RUNTIME
            arch::wait_for_interrupt();
#else
            arch::wait_for_interrupt(true);
#endif
            drain_scheduler_wakes();
#if XOS_FOREIGN_DOMAIN
            domain_expire();
#endif
            expire_process_cleanup(); expire_waiters(); reap_dead();
            reap_threads(); next = pick_ready();
        }
        interrupt_frame* next_frame = next->state == thread_state::fresh
            ? make_initial_frame(next) : reinterpret_cast<interrupt_frame*>(next->kernel_rsp);
#if XOS_FOREIGN_DOMAIN
        if (next->domain_request.interrupt_requested && domain_capture_scheduled(*next, *next_frame))
            continue;
#endif
        switch_to(next);
        if (local_accounting().valid) { local_accounting().select(&next->process->cpu, &next->cpu, true, execution_counter()); }
        if (next->wait_kind == thread_wait_kind::file_fault) {
            // A ready fault waiter still carrying this kind has a terminal
            // result. Its frame is the original exception, not a syscall.
            terminate_user_fault(*next_frame, next->wait_target);
            continue;
        }
        auto& continuation = next->process->continuation;
        if (continuation.active()) {
            i64 result = 0;
            const auto step_result = continuation.step(continuation.context, continuation.phase,
                                                        vm_continuation_batch, result);
            if (step_result == vm_step::prepared && continuation.phase == vm_phase::preparing) {
                continuation.phase = vm_phase::publishing;
            } else if (step_result == vm_step::failed && continuation.phase == vm_phase::preparing) {
                continuation.failure = result;
                continuation.phase = vm_phase::rolling_back;
            } else if (step_result == vm_step::finished) {
                const bool cancelled = continuation.cancelled;
                if (continuation.phase == vm_phase::rolling_back && !cancelled) result=continuation.failure;
                if (!end_local_vm_update(next->process->vm_update)) halt();
                continuation.clear();
                if (cancelled) {
                    auto* owner = next->process;
                    finish_task(owner, owner->deferred_outcome, owner->deferred_code,
                                owner->deferred_vector, owner->deferred_address, owner->deferred_instruction);
                    continue;
                }
                next_frame->result = static_cast<u64>(result);
                if (!valid_user_return(next->process, *next_frame)) {
                    reject_user_return();
                    continue;
                }
                fpu_restore(next->fpu_state); deliver_wait(next, next_frame); return next_frame;
            } else if (step_result != vm_step::again) {
                format::text("[vm] continuation invariant failure\r\n"); halt();
            }
            next->state = thread_state::ready;
            if (local_accounting().valid) { local_accounting().stop(execution_counter()); }
            // If no other process can run, allow the unified clock and wakeups
            // to progress instead of spinning through all remaining batches.
            bool other = false;
            for (const auto& peer : threads) {
                if (peer.process && peer.process != next->process &&
                    peer.process->state != task_state::dead && peer.process->state != task_state::building &&
                    (!peer.process->continuation.active() ||
                     peer.tid == peer.process->continuation.owner_tid) &&
                    (peer.state == thread_state::ready || peer.state == thread_state::fresh)) { other=true; break; }
            }
            if (!other) { arch::wait_for_interrupt(); expire_process_cleanup(); expire_waiters(); }
            continue;
        }
        if (!valid_user_return(next->process, *next_frame)) {
            reject_user_return();
            continue;
        }
        fpu_restore(next->fpu_state); deliver_wait(next, next_frame); return next_frame;
    }
}

process_record* owned_process(u64 handle) {
    if (active_process() == nullptr) { return nullptr; }
    for (auto& task : tasks) {
        if (task.state != task_state::free && task.pid == handle && task.parent == active_process()->pid) {
            // SL1: a parent holding identity-carried create authority may operate
            // on its own building children even when legacy spawn_depth is 0.
            if (active_process()->supervisor || active_process()->spawn_depth != 0 || active_process()->can_create ||
                (task.state == task_state::building && task.replacement_pending)) { return &task; }
            return nullptr;
        }
    }
    return nullptr;
}

bool space_range_ok(u64 space, u64 address, u64 length, bool write) {
    if (length == 0) { return true; }
    if (address < process_user_begin || address >= process_user_end || length > process_user_end - address) {
        return false;
    }
    const u64 last = (address + length - 1) & ~(page_size - 1);
    for (u64 page = address & ~(page_size - 1); page <= last; page += page_size) {
        u64 physical = 0;
        page_permissions permissions{};
        if (query_page_in(space, page, &physical, &permissions) != memory_result::none ||
            !permissions.user || (write && !permissions.writable)) { return false; }
    }
    return true;
}

bool valid_user_return(const process_record* task, const interrupt_frame& frame) {
    return task != nullptr && valid_return_state(frame);
}

bool valid_process_entry(const process_record* task, const process_entry& entry) {
    u64 physical = 0;
    page_permissions permissions{};
    return aligned_instruction(entry.entry) && space_range_ok(task->cr3, entry.entry, 1, false) &&
        query_page_in(task->cr3, entry.entry & ~(page_size - 1), &physical, &permissions) == memory_result::none &&
        permissions.executable && !permissions.writable && entry.stack % 16 == 0 &&
        entry.stack >= process_stack_bottom + 16 && entry.stack <= process_startup_begin &&
        space_range_ok(task->cr3, entry.stack - 16, 16, true) &&
        entry.startup % alignof(startup_info) == 0 && entry.startup >= process_startup_begin &&
        entry.startup <= process_stack_top - sizeof(startup_info) &&
        space_range_ok(task->cr3, entry.startup, sizeof(startup_info), false);
}

// Replacing a known single-thread image does not require constructing a new
// runnable principal. Multithreaded runtime state and trusted services require
// separate replacement protocols and cannot silently take this path.
i64 replacement_caller_error() {
    if (active_process() == nullptr || active_process()->supervisor || active_process()->block_access) { return process_error_denied; }
    // Device close/revoke can leave CPU aliases or DMA backing quarantined.
    // Require explicit successful retirement before constructing/rebinding an
    // image, while the old CR3, queues, handles and budget are still unchanged.
    if (device_store.retains_process(active_process()->pid)) return process_error_busy;
    if (active_process()->threads_enabled || active_thread() != &main_thread(active_process()) || !active_thread()->main) {
        return thread_error_unsupported;
    }
    for (const auto& peer : threads) {
        if (peer.process == active_process() && &peer != active_thread() &&
            peer.state != thread_state::free && peer.state != thread_state::dead) {
            return thread_error_unsupported;
        }
    }
    return active_process()->closing || active_process()->exit_cleanup_deadline_ns != 0 || active_thread()->leaving
        ? process_error_state : 0;
}

u64 page_align_up(u64 address) {
    return (address + page_size - 1) & ~(page_size - 1);
}

bool pinned_range(process_record* process, u64 begin, u64 end);

i64 set_heap_break(u64 requested) {
    if (active_process() == nullptr) { return process_error_state; }
    if (requested == 0) { return static_cast<i64>(active_process()->heap_break); }
    if (requested < process_heap_begin || requested > process_heap_end) {
        return process_error_invalid;
    }
    const u64 old_break = active_process()->heap_break;
    const u64 old_end = page_align_up(old_break);
    const u64 new_end = page_align_up(requested);
    local_vm_scope update(active_process()->cr3);
    if (!update.ready()) return process_error_resources;
    if (new_end > old_end) {
        const u64 add_pages = (new_end - old_end) / page_size;
        const u32 charged_pages = active_process()->user_pages + active_process()->budget_reserved_pages;
        if (charged_pages > process_max_pages || add_pages > process_max_pages - charged_pages ||
            !budget_admit(*active_process(), {0, add_pages, 0, 0, 0, 0})) {
            return process_error_resources;
        }
        u64 address = old_end;
        for (; address < new_end; address += page_size) {
            if (!add_user_page(active_process(), address, nullptr, 0, 0, {true, false, true}, vma::kind::heap)) break;
        }
        if (address != new_end) {
            if (address > old_end && process_areas(active_process()).change(old_end, address - old_end,
                    vma::kind::heap, 0, 0, false)) halt();
            for (u64 rollback = old_end; rollback < address; rollback += page_size) {
                u64 physical = 0;
                if (unmap_page_in(active_process()->cr3, rollback, &physical) == memory_result::none) {
                    (void)release_user_page(physical);
                    decommit_area_page(active_process(), rollback);
                    if (active_process()->user_pages != 0) { --active_process()->user_pages; }
                }
            }
            return process_error_resources;
        }
    } else if (new_end < old_end) {
        if (pinned_range(active_process(), new_end, old_end)) { return thread_error_busy; }
        for (u64 address = new_end; address < old_end; address += page_size) {
            u64 physical = 0;
            page_permissions permissions{};
            bool logical_write = false;
            if (query_page_in(active_process()->cr3, address, &physical, &permissions) != memory_result::none ||
                !permissions.user ||
                query_logical_write_in(active_process()->cr3, address, &logical_write) != memory_result::none ||
                !logical_write) { return process_error_state; }
        }
        if (process_areas(active_process()).change(new_end, old_end - new_end, vma::kind::heap, 0, 0, false))
            return process_error_resources;
        for (u64 address = new_end; address < old_end; address += page_size) {
            u64 physical = 0;
            if (unmap_page_in(active_process()->cr3, address, &physical) != memory_result::none ||
                release_user_page(physical) != memory_result::none) { return process_error_state; }
            decommit_area_page(active_process(), address);
            if (active_process()->user_pages != 0) { --active_process()->user_pages; }
        }
    }
    active_process()->heap_break = requested;
    return static_cast<i64>(requested);
}


bool valid_header(const thread_header& header, u32 size) {
    return header.version == thread_abi_version && header.size == size && header.reserved == 0;
}

template<class T> i64 read_thread_request(u64 address, T& request) {
    if (!user_range_ok(address, sizeof(T), false)) { return thread_error_address; }
    copy_from_user(&request, address, sizeof(T));
    return valid_header(request.header, sizeof(T)) ? 0 : process_error_invalid;
}

thread_record* thread_by_id(u64 tid) {
    for (auto& thread : threads) {
        if (thread.state != thread_state::free && thread.process == active_process() && thread.tid == tid) {
            return &thread;
        }
    }
    return nullptr;
}

// A mapping cannot be removed while the kernel may still use a blocked user's
// word/result buffer. On this single CPU every caller holds the interrupt gate.
bool pinned_range(process_record* process, u64 begin, u64 end) {
    for (const auto& thread : threads) {
        if (thread.process != process || thread.state == thread_state::free ||
            thread.state == thread_state::dead) { continue; }
        if (thread.user_pin.overlaps(begin, end)) { return true; }
        for (const auto& pin : thread.ipc_v1_pins) {
            if (pin.overlaps(begin, end)) { return true; }
        }
    }
    return false;
}

// VM2 page work is staged outside the 4 KiB kernel stack. The owning process
// is frozen by vm_continuation while these records are live.
struct vm2_page_transaction {
    process_record* owner;
    u64 address, end;
    u32 operation, protection, pages, cursor, prepared, staged_count;
    bool allocation_pass, rollback_started, trace, staging_reported, publish_reported;
    i64 fail_page, fail_table;
    u64 staged[anonymous_vm::max_page_batch];
};
object_table<vm2_page_transaction, process_capacity> vm2_page_transactions;

i64 vm2_pressure(const process_record& owner, u32 operation, const char* cause, u32 free_pages, u64 domain = 0) {
    if (process_trace_enabled) {
        format::text("[vm2-pressure] pid="); format::decimal(owner.pid);
        format::text(" operation="); format::decimal(operation);
        format::text(" cause="); format::text(cause);
        format::text(" free_pages="); format::decimal(free_pages);
        format::text(" domain="); format::decimal(domain);
        format::text("\r\n");
    }
    return anonymous_vm::resources;
}

void release_process_metadata(process_record* task) {
    const u32 index = slot_index(tasks, task);
    fork_copies.release(index);
    vm1_probe_regions.release(index);
    vm2_failures.release(index);
    vm2_page_transactions.release(index);
#if XOS_VM1_PROBE
    vm2_probe_states.release(index);
#endif
    tasks.release(index);
}
void collect_vm_metadata() {
    for (u32 index = 0; index < process_capacity; ++index) {
        const auto* task = tasks.get(index);
        if (!task || !task->continuation.active()) {
            vm2_page_transactions.release(index);
#if XOS_VM1_PROBE
            vm2_probe_states.release(index);
#endif
        }
    }
}

vm_step vm2_page_step(void* opaque, vm_phase phase, u32 budget, i64& result) {
    auto& tx=*static_cast<vm2_page_transaction*>(opaque);
    auto& owner=*tx.owner;
    const auto requested=static_cast<vm_page_protection>(tx.protection);
    if (phase==vm_phase::preparing) {
        // Check all existing pages and pins before allocating, preserving error precedence.
        while (budget-- && tx.cursor<tx.pages) {
            const u32 index=tx.cursor;
            const u64 address=tx.address+u64{index}*page_size;
            u64 physical=0; vm_page_protection old{};
            const auto lookup=vm_lookup_page_in(owner.cr3,address,&physical,&old);
            if (lookup!=memory_result::none && lookup!=memory_result::not_mapped) {
                result=anonymous_vm::invalid; return vm_step::failed;
            }
            const bool exists=lookup==memory_result::none;
            if (!tx.allocation_pass) {
                if (tx.operation==2) {
                    const auto area = exists ? vma::area{} : demand_zero_area(owner, address);
                    if ((exists && old!=requested) || (area.demand_zero && area.protection!=tx.protection)) {
                        result=anonymous_vm::invalid; return vm_step::failed;
                    }
                }
                if (exists && tx.operation==3 && (static_cast<u32>(old) & ~tx.protection) &&
                    pinned_range(&owner,address,address+page_size)) {
                    result=-5; return vm_step::failed;
                }
            } else {
                tx.staged[index]=0;
                if (!exists && tx.protection!=0 &&
                    (tx.operation!=3 || !demand_zero_area(owner,address).demand_zero)) {
                    u64 domain=0;
                    const char* cause=nullptr;
                    if (owner.user_pages>=process_max_pages || tx.staged_count>=process_max_pages-owner.user_pages) {
                        cause="process_limit";
                    } else if (!budget_admit(owner,{0,1,0,0,0,0},&domain)) {
                        cause="tree_budget";
                    } else if (tx.fail_page>=0 && static_cast<i64>(tx.staged_count)==tx.fail_page) {
                        cause="injected_data";
                    } else if (allocate_user_page(&physical)!=memory_result::none) {
                        cause=memory_status().free_pages ? "data_allocator" : "physical_data";
                    }
                    if (cause) {
                        result=vm2_pressure(owner,tx.operation,cause,memory_status().free_pages,domain);
                        return vm_step::failed;
                    }
                    const bool table_injection=tx.fail_table>=0;
                    if (table_injection) memory_self_test_fail_after(tx.fail_table);
                    u32 table_free_pages=0;
                    const auto table_result=vm_prepare_page_in(owner.cr3,address,&table_free_pages);
                    const bool table_injected=table_injection && memory_self_test_remaining()==0;
                    if (table_injection) { memory_self_test_fail_after(-1); tx.fail_table=-1; }
                    if (table_result!=memory_result::none) {
                        if (table_result==memory_result::out_of_memory) {
                            cause=table_free_pages ? (table_injected ? "injected_table" : "table_allocator") : "physical_table";
                        } else {
                            cause="table_state";
                            table_free_pages=memory_status().free_pages;
                        }
                        result=vm2_pressure(owner,tx.operation,cause,table_free_pages);
                        (void)release_user_page(physical); vm_prune_empty_page_tables_in(owner.cr3,address);
                        return vm_step::failed;
                    }
                    tx.staged[index]=physical; ++tx.staged_count; ++owner.budget_reserved_pages;
                    if (tx.trace && !tx.staging_reported && tx.staged_count==64) {
                        format::text("[vm2-pages] staging\r\n"); tx.staging_reported=true;
                    }
                }
                tx.prepared=index+1;
            }
            ++tx.cursor;
        }
        if (tx.cursor==tx.pages) {
            tx.cursor=0;
            if (!tx.allocation_pass) {
                const auto& regions=vm1_probe_regions[slot_index(tasks, &owner)];
                result = regions.check_pages(tx.address, tx.end - tx.address, tx.operation, tx.protection);
                if (result) {
                    if (result==anonymous_vm::resources)
                        vm2_pressure(owner,tx.operation,"regions",memory_status().free_pages);
                    return vm_step::failed;
                }
                tx.allocation_pass=true; return vm_step::again;
            }
            return vm_step::prepared;
        }
        return vm_step::again;
    }
    if (phase==vm_phase::rolling_back) {
        if (!tx.rollback_started) { tx.cursor=0; tx.rollback_started=true; }
        while (budget-- && tx.cursor<tx.prepared) {
            const u32 index=tx.cursor++;
            if (tx.staged[index]) {
                (void)release_user_page(tx.staged[index]);
                vm_prune_empty_page_tables_in(owner.cr3,tx.address+u64{index}*page_size);
                tx.staged[index]=0;
                if (!owner.budget_reserved_pages) halt();
                --owner.budget_reserved_pages;
            }
        }
        if (tx.cursor==tx.prepared) { result=0; return vm_step::finished; }
        return vm_step::again;
    }
    if (phase==vm_phase::publishing) {
        if (tx.trace && !tx.publish_reported) {
            format::text("[vm2-pages] publishing\r\n"); tx.publish_reported=true;
        }
        while (budget-- && tx.cursor<tx.pages) {
            const u32 index=tx.cursor++;
            const u64 address=tx.address+u64{index}*page_size;
            u64 physical=0; vm_page_protection old{};
            const auto lookup=vm_lookup_page_in(owner.cr3,address,&physical,&old);
            if (tx.staged[index]) {
                if (lookup!=memory_result::not_mapped || vm_install_page_in(owner.cr3,address,tx.staged[index],requested)!=memory_result::none) halt();
                tx.staged[index]=0; ++owner.user_pages;
                if (!owner.budget_reserved_pages) halt();
                --owner.budget_reserved_pages;
            } else if (lookup==memory_result::none) {
                if (tx.operation==3 && old!=requested &&
                    vm_protect_page_in(owner.cr3,address,requested)!=memory_result::none) halt();
                if (tx.operation==2 && demand_zero_area(owner,address).demand_zero) {
                    if (!owner.demand_zero_resident) halt();
                    --owner.demand_zero_resident;
                }
            } else if (lookup!=memory_result::not_mapped) halt();
        }
        if (tx.cursor==tx.pages) {
            // Only this process can change its anonymous ranges. Reapply the
            // preflighted change while preserving live nonanonymous revocations.
            auto& regions=vm1_probe_regions[slot_index(tasks, &owner)];
            if (regions.stage_pages(tx.address, tx.end - tx.address, tx.operation, tx.protection)) halt();
            result=0; return vm_step::finished;
        }
        return vm_step::again;
    }
    halt();
}

memory_result vm2_release_scan(u64 space, vm2_release_transaction& tx, bool& found) {
    if (tx.operation == static_cast<u32>(vm_operation::unmap))
        return vm_scan_page_in(space, &tx.cursor, tx.end, &found);

    u64 physical = 0;
    vm_page_protection protection{};
    const auto lookup = vm_lookup_page_in(space, tx.cursor, &physical, &protection);
    tx.cursor += page_size;
    found = lookup == memory_result::none;
    return lookup == memory_result::not_mapped ? memory_result::none : lookup;
}

vm_step vm2_release_step(void* opaque, vm_phase phase, u32 budget, i64& result) {
    auto& owner = *static_cast<process_record*>(opaque);
    auto& tx = owner.vm_release;
    const bool unmap = tx.operation == static_cast<u32>(vm_operation::unmap);
    const u32 page_limit = unmap ? process_max_pages : anonymous_vm::max_page_batch;
    auto& regions = vm1_probe_regions[slot_index(tasks, &owner)];

    if (phase == vm_phase::preparing) {
        while (budget-- && tx.cursor < tx.end) {
            const u64 address = tx.cursor;
            bool found = false;
            if (vm2_release_scan(owner.cr3, tx, found) != memory_result::none) {
                result = anonymous_vm::invalid;
                return vm_step::failed;
            }
            if (!found) continue;
            if (!unmap && pinned_range(&owner, address, address + page_size)) {
                result = vm_error_busy;
                return vm_step::failed;
            }
            if (tx.remaining_pages == page_limit) {
                result = vm2_pressure(owner, tx.operation, "transaction_limit", memory_status().free_pages);
                return vm_step::failed;
            }
            ++tx.remaining_pages;
        }
        if (tx.cursor < tx.end) return vm_step::again;
        if (!unmap) {
            result = regions.check_pages(tx.begin, tx.end - tx.begin, tx.operation, 0);
            if (result) {
                if (result == anonymous_vm::resources)
                    vm2_pressure(owner, tx.operation, "regions", memory_status().free_pages);
                return vm_step::failed;
            }
        }
        tx.cursor = tx.begin;
        return vm_step::prepared;
    }

    if (phase == vm_phase::rolling_back) {
        // Preparation only walks existing leaves and checks VMA capacity.
        result = 0;
        return vm_step::finished;
    }

    if (phase != vm_phase::publishing) halt();
    if (tx.trace) {
        format::text("[vm2-pages] publishing\r\n");
        tx.trace = false;
    }
    // The owner cannot run another syscall while the continuation is active.
    // Removing a leaf may prune an empty table, so rescan by virtual address.
    while (budget-- && tx.remaining_pages && tx.cursor < tx.end) {
        const u64 address = tx.cursor;
        bool found = false;
        if (vm2_release_scan(owner.cr3, tx, found) != memory_result::none) halt();
        if (!found) continue;
        u64 physical = 0;
        if (vm_remove_page_in(owner.cr3, address, &physical) != memory_result::none ||
            release_user_page(physical) != memory_result::none || !owner.user_pages) halt();
        if (regions.areas().find(address).demand_zero) {
            if (!owner.demand_zero_resident) halt();
            --owner.demand_zero_resident;
        }
        --owner.user_pages;
        --tx.remaining_pages;
    }
    if (tx.remaining_pages) {
        if (tx.cursor == tx.end) halt();
        return vm_step::again;
    }

    // Revocation and thread reaping may have removed unrelated VMAs between
    // steps. Apply the preflighted change to the live anonymous intervals.
    const u64 length = tx.end - tx.begin;
    if (regions.stage_pages(tx.begin, length, tx.operation, 0)) halt();
    result = 0;
    return vm_step::finished;
}

bool release_thread_range(thread_record& thread, u64 begin, u64 end) {
    if (begin < end) {
        auto& areas = process_areas(thread.process);
        const auto owner = areas.find(begin);
        if (!owner.end || areas.change(begin, end - begin, owner.type, owner.owner, 0, false)) halt();
    }
    for (u64 address = begin; address < end; address += page_size) {
        u64 physical = 0;
        const auto removed = unmap_page_in(thread.process->cr3, address, &physical);
        if (removed == memory_result::none) {
            (void)release_user_page(physical);
            decommit_area_page(thread.process, address);
            if (thread.process->user_pages != 0) { --thread.process->user_pages; }
        } else if (removed != memory_result::not_mapped) return false;
        // A completed worker owns no future use of these leaf tables. Keep
        // populated siblings, but return empty user tables just as VM/device
        // teardown does; the high arena otherwise retains two PTs per slot.
        vm_prune_empty_page_tables_in(thread.process->cr3, address);
    }
    return true;
}

void deliver_scheduler_wake(thread_record& thread, i64 result) {
    thread.wake_generation = 0;
    if (thread.wait_kind == thread_wait_kind::file_fault) {
        // Retry the original instruction with every exception register intact.
        // A failed fault keeps its address/kind for the scheduler's fatal path.
        if (!result) { thread.wait_kind = thread_wait_kind::none; thread.wait_target = 0; }
        thread.state = thread_state::ready;
        return;
    }
    auto* saved = reinterpret_cast<interrupt_frame*>(thread.kernel_rsp);
    saved->result = static_cast<u64>(result);
    thread.user_pin.clear();
    if (thread.wait_kind != thread_wait_kind::ipc_v1_call &&
        thread.wait_kind != thread_wait_kind::ipc_v1_receive &&
        thread.wait_kind != thread_wait_kind::ipc_v1_notification &&
        thread.wait_kind != thread_wait_kind::ipc_v1_wait_set &&
        thread.wait_kind != thread_wait_kind::device_irq) {
        thread.wait_kind = thread_wait_kind::none;
    }
    thread.wait_target = 0;
    thread.wait_channel_count = 0;
    thread.state = thread_state::ready;
}

void drain_scheduler_wakes() {
    // Bounded even when future remote producers keep publishing. No queue lock
    // is held during pin release or any source-specific completion handling.
    for (u32 count = 0; count < scheduler_wake_capacity; ++count) {
        scheduler::wake_record wake{};
        if (local_core().wakes.pop(local_core().cpu_id, wake) != scheduler::queue_result::success) break;
        auto* thread = scheduler::thread_at(threads, wake.slot);
        if (!thread || thread->state != thread_state::blocked ||
            !scheduler::matches_wait(*thread, wake, local_core().cpu_id)) continue;
        deliver_scheduler_wake(*thread, wake.result);
    }
    // Bounded admission fallback: one retained terminal result per thread.
    // Closing/reusing a slot clears it, and owner/generation checks prevent a
    // stale inbox item from claiming a later wait. No completion is overwritten.
    for (auto& thread : threads) {
        if (thread.state == thread_state::blocked &&
            thread.scheduler_wait.owner_cpu == local_core().cpu_id &&
            thread.wake_generation && thread.wake_generation == thread.scheduler_wait.generation)
            deliver_scheduler_wake(thread, thread.wake_result);
    }
}

void ready_with(thread_record& thread, i64 result) {
    if (thread.state != thread_state::blocked) return;
    if (thread.wake_generation == thread.scheduler_wait.generation) return;
    thread.wake_generation = thread.scheduler_wait.generation;
    thread.wake_result = result;
    const scheduler::wake_record wake{slot_index(threads, &thread),
        thread.scheduler_wait.owner_cpu, thread.tid, thread.scheduler_wait.generation, result};
    if (wake.owner_cpu >= cpu_capacity) halt();
    const auto admitted = scheduler_cores[wake.owner_cpu].wakes.push(wake);
    if (admitted == scheduler::queue_result::full || admitted == scheduler::queue_result::contended) {
        ++wake_backpressure;
    } else if (admitted != scheduler::queue_result::success) {
        format::text("[sched] invalid wake publication\r\n"); halt();
    }
    if (wake.owner_cpu == local_core().cpu_id) drain_scheduler_wakes();
    else (void)request_reschedule(wake.owner_cpu);
}

void reap_threads() {
    for (auto& thread : threads) {
        if (thread.state != thread_state::dead || thread.process == nullptr ||
            thread.process->state == task_state::dead || thread.process->continuation.active() || thread_on_cpu(&thread)) { continue; }
        if (thread.reaped && !thread.joiner && !thread.detached) continue;
#if XOS_PC_RUNTIME
        if (thread.process->scheduler_cpu != current_cpu_id()) {
            (void)request_reschedule(thread.process->scheduler_cpu);
            continue;
        }
#endif
        local_vm_scope update(thread.process->cr3);
        if (!update.ready()) continue; // Keep stacks, VMA ownership and result until admission succeeds.
        if (!thread.reaped) {
            if (!thread.domain_request.borrowed_memory) {
                if (pinned_range(thread.process, thread.stack_bottom, thread.stack_top) ||
                    pinned_range(thread.process, thread.tls_begin, thread.tls_end)) { continue; }
                if (!release_thread_range(thread, thread.stack_bottom, thread.stack_top) ||
                    !release_thread_range(thread, thread.tls_begin, thread.tls_end)) continue;
                release_thread_areas(thread);
            }
            if (thread.kernel_stack_top != 0) {
                (void)release_page(physical_address(reinterpret_cast<void*>(thread.kernel_stack_top - kernel_stack_bytes)));
                thread.kernel_stack_top = 0;
            }
            thread.reaped = true;
            pager_release_thread(thread);
        }
        if (thread.joiner != 0) {
            for (auto& waiter : threads) {
                if (waiter.process != thread.process || waiter.tid != thread.joiner ||
                    waiter.state != thread_state::blocked || waiter.wait_kind != thread_wait_kind::join) { continue; }
                // Reaper may run with another address space active: copy through
                // its validated physical page instead of changing the active CR3.
                u64 physical = 0; page_permissions permissions{};
                const u64 address = waiter.wait_buffer;
                if (waiter.user_pin.begin == address && waiter.user_pin.end == address + sizeof(u64) &&
                    query_page_in(waiter.process->cr3, address & ~(page_size - 1), &physical, &permissions)
                    == memory_result::none && permissions.user && permissions.writable) {
                    copy_bytes(physical_pointer(physical + (address & (page_size - 1))),
                               &thread.result, sizeof(u64));
                    ready_with(waiter, 0);
                } else { ready_with(waiter, thread_error_address); }
            }
            thread = thread_record{};
        } else if (thread.detached) { thread = thread_record{}; }
    }
    for (auto& waiter : threads) {
        if (waiter.state != thread_state::blocked || waiter.wait_kind != thread_wait_kind::exit_barrier) { continue; }
        bool stopped = true;
        for (const auto& peer : threads) {
            if (peer.process == waiter.process && &peer != &waiter &&
                peer.state != thread_state::free && peer.state != thread_state::dead &&
                peer.state != thread_state::reserved) { stopped = false; }
        }
        if (stopped) { waiter.leaving = false; ready_with(waiter, 1); }
    }
}

void expire_process_cleanup() {
    const u64 now = clock::monotonic_ns();
    for (auto& process : tasks) {
        if (process.state == task_state::free || process.state == task_state::dead ||
            process.exit_cleanup_deadline_ns == 0 || now < process.exit_cleanup_deadline_ns) { continue; }
        // Clear before finish_task: IPC revocation can expire ordinary waits.
        // A cancelled VM continuation keeps the saved failure until rollback.
        process.exit_cleanup_deadline_ns = 0;
        if (process_trace_enabled) {
            format::text("[task] event=exit_cleanup_timeout pid="); format::decimal(process.pid);
            format::text(" owner_tid="); format::decimal(process.exit_owner);
            format::text("\r\n");
        }
        finish_task(&process, process_outcome::exited, process.exit_cleanup_timeout_status);
    }
}

void expire_waiters() {
    const u64 now = clock::monotonic_ns();
    for (auto& thread : threads) {
        if (thread.state == thread_state::blocked && thread.wait_kind == thread_wait_kind::join &&
            thread_deadline_reached(now, thread.deadline_ns)) {
            // Release ownership atomically with timeout. A later join/detach
            // may still consume the target, and no stale writer retains a pin.
            for (auto& target : threads) {
                if (target.process == thread.process && target.tid == thread.wait_target &&
                    target.joiner == thread.tid) { target.joiner = 0; break; }
            }
            ready_with(thread, thread_error_timeout);
            continue;
        }
        if (thread.state == thread_state::blocked && thread.wait_kind == thread_wait_kind::device_irq &&
            thread_deadline_reached(now, thread.deadline_ns)) {
            thread.device_result = {};
            ready_with(thread, device_timeout);
            continue;
        }
        if (thread.state == thread_state::blocked &&
            thread.wait_kind == thread_wait_kind::ipc_v1_notification &&
            thread_deadline_reached(now, thread.deadline_ns)) {
            thread.ipc_v1_label = 0;
            ready_with(thread, static_cast<i64>(ipc_v1_error::timeout));
            continue;
        }
        if (thread.state == thread_state::blocked && thread.wait_kind == thread_wait_kind::ipc_v1_wait_set &&
            thread_deadline_reached(now, thread.deadline_ns)) {
            ready_with(thread, static_cast<i64>(ipc_v1_error::timeout));
            continue;
        }
        if (thread.state == thread_state::blocked && thread.wait_kind == thread_wait_kind::ipc_v1_receive &&
            thread_deadline_reached(now, thread.deadline_ns)) {
            thread.ipc_v1_length = 0;
            thread.ipc_v1_label = thread.ipc_v1_badge = thread.ipc_v1_token = 0;
            ready_with(thread, static_cast<i64>(ipc_v1_error::timeout));
            continue;
        }
        if (thread.state == thread_state::blocked && thread.wait_kind == thread_wait_kind::file_fault &&
            thread_deadline_reached(now, thread.deadline_ns)) {
            const u32 slot = thread.ipc_v1_call_slot;
            if (slot >= ipc_v1_max_pending_calls || ipc_v1_calls[slot].pager_binding == 0) halt();
            ipc_v1_wake_call(slot, static_cast<i64>(ipc_v1_error::timeout));
            ipc_v1_calls[slot] = {};
            continue;
        }
        if (thread.state == thread_state::blocked && thread.wait_kind == thread_wait_kind::ipc_v1_call &&
            thread_deadline_reached(now, thread.deadline_ns)) {
            if (thread.ipc_v1_call_slot < ipc_v1_max_pending_calls) {
                auto& call = ipc_v1_calls[thread.ipc_v1_call_slot];
                thread.ipc_v1_phase = call.state == ipc_v1_call_state::queued
                    ? static_cast<u32>(ipc_v1_call_phase::not_delivered)
                    : static_cast<u32>(ipc_v1_call_phase::delivered);
                call = ipc_v1_call_record{};
            }
            thread.ipc_v1_length = 0;
            ready_with(thread, static_cast<i64>(ipc_v1_error::timeout));
            continue;
        }
        if (thread.state == thread_state::blocked &&
            (thread.wait_kind == thread_wait_kind::word || thread.wait_kind == thread_wait_kind::sleep ||
             thread.wait_kind == thread_wait_kind::pipe_read || thread.wait_kind == thread_wait_kind::pipe_write ||
             thread.wait_kind == thread_wait_kind::channel_read ||
             thread.wait_kind == thread_wait_kind::channel_write || thread.wait_kind == thread_wait_kind::channel_many ||
             thread.wait_kind == thread_wait_kind::irq_event ||
             ((thread.wait_kind == thread_wait_kind::ipc_receive || thread.wait_kind == thread_wait_kind::ipc_send) &&
              thread.deadline_ns != 0)) &&
            thread_deadline_reached(now, thread.deadline_ns)) {
            ready_with(thread, thread.wait_kind == thread_wait_kind::sleep ? 0 : thread_error_timeout);
        }
    }
}

void* thread_syscall(interrupt_frame* frame) {
    i64 result = process_error_invalid;
    const u64 first = frame->first, second = frame->second;
    if ((frame->third != 0 && frame->result != sys_thread_join) || (second != 0 && frame->result != sys_thread_prepare &&
        frame->result != sys_thread_join && frame->result != sys_wake_word &&
        frame->result != sys_process_begin_exit && frame->result != sys_thread_info && frame->result != sys_thread_profile) ||
        (frame->result == sys_thread_begin_exit && first != 0)) {
        frame->result = static_cast<u64>(process_error_invalid); return frame;
    }
    if (active_thread()->leaving && frame->result != sys_thread_exit && frame->result != sys_exit) {
        frame->result = static_cast<u64>(process_error_state); return frame;
    }
    switch (frame->result) {
    case sys_thread_profile: {
        if (owns_pager_endpoint(*active_process())) { result = thread_error_unsupported; break; }
#if XOS_COW1_PROBE
        // COW1 deliberately does not implement the threaded copyout/pin paths.
        if (active_process()->cow1_probe_enabled) { result = thread_error_unsupported; break; }
#endif
        u32 requested_limit = thread_max_per_process;
        u64 requested_arena = thread_arena_begin;
        if (second == thread_profile_configure || second == thread_profile_extended) {
            thread_capacity_request request{};
            result = read_thread_request(first, request);
            if (result) break;
            const u32 maximum = second == thread_profile_extended ? thread_extended_max : thread_configurable_max;
            if (request.reserved || request.limit < thread_max_per_process || request.limit > maximum) {
                result = process_error_invalid; break;
            }
            requested_limit = request.limit;
            if (second == thread_profile_extended) requested_arena = thread_extended_arena_begin;
        } else if (second == 0) {
            thread_header header{};
            if (!user_range_ok(first, sizeof(header), false)) { result = thread_error_address; break; }
            copy_from_user(&header, first, sizeof(header));
            if (!valid_header(header, sizeof(header))) break;
            if (active_process()->threads_enabled) {
                requested_limit = active_process()->thread_limit;
                requested_arena = active_process()->thread_arena_base;
            }
        } else break;
        if (active_process()->threads_prepared && (requested_limit != active_process()->thread_limit || requested_arena != active_process()->thread_arena_base)) {
            result = process_error_state; break;
        }
        if (active_process()->closing || active_process()->exit_cleanup_deadline_ns != 0) { result = process_error_state; break; }
        if (!active_process()->threads_enabled || requested_limit != active_process()->thread_limit || requested_arena != active_process()->thread_arena_base) {
            // Explicit opt-in: an old ELF with a LOAD in this formerly available
            // interval remains executable but cannot opt into the new profile.
            const bool occupied = process_areas(active_process()).overlaps(
                requested_arena, requested_arena + u64{requested_limit} * thread_slot_bytes);
            if (occupied) { result = thread_error_unsupported; break; }
            active_process()->threads_enabled = true;
            active_process()->thread_limit = requested_limit;
            active_process()->thread_arena_base = requested_arena;
            auto& main = main_thread(active_process());
            main.tls_begin = process_tls_begin;
            main.tls_end = process_tls_end;
        }
        result = 0; break;
    }
    case sys_thread_prepare: {
        thread_prepare_request request{};
        result = read_thread_request(first, request);
        if (result != 0) { break; }
        if (!user_range_ok(second, sizeof(thread_reservation), true)) { result = thread_error_address; break; }
        if (!active_process()->threads_enabled) { result = thread_error_unsupported; break; }
        if (active_process()->closing || active_process()->exit_cleanup_deadline_ns != 0) { result = process_error_state; break; }
        if (request.stack_bytes < thread_stack_min || request.stack_bytes > thread_stack_max ||
            request.stack_bytes % page_size != 0 || request.tls_bytes < 16 ||
            request.tls_bytes > thread_tls_max || (request.flags & ~thread_flag_detached) != 0) {
            result = process_error_invalid; break;
        }
        bool occupied[thread_extended_max]{};
        for (const auto& peer : threads)
            if (peer.process == active_process() && peer.state != thread_state::free) occupied[peer.arena_slot] = true;
        u32 arena_slot = 0;
        while (arena_slot < active_process()->thread_limit && occupied[arena_slot]) ++arena_slot;
        if (arena_slot == active_process()->thread_limit || next_tid == 0 || next_tid > 0x7fffffffffffffff ||
            !budget_admit(*active_process(), {0, 0, 1, 0, 0, 0}) || !pager_thread_prepare_allowed(*active_process())) {
            result = process_error_resources; break;
        }
        local_vm_scope update(active_process()->cr3);
        if (!update.ready()) { result = thread_error_memory; break; }
        thread_record* target = free_thread(active_process());
        if (!target) { result = process_error_resources; break; }
        *target = thread_record{}; target->process = active_process(); target->tid = next_tid++;
        target->scheduler_wait.owner_cpu = active_process()->scheduler_cpu;
        target->arena_slot = arena_slot;
        target->state = thread_state::reserved;
        target->detached = (request.flags & thread_flag_detached) != 0;
        const u64 slot = target->arena_slot;
        const u64 base = active_process()->thread_arena_base + slot * thread_slot_bytes;
        target->stack_top = base + thread_slot_bytes;
        target->stack_bottom = target->stack_top - request.stack_bytes;
        target->tls_begin = base;
        target->tls_end = page_align_up(base + request.tls_bytes);
        u64 kernel_stack = 0;
        if (!reserve_thread_areas(*target)) {
            *target = thread_record{}; result = thread_error_memory; break;
        }
        bool success = allocate_page(&kernel_stack) == memory_result::none;
        if (success) { target->kernel_stack_top = reinterpret_cast<u64>(physical_pointer(kernel_stack)) + kernel_stack_bytes; }
        for (u64 address = target->tls_begin; success && address < target->tls_end; address += page_size) {
            success = add_user_page(active_process(), address, nullptr, 0, 0, {true, false, true}, vma::kind::tls, target->tid);
        }
        for (u64 address = target->stack_bottom; success && address < target->stack_top; address += page_size) {
            success = add_user_page(active_process(), address, nullptr, 0, 0, {true, false, true}, vma::kind::stack, target->tid);
        }
        if (!success) {
            target->state = thread_state::dead; target->detached = true;
            if (!release_thread_range(*target, target->stack_bottom, target->stack_top) ||
                !release_thread_range(*target, target->tls_begin, target->tls_end)) {
                result = thread_error_memory; break;
            }
            if (kernel_stack != 0) { (void)release_page(kernel_stack); }
            release_thread_areas(*target);
            *target = thread_record{}; result = thread_error_memory; break;
        }
        copy_bytes(target->fpu_state, fpu_template, sizeof(fpu_template));
        thread_reservation reservation{{thread_abi_version, sizeof(thread_reservation), 0}, target->tid,
            target->stack_bottom, target->stack_top, target->tls_begin, target->tls_end};
        copy_to_user(second, &reservation, sizeof(reservation));
        if (pager_client_has_binding(target->process->pid, target->process->image_generation))
            pager_reserve_thread(*target);
        active_process()->threads_prepared = true;
        result = 0; break;
    }
    case sys_thread_start: {
        thread_start_request request{};
        result = read_thread_request(first, request); if (result != 0) { break; }
        thread_record* target = thread_by_id(request.tid);
        if (target == nullptr) { result = thread_error_not_found; break; }
        if (active_process()->closing || active_process()->exit_cleanup_deadline_ns != 0 ||
            target->state != thread_state::reserved) { result = process_error_state; break; }
        u64 physical = 0; page_permissions permissions{};
        if (!aligned_instruction(request.entry) || !user_range_ok(request.entry, 1, false) ||
            query_page(request.entry & ~(page_size - 1), &physical, &permissions) != memory_result::none ||
            !permissions.executable || permissions.writable || request.stack % 16 != 0 ||
            request.stack < target->stack_bottom + 16 || request.stack > target->stack_top ||
            request.thread_pointer % 16 != 0 || request.thread_pointer < target->tls_begin ||
            request.thread_pointer > target->tls_end - 16 ||
            !user_range_ok(request.stack - 16, 16, true) || !user_range_ok(request.thread_pointer, 16, true)) {
            result = process_error_invalid; break;
        }
        target->entry = request.entry; target->argument = request.argument;
        target->initial_stack = request.stack; target->thread_pointer = request.thread_pointer;
        target->state = thread_state::fresh;
#if !XOS_PC_RUNTIME
        place_fresh(*target);
#endif
        result = 0; break;
    }
    case sys_thread_abort: {
        thread_record* target = thread_by_id(first);
        if (target == nullptr) { result = thread_error_not_found; break; }
        if (target->state != thread_state::reserved) { result = process_error_state; break; }
        if (pinned_range(active_process(), target->stack_bottom, target->stack_top) ||
            pinned_range(active_process(), target->tls_begin, target->tls_end)) { result = thread_error_busy; break; }
        local_vm_scope update(active_process()->cr3);
        if (!update.ready()) { result = thread_error_memory; break; }
        target->state = thread_state::dead; target->detached = true;
        reap_threads(); result = 0; break;
    }
    case sys_thread_info: {
        if (second == thread_info_cpu_time) {
            thread_cpu_time output{};
            result = read_thread_request(first, output);
            if (result != 0) { break; }
            thread_record* target = thread_by_id(output.tid);
            if (target == nullptr || target->state == thread_state::dead ||
                target->state == thread_state::reserved) { result = thread_error_not_found; break; }
            if (!user_range_ok(first, sizeof(output), true)) { result = thread_error_address; break; }
            if (!local_accounting().valid) { result = process_cpu_time_unavailable; break; }
            local_accounting().charge(execution_counter());
            if (!local_accounting().valid) { result = process_cpu_time_unavailable; break; }
            output.user_ns = execution_time_ns(target->cpu.user);
            output.system_ns = execution_time_ns(target->cpu.system);
            output.elapsed_ns = clock::monotonic_ns();
            output.resolution_ns = execution_resolution_ns();
            copy_to_user(first, &output, sizeof(output)); result = 0; break;
        }
        if (second != 0) { break; }
        if (!user_range_ok(first, sizeof(thread_info), true)) { result = thread_error_address; break; }
        const auto& t = *active_thread();
        thread_info info{{thread_abi_version, sizeof(thread_info), 0}, active_process()->pid, t.tid,
            t.stack_bottom, t.stack_top, t.thread_pointer};
        copy_to_user(first, &info, sizeof(info)); result = 0; break;
    }
    case sys_thread_begin_exit: {
        if (active_thread()->leaving || active_process()->closing) { result = process_error_state; break; }
        active_thread()->leaving = true;
        // Existing workers may finish their own cleanup while the process
        // owner still uses shared libc state. They cannot elect a new owner.
        if (active_process()->exit_cleanup_deadline_ns != 0) { result = 0; break; }
        bool last = true;
        for (const auto& peer : threads) {
            if (peer.process == active_process() && thread_has_user_work(peer)) { last = false; }
        }
        if (!last) { result = 0; break; }
        active_process()->closing = true; active_process()->exit_owner = active_thread()->tid;
        bool stopped = true;
        for (auto& peer : threads) {
            if (peer.process != active_process() || &peer == active_thread()) { continue; }
            if (peer.state == thread_state::reserved) { peer.state = thread_state::dead; peer.detached = true; }
            else if (peer.state != thread_state::free && peer.state != thread_state::dead) { stopped = false; }
        }
        if (stopped) { active_thread()->leaving = false; result = 1; break; }
        arm_thread_wait(*active_thread());
        active_thread()->wait_kind = thread_wait_kind::exit_barrier;
        frame->result = 1; return schedule(frame);
    }
    case sys_thread_exit: {
        if (!active_thread()->leaving && active_process()->exit_owner != active_thread()->tid) { result = process_error_state; break; }
        active_thread()->result = first;
        active_thread()->wait_kind = thread_wait_kind::none;
        active_thread()->state = thread_state::dead;
        if (active_process()->exit_owner == active_thread()->tid) {
            // Abandoning a claimed cleanup window is a failed process exit.
            const i32 status = active_process()->exit_cleanup_deadline_ns != 0
                ? active_process()->exit_cleanup_timeout_status : 0;
            active_process()->exit_cleanup_deadline_ns = 0;
            finish_task(active_process(), process_outcome::exited, status);
        }
        return schedule(frame);
    }
    case sys_process_begin_exit: {
        if (first == static_cast<u64>(process_exit_mode::cleanup_window)) {
            process_exit_cleanup_request request{};
            result = read_thread_request(second, request);
            if (result != 0) { break; }
            const u64 now = clock::monotonic_ns();
            if (request.reserved != 0 || request.timeout_status == 0 ||
                request.deadline_ns == thread_deadline_infinite || request.deadline_ns <= now ||
                request.deadline_ns - now > process_exit_cleanup_max_ns) {
                result = process_error_invalid; break;
            }
            if (active_process()->closing && active_process()->exit_owner != active_thread()->tid) {
                result = process_error_state; break;
            }
            if (active_process()->exit_owner != 0 && active_process()->exit_owner != active_thread()->tid) {
                result = thread_error_busy; break;
            }
            if (active_process()->exit_cleanup_deadline_ns == 0) {
                active_process()->exit_owner = active_thread()->tid;
                active_process()->exit_cleanup_deadline_ns = request.deadline_ns;
                active_process()->exit_cleanup_timeout_status = request.timeout_status;
                // The last-thread barrier already stopped its peers. It may
                // now use IPC/VM to finish libc just like an ordinary owner.
                active_process()->closing = false;
            }
            result = 0; break;
        }
        if (first != static_cast<u64>(process_exit_mode::stop_peers) || second != 0) { break; }
        // A bounded cleanup owner must not erase its deadline or stop a peer
        // that may still hold a libc/application lock needed by the owner.
        if (active_process()->exit_cleanup_deadline_ns != 0) {
            result = process_error_state; break;
        }
        if (active_process()->exit_owner != 0 && active_process()->exit_owner != active_thread()->tid) {
            result = process_error_state; break;
        }
#if !XOS_PC_RUNTIME
        if (!park_vm_peers(process_cpu_mask(active_process()) & ~(1u << current_cpu_id()))) {
            result = process_error_state; break;
        }
#endif
        active_process()->closing = true; active_process()->exit_owner = active_thread()->tid;
        for (auto& peer : threads) {
            if (peer.process == active_process() && &peer != active_thread() && peer.state != thread_state::free) {
                peer.state = thread_state::dead; peer.wait_kind = thread_wait_kind::none; peer.detached = true;
            }
        }
        reap_threads(); result = 0; break;
    }
    case sys_thread_join: {
        u64 until = thread_deadline_infinite;
        bool nonblocking = false;
        if (frame->third != 0) {
            thread_join_options options{};
            result = read_thread_request(frame->third, options);
            if (result != 0) { break; }
            if ((options.mode != thread_join_mode::try_wait && options.mode != thread_join_mode::deadline) ||
                (options.mode == thread_join_mode::try_wait && options.deadline_ns != 0)) {
                result = process_error_invalid; break;
            }
            nonblocking = options.mode == thread_join_mode::try_wait;
            until = options.deadline_ns;
            result = process_error_invalid;
        }
        if (first == active_thread()->tid) { result = thread_error_deadlock; break; }
        thread_record* target = thread_by_id(first);
        if (target == nullptr) { result = thread_error_not_found; break; }
        if (target->detached || target->joiner != 0 || target->state == thread_state::reserved) { break; }
        // Eight-byte alignment ensures the physical reaper copy is in one page.
        if ((second < target->stack_top && second + sizeof(u64) > target->stack_bottom) ||
            (second < target->tls_end && second + sizeof(u64) > target->tls_begin) ||
            second % 8 != 0 || !user_range_ok(second, sizeof(u64), true)) { result = thread_error_address; break; }
        if (target->state == thread_state::dead && !target->reaped) { reap_threads(); }
        if (target->reaped) {
            copy_to_user(second, &target->result, sizeof(u64)); *target = thread_record{}; result = 0; break;
        }
        if (nonblocking) { result = thread_error_busy; break; }
        if (thread_deadline_reached(clock::monotonic_ns(), until)) { result = thread_error_timeout; break; }
        if (!active_thread()->user_pin.set(second, sizeof(u64))) { result = thread_error_busy; break; }
        commit_user_output();
        target->joiner = active_thread()->tid;
        active_thread()->wait_target = first; active_thread()->wait_buffer = second;
        active_thread()->wait_kind = thread_wait_kind::join;
        active_thread()->deadline_ns = until;
        arm_thread_wait(*active_thread());
        frame->result = 0; return schedule(frame);
    }
    case sys_thread_detach: {
        thread_record* target = thread_by_id(first);
        if (target == nullptr) { result = thread_error_not_found; break; }
        if (target->detached || target->joiner != 0 || target->state == thread_state::reserved) { break; }
        target->detached = true; reap_threads(); result = 0; break;
    }
    case sys_clock_monotonic:
        result = first == 0 ? static_cast<i64>(clock::monotonic_ns()) : first == 1 ? static_cast<i64>(thread_tick_ns) : process_error_invalid;
        break;
    case sys_sleep_until:
        if (thread_deadline_reached(clock::monotonic_ns(), first)) { result = 0; break; }
        active_thread()->deadline_ns = first; active_thread()->wait_kind = thread_wait_kind::sleep;
        arm_thread_wait(*active_thread()); frame->result = 0; return schedule(frame);
    case sys_wait_word: {
        thread_wait_request request{};
        result = read_thread_request(first, request); if (result != 0) { break; }
        if (request.reserved != 0) { result = process_error_invalid; break; }
        if (request.address % 4 != 0 || !user_range_ok(request.address, 4, true)) { result = thread_error_address; break; }
        u32 value = 0; copy_from_user(&value, request.address, sizeof(value));
        if (value != request.expected) { result = thread_value_changed; break; }
        if (thread_deadline_reached(clock::monotonic_ns(), request.deadline_ns)) { result = thread_error_timeout; break; }
        if (next_wait_order == 0) { result = process_error_resources; break; }
        if (!active_thread()->user_pin.set(request.address, sizeof(u32))) { result = thread_error_busy; break; }
        commit_user_output();
        active_thread()->wait_order = next_wait_order++;
        active_thread()->wait_target = request.address;
        active_thread()->deadline_ns = request.deadline_ns;
        active_thread()->wait_kind = thread_wait_kind::word;
        arm_thread_wait(*active_thread()); frame->result = 0; return schedule(frame);
    }
    case sys_wake_word: {
        if (first % 4 != 0) { result = thread_error_address; break; }
        const bool untouched = demand_zero_access(*active_process(), first, true) &&
            vm_empty_user_leaf_in(active_process()->cr3, first & ~(page_size - 1), false);
        if (!untouched && !user_range_ok(first, 4, true)) { result = thread_error_address; break; }
        if (second > 0xffffffffull) { break; }
        // Every word waiter pins a resident page before sleeping.
        if (untouched) { result = 0; break; }
        u32 count = 0;
        while (count < second) {
            thread_record* oldest = nullptr;
            for (auto& peer : threads) {
                if (peer.process == active_process() && peer.state == thread_state::blocked &&
                    // A remote waiter stays blocked until its CPU drains the
                    // inbox. Count each published generation exactly once.
                    peer.wake_generation != peer.scheduler_wait.generation &&
                    peer.wait_kind == thread_wait_kind::word && peer.wait_target == first &&
                    (oldest == nullptr || peer.wait_order < oldest->wait_order)) { oldest = &peer; }
            }
            if (oldest == nullptr) { break; }
            ready_with(*oldest, 0); ++count;
        }
        result = count; break;
    }
    case sys_thread_stats: {
        if (!user_range_ok(first, sizeof(thread_stats), true)) { result = thread_error_address; break; }
        thread_stats stats{{thread_abi_version, sizeof(thread_stats), 0}, task_total, 0, 0, 0, 0,
            memory_status().free_pages, active_process()->user_pages, 0};
        for (const auto& peer : threads) {
            if (peer.process == active_process() && peer.kernel_stack_top != 0) { ++stats.process_kernel_stack_pages; }
            if (peer.state == thread_state::free || (!active_process()->supervisor && peer.process != active_process())) { continue; }
            ++stats.threads;
            if (peer.state == thread_state::reserved) { ++stats.reserved; }
            if (peer.state == thread_state::blocked) { ++stats.waiting; }
            if (peer.state == thread_state::dead && peer.reaped) { ++stats.results; }
        }
        copy_to_user(first, &stats, sizeof(stats)); result = 0; break;
    }
    default: break;
    }
    frame->result = static_cast<u64>(result); return frame;
}

// Fork snapshots run in bounded batches while peer threads remain frozen.
constexpr i64 fork_async_result = (-0x7fffffffffffffffLL);
i64 finish_fork_copy(fork_copy_transaction& tx) {
    auto* child=tx.child;auto* frame=tx.frame;
    if (!child || child->state!=task_state::building || !files_service_live()) return process_error_state;
    completion_record* completion=nullptr;
    completion = free_completion();
    u32 free_endpoints=0;
    for(const auto& endpoint:endpoints) if(!endpoint.used) ++free_endpoints;
    if(!completion || free_endpoints<2 || next_endpoint_handle>0xfffffffeull) return process_error_resources;
    vm1_probe_regions[slot_index(tasks, child)]=vm1_probe_regions[slot_index(tasks, active_process())];
    child->demand_zero_resident = active_process()->demand_zero_resident;
    process_areas(child).rekey(vma::kind::stack, active_thread()->tid, main_thread(child).tid);
    process_areas(child).rekey(vma::kind::tls, active_thread()->tid, main_thread(child).tid);
    process_areas(child).rekey(vma::kind::guard, active_thread()->tid, main_thread(child).tid);
    if (!inherit_stdio(child, active_process(), active_process()->stdio_mask)) {
        return process_error_resources;
    }
    // libc's copied FD table contains these exact tokens. Retain the underlying
    // objects under the new PID; global monotonic tokens are still authorized
    // by membership in each process's private reference array.
    for (u32 index = 0; index < process_max_pipe_refs; ++index) {
        const auto& reference = active_process()->pipe_references[index];
        if (!reference.used) { continue; }
        if (child->pipe_reference_count >= process_max_pipe_refs ||
            reference.pipe_index >= process_max_pipes || pipes.get(reference.pipe_index) == nullptr || !pipes[reference.pipe_index].used) {
            return process_error_resources;
        }
        child->pipe_references[index] = reference;
        pipe_retain(reference.pipe_index, reference.writable);
        ++child->pipe_reference_count;
    }
    if (child->pipe_reference_count != active_process()->pipe_reference_count) {
        return process_error_state;
    }
    child->session_request_handle = endpoint_attach(files_pid, child->pid, child->pid,
        file_message_bytes);
    child->session_response_handle = endpoint_attach(child->pid, files_pid, child->pid,
        file_message_bytes, true);
    if (child->session_request_handle == 0 || child->session_response_handle == 0) {
        return process_error_resources;
    }
    child->send_handle = child->session_request_handle;
    child->recv_handle = child->session_response_handle;
    auto& thread = main_thread(child);
    thread.stack_bottom = active_thread()->stack_bottom;
    thread.stack_top = active_thread()->stack_top;
    thread.tls_begin = active_thread()->tls_begin;
    thread.tls_end = active_thread()->tls_end;
    thread.thread_pointer = active_thread()->thread_pointer;
    copy_bytes(thread.fpu_state, active_thread()->fpu_state, sizeof(thread.fpu_state));
    auto* child_frame = reinterpret_cast<interrupt_frame*>(thread.kernel_stack_top - sizeof(interrupt_frame));
    *child_frame = *frame;
    child_frame->result = 0;
    thread.kernel_rsp = reinterpret_cast<u64>(child_frame);
    thread.state = thread_state::ready;
    *completion = completion_record{};
    completion->used = true;
    completion->parent = active_process()->pid;
    completion->status.pid = child->pid;
    child->completion_slot = slot_index(completions, completion) + 1;
    if (process_trace_enabled) {
        format::text("[process] event=fork_prepared pid="); format::decimal(child->pid);
        format::text(" parent="); format::decimal(child->parent);
        format::text(" depth="); format::decimal(child->fork_depth);
        format::text(" pages="); format::decimal(child->user_pages); format::text("\r\n");
    }
    const i64 pid=static_cast<i64>(child->pid);
    if (tx.cow) { tx.prepared_pid=pid; return pid; }
    if (!end_local_vm_update(child->vm_update)) halt();
    tx.child=nullptr;tx.owner=nullptr;return pid;
}
vm_step fork_copy_step(void* opaque,vm_phase phase,u32 budget,i64& result) {
    auto& tx=*static_cast<fork_copy_transaction*>(opaque);
    if (!tx.owner || !tx.child) halt();
    auto* child=tx.child;
    // One leaf can also allocate or release up to three page-table pages.
    const u32 work = budget >= 4 ? budget / 4 : 1;
    if (phase==vm_phase::preparing) {
        if(child->state!=task_state::building) { result=process_error_state;return vm_step::failed; }
#if XOS_VM1_PROBE
        if (tx.owner->user_pages > 256 && tx.copy_cursor == 0x40000000ull)
            format::text("[vm3-fork] preparing\r\n");
        if(tx.fail_after>=0) memory_self_test_fail_after(tx.fail_after);
#endif
        const auto copied=tx.cow
            ? arch::cow1_stage_batch(tx.owner->cr3,child->cr3,process_max_pages,
                                     &child->user_pages,&tx.copy_cursor,work,&tx.fail_retain)
            : copy_user_pages_batch(tx.owner->cr3,child->cr3,process_max_pages,
                                    &child->user_pages,&tx.copy_cursor,work);
        if (child->user_pages > tx.owner->user_pages) halt();
        child->budget_reserved_pages = tx.owner->user_pages - child->user_pages;
#if XOS_VM1_PROBE
        if(tx.fail_after>=0) { tx.fail_after=memory_self_test_remaining();memory_self_test_fail_after(-1); }
#endif
        if(copied!=memory_result::none) { result=process_error_resources;return vm_step::failed; }
        if(tx.copy_cursor!=(u64{1}<<47))return vm_step::again;
        if(child->user_pages!=tx.owner->user_pages) { result=process_error_resources;return vm_step::failed; }
        result=finish_fork_copy(tx);
        if (result<=0) return vm_step::failed;
        if (tx.cow) return vm_step::prepared;
        return vm_step::finished;
    }
    if (phase==vm_phase::publishing && tx.cow) {
#if XOS_COW1_PROBE
        if (tx.owner->user_pages > 256 && tx.publish_cursor == 0x40000000ull)
            format::text("[cow1-probe] publishing\r\n");
#endif
        if (arch::cow1_publish_batch(tx.owner->cr3,child->cr3,&tx.publish_cursor,work)!=memory_result::none)
            halt();
        if (tx.publish_cursor!=(u64{1}<<47)) return vm_step::again;
        result=tx.prepared_pid;
        if (!end_local_vm_update(child->vm_update)) halt();
        tx.child=nullptr; tx.owner=nullptr;
        return vm_step::finished;
    }
    if(phase==vm_phase::rolling_back) {
#if XOS_VM1_PROBE
        if (tx.owner->user_pages > 256 && tx.release_cursor == 0x40000000ull)
            format::text("[vm3-fork] rolling_back\r\n");
#endif
        if(release_user_pages_batch(child->cr3,&tx.release_cursor,&tx.released,work)!=memory_result::none) halt();
        if(tx.release_cursor!=(u64{1}<<47))return vm_step::again;
        if(tx.released!=child->user_pages)halt();
        child->user_pages=0;child->budget_reserved_pages=0;
        if (!end_local_vm_update(child->vm_update)) halt();
        tx.child=nullptr;tx.owner=nullptr;destroy_task(child);
        result=0;return vm_step::finished;
    }
    halt();
}
bool fork_admission_open(const process_record& process) {
    return !process.closing && process.exit_cleanup_deadline_ns == 0;
}

i64 prepare_fork(interrupt_frame* frame) {
    if (active_process() == nullptr || active_process()->supervisor || active_process()->block_access) return process_error_denied;
    if (active_process()->threads_enabled || active_thread() != &main_thread(active_process()) || !active_thread()->main)
        return thread_error_unsupported;
    for (const auto& peer : threads) {
        if (peer.process == active_process() && &peer != active_thread() &&
            peer.state != thread_state::free && peer.state != thread_state::dead) return thread_error_unsupported;
    }
    if (active_process()->spawn_depth == 0 && !active_process()->can_create) return process_error_denied;
    if (!fork_admission_open(*active_process()) || active_thread()->leaving)
        return process_error_state;
    if (device_store.mapped(active_process()->pid)) return process_error_busy;
    // The broker can still own source pages after its last binding retires.
    const auto& areas = process_areas(active_process());
    for (u32 i = 0; i < areas.size(); ++i)
        if (vma::domain_page(areas.at(i).type)) return process_error_busy;
    for (const auto& mapping : ipc_v1_grant_mappings) {
        if (mapping.used && mapping.holder_pid == active_process()->pid) return process_error_busy;
    }
    if (active_process()->fork_depth >= process_fork_depth_max || !files_service_live()) return process_error_resources;
    u32 free_endpoints=0;bool has_completion = free_completion() != nullptr;
    for(const auto& endpoint:endpoints) if(!endpoint.used) ++free_endpoints;
    if(!has_completion || free_endpoints<2 || next_endpoint_handle>0xfffffffeull) return process_error_resources;
    if (!budget_admit(*active_process(), {1, active_process()->user_pages, 1, 0, 0, 0})) return process_error_resources;
    process_record* child=prepare_task(active_process()->name);
    if(!child)return process_error_resources;
    child->parent=active_process()->pid;child->spawn_depth=active_process()->spawn_depth;child->can_create=active_process()->can_create;
    child->budget_mask=active_process()->budget_mask;
    child->budget_reserved_pages=active_process()->user_pages;
    child->cancel_parent=active_process()->pid;
    child->fork_source=active_process()->pid;child->fork_depth=active_process()->fork_depth+1;child->fork_pending=true;
    child->heap_break=active_process()->heap_break;child->entry=active_process()->entry;
    child->initial_stack=active_process()->initial_stack;child->startup=active_process()->startup;
    auto& tx=fork_copies[slot_index(tasks, active_process())];
    tx.owner=active_process();tx.child=child;tx.frame=frame;
    tx.copy_cursor=0x40000000ull;tx.release_cursor=0x40000000ull;tx.released=0;tx.fail_after=-1;
    tx.cow=XOS_COW_FORK; tx.publish_cursor=0x40000000ull; tx.prepared_pid=0; tx.fail_retain=-1;
#if XOS_COW1_PROBE
    child->cow1_probe_enabled=active_process()->cow1_probe_enabled;
    tx.cow=active_process()->cow1_probe_enabled; tx.publish_cursor=0x40000000ull; tx.prepared_pid=0;
    tx.fail_retain=active_process()->cow1_probe_inject_retain ? static_cast<i64>(active_process()->cow1_probe_retain_after) : -1;
    active_process()->cow1_probe_inject_retain=false;
#endif
#if XOS_VM1_PROBE
    tx.fail_after=vm2_failures[slot_index(tasks, active_process())].fork;
    vm2_failures[slot_index(tasks, active_process())].fork=-1;
#endif
    fpu_save(active_thread()->fpu_state);
    if (begin_local_vm_update(child->cr3, child->vm_update) != memory_result::none) {
        tx.owner=nullptr;tx.child=nullptr;destroy_task(child);return process_error_resources;
    }
    if(!begin_vm_continuation(*active_process(),*active_thread(),&tx,fork_copy_step)) {
        if (!end_local_vm_update(child->vm_update)) halt();
        tx.owner=nullptr;tx.child=nullptr;destroy_task(child);return process_error_resources;
    }
    return fork_async_result;
}

#if XOS_PC_RUNTIME
#include "display_tasks.inc"
#endif

u32 ipc_v1_endpoint_handle_index_position(u64 value) {
    return static_cast<u32>(value) & (ipc_v1_endpoint_handle_index_capacity - 1);
}

bool ipc_v1_endpoint_handle_index_insert(u64 value, u32 slot) {
    u32 position = ipc_v1_endpoint_handle_index_position(value);
    u32 tombstone = ipc_v1_endpoint_handle_index_capacity;
    for (u32 probe = 0; probe < ipc_v1_endpoint_handle_index_capacity; ++probe) {
        auto& entry = ipc_v1_endpoint_handle_index[position];
        if (entry.state == 1 && entry.value == value) { return false; }
        if (entry.state == 2 && tombstone == ipc_v1_endpoint_handle_index_capacity) { tombstone = position; }
        if (entry.state == 0) {
            const u32 target = tombstone == ipc_v1_endpoint_handle_index_capacity ? position : tombstone;
            ipc_v1_endpoint_handle_index[target] = {value, slot, 1};
            return true;
        }
        position = (position + 1) & (ipc_v1_endpoint_handle_index_capacity - 1);
    }
    if (tombstone != ipc_v1_endpoint_handle_index_capacity) {
        ipc_v1_endpoint_handle_index[tombstone] = {value, slot, 1};
        return true;
    }
    return false;
}

void ipc_v1_endpoint_handle_index_remove(u64 value) {
    if (!value) { return; }
    u32 position = ipc_v1_endpoint_handle_index_position(value);
    for (u32 probe = 0; probe < ipc_v1_endpoint_handle_index_capacity; ++probe) {
        auto& entry = ipc_v1_endpoint_handle_index[position];
        if (entry.state == 0) { return; }
        if (entry.state == 1 && entry.value == value) {
            entry.value = 0; entry.slot = 0; entry.state = 2; return;
        }
        position = (position + 1) & (ipc_v1_endpoint_handle_index_capacity - 1);
    }
}

void ipc_v1_clear_endpoint_handle(u32 slot) {
    if (slot >= ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process) { return; }
    auto& handle = ipc_v1_handles[slot];
    if (handle.used) { ipc_v1_endpoint_handle_index_remove(handle.value); }
    handle = ipc_v1_handle_record{};
}

ipc_v1_handle_record* ipc_v1_handle_for(u64 value, u64 holder) {
    if (!value) { return nullptr; }
    u32 position = ipc_v1_endpoint_handle_index_position(value);
    for (u32 probe = 0; probe < ipc_v1_endpoint_handle_index_capacity; ++probe) {
        const auto& entry = ipc_v1_endpoint_handle_index[position];
        if (entry.state == 0) { return nullptr; }
        if (entry.state == 1 && entry.value == value) {
            if (entry.slot >= ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process) { return nullptr; }
            auto& handle = ipc_v1_handles[entry.slot];
            return handle.used && handle.value == value && handle.holder_pid == holder ? &handle : nullptr;
        }
        position = (position + 1) & (ipc_v1_endpoint_handle_index_capacity - 1);
    }
    return nullptr;
}

u32 ipc_v1_handle_count(u64 pid) {
    u32 count = 0;
    for (const auto& handle : ipc_v1_handles) { if (handle.used && handle.holder_pid == pid) { ++count; } }
    for (const auto& handle : ipc_v1_notification_handles) {
        if (handle.used && handle.holder_pid == pid) { ++count; }
    }
    for (const auto& handle : ipc_v1_wait_set_handles) {
        if (handle.used && handle.holder_pid == pid) { ++count; }
    }
    for (const auto& handle : ipc_v1_grant_handles) {
        if (handle.used && handle.holder_pid == pid) { ++count; }
    }
    return count;
}

u32 ipc_v1_handle_limit(u64 pid) {
    const auto* holder = task_by_pid(pid);
    return holder ? holder->ipc_v1_handle_capacity : 0;
}

u32 ipc_v1_object_right_mask(u32 kind) {
    switch (static_cast<ipc_v1_object_kind>(kind)) {
    case ipc_v1_object_kind::endpoint: return ipc_v1_right_all;
    case ipc_v1_object_kind::notification: return ipc_v1_notification_right_all;
    case ipc_v1_object_kind::wait_set: return ipc_v1_wait_set_right_all;
    case ipc_v1_object_kind::grant: return ipc_v1_grant_right_all;
    }
    return 0;
}

bool ipc_v1_delegation_allowed(u64 target_pid, ipc_v1_object_kind kind,
                               u64 source_handle, u32 rights, u64 badge) {
    if (!active_process()) return false;
    if (target_pid == active_process()->pid) return true;
    const auto* target = task_by_pid(target_pid);
    if (!target) return false;
    const auto& permission = target->ipc_v1_permission;
    return permission.id && !permission.received_handle && permission.source_pid == active_process()->pid &&
        permission.source_generation == active_process()->image_generation &&
        permission.target_generation == target->image_generation &&
        permission.object_kind == static_cast<u32>(kind) && permission.rights == rights &&
        permission.badge == badge && (!permission.source_handle || permission.source_handle == source_handle);
}

void ipc_v1_consume_delegation(u64 target_pid, u64 received_handle) {
    if (active_process() && target_pid != active_process()->pid) {
        if (auto* target = task_by_pid(target_pid)) target->ipc_v1_permission.received_handle = received_handle;
    }
}

void ipc_v1_revoke_permissions(u64 pid) {
    for (auto& task : tasks) {
        // Accepted references can outlive the sender. Retain their receipt so
        // the receiver can recover a handle even if the protocol reply is lost.
        if (task.pid == pid || (task.ipc_v1_permission.source_pid == pid &&
                               !task.ipc_v1_permission.received_handle)) task.ipc_v1_permission = {};
    }
}

ipc_v1_notification_handle_record* ipc_v1_notification_handle_for(u64 value, u64 holder) {
    for (auto& handle : ipc_v1_notification_handles) {
        if (handle.used && handle.value == value && handle.holder_pid == holder) { return &handle; }
    }
    return nullptr;
}

ipc_v1_wait_set_handle_record* ipc_v1_wait_set_handle_for(u64 value, u64 holder) {
    for (auto& handle : ipc_v1_wait_set_handles) {
        if (handle.used && handle.value == value && handle.holder_pid == holder) { return &handle; }
    }
    return nullptr;
}

ipc_v1_grant_handle_record* ipc_v1_grant_handle_for(u64 value, u64 holder) {
    for (auto& handle : ipc_v1_grant_handles) {
        if (handle.used && handle.value == value && handle.holder_pid == holder) { return &handle; }
    }
    return nullptr;
}

u32 ipc_v1_allocate_grant_handle(u32 object_slot, u64 holder, u32 rights, u64 delegated_value = 0) {
    if ((!delegated_value && !ipc_v1_next_handle) ||
        (delegated_value && ipc_v1_grant_handle_for(delegated_value, holder)) ||
        ipc_v1_handle_count(holder) >= ipc_v1_handle_limit(holder)) {
        return ipc_v1_max_grants_system * ipc_v1_max_handles_per_process;
    }
    for (u32 i = 0; i < ipc_v1_max_grants_system * ipc_v1_max_handles_per_process; ++i) {
        if (!ipc_v1_grant_handles[i].used) {
            const u64 value = delegated_value ? delegated_value : ipc_v1_next_handle++;
            ipc_v1_grant_handles[i] = {true, object_slot, rights, value, holder};
            return i;
        }
    }
    return ipc_v1_max_grants_system * ipc_v1_max_handles_per_process;
}

bool ipc_v1_grant_overlap(u64 pid, u64 begin, u64 end) {
    for (const auto& mapping : ipc_v1_grant_mappings) {
        if (mapping.used && mapping.holder_pid == pid) {
            const u64 mapping_end = mapping.address +
                u64{mapping.reserved_pages ? mapping.reserved_pages : mapping.page_count} * page_size;
            if (mapping.address < end && begin < mapping_end) { return true; }
        }
    }
    return false;
}

i64 ipc_v1_grant_preflight(u32 slot, u64 holder) {
    bool continuing = false;
    for (const auto& mapping : ipc_v1_grant_mappings) {
        if (!mapping.used || mapping.grant_slot != slot || (holder && mapping.holder_pid != holder)) continue;
        auto* owner = task_by_pid(mapping.holder_pid);
        if (owner && pinned_range(owner, mapping.address,
                mapping.address + u64{mapping.reserved_pages ? mapping.reserved_pages : mapping.page_count} * page_size)) {
            return static_cast<i64>(ipc_v1_error::busy);
        }
        continuing = continuing || (owner && owner->continuation.active());
    }
    for (auto& owner : tasks) {
        if (holder && owner.pid != holder) continue;
        ipc_v1_close_regions = vm1_probe_regions[slot_index(tasks, &owner)];
        for (const auto& mapping : ipc_v1_grant_mappings) {
            const u64 length = u64{mapping.reserved_pages ? mapping.reserved_pages : mapping.page_count} * page_size;
            if (mapping.used && mapping.grant_slot == slot && mapping.holder_pid == owner.pid &&
                (!ipc_v1_close_regions.areas().contains(mapping.address, length,
                                                      vma::kind::shared, mapping.map_id) ||
                 ipc_v1_close_regions.areas().erase(mapping.address, length,
                                                   vma::kind::shared, mapping.map_id) != 0)) {
                return static_cast<i64>(ipc_v1_error::resources);
            }
        }
    }
    return continuing ? static_cast<i64>(ipc_v1_error::state) : 0;
}

i64 ipc_v1_grant_close_status(u32 slot) { return ipc_v1_grant_preflight(slot, 0); }
i64 ipc_v1_grant_release_status(u32 slot, u64 holder) { return ipc_v1_grant_preflight(slot, holder); }

i64 ipc_v1_remove_grant_mappings(u32 grant_slot, u64 holder, u32 only_mapping) {
    // Keep every page/table reference until the entire selected set has ACKed.
    // A failed remote flush restores earlier leaves without allocating tables
    // or replaying a user write. Metadata/handles/charges remain unchanged.
    u32 detached[ipc_v1_max_grant_mappings_system]{};
    bool complete = true;
    for (u32 index = 0; complete && index < ipc_v1_max_grant_mappings_system; ++index) {
        const auto& mapping = ipc_v1_grant_mappings[index];
        if (!mapping.used || (holder && mapping.holder_pid != holder) ||
            (grant_slot < ipc_v1_max_grants_system && mapping.grant_slot != grant_slot) ||
            (only_mapping < ipc_v1_max_grant_mappings_system && index != only_mapping)) continue;
        auto* owner = task_by_pid(mapping.holder_pid);
        if (!owner || !owner->cr3 || mapping.grant_slot >= ipc_v1_max_grants_system ||
            !ipc_v1_grants[mapping.grant_slot].used ||
            mapping.page_count > ipc_v1_grants[mapping.grant_slot].page_count) halt();
        for (u32 page = 0; page < mapping.page_count; ++page) {
            u64 physical = 0;
            const u64 address = mapping.address + u64{page} * page_size;
            if (vm_detach_page_in(owner->cr3, address, &physical) != memory_result::none) {
                complete = false; break;
            }
            if (physical != ipc_v1_grants[mapping.grant_slot].pages[page]) halt();
            ++detached[index];
        }
    }
    if (!complete) {
        for (u32 index = 0; index < ipc_v1_max_grant_mappings_system; ++index) {
            const auto& mapping = ipc_v1_grant_mappings[index];
            if (!detached[index]) continue;
            const auto* owner = task_by_pid(mapping.holder_pid);
            for (u32 page = 0; page < detached[index]; ++page) {
                if (vm_install_page_in(owner->cr3, mapping.address + u64{page} * page_size,
                        ipc_v1_grants[mapping.grant_slot].pages[page],
                        mapping.access == static_cast<u32>(ipc_v1_grant_access::read)
                            ? vm_page_protection::read : vm_page_protection::read_write) != memory_result::none) halt();
            }
        }
        return static_cast<i64>(ipc_v1_error::resources);
    }
    for (u32 index = 0; index < ipc_v1_max_grant_mappings_system; ++index) {
        const auto mapping = ipc_v1_grant_mappings[index];
        if (!mapping.used || (holder && mapping.holder_pid != holder) ||
            (grant_slot < ipc_v1_max_grants_system && mapping.grant_slot != grant_slot) ||
            (only_mapping < ipc_v1_max_grant_mappings_system && index != only_mapping)) continue;
        auto* owner = task_by_pid(mapping.holder_pid);
        auto& regions = vm1_probe_regions[task_index(owner)];
        const u64 length = u64{mapping.reserved_pages ? mapping.reserved_pages : mapping.page_count} * page_size;
        for (u32 page = 0; page < mapping.page_count; ++page) {
            if (!owner->user_pages || release_user_page(ipc_v1_grants[mapping.grant_slot].pages[page]) != memory_result::none) halt();
            --owner->user_pages;
            vm_prune_empty_page_tables_in(owner->cr3, mapping.address + u64{page} * page_size);
        }
        if (regions.areas().contains(mapping.address, length, vma::kind::shared, mapping.map_id) &&
            regions.areas().can_erase(mapping.address, length, vma::kind::shared, mapping.map_id))
            (void)regions.areas().erase(mapping.address, length, vma::kind::shared, mapping.map_id);
        ipc_v1_grant_mappings[index] = {};
    }
    return 0;
}

i64 ipc_v1_remove_grant_mapping(u32 mapping_slot) {
    if (mapping_slot >= ipc_v1_max_grant_mappings_system || !ipc_v1_grant_mappings[mapping_slot].used) return 0;
    return ipc_v1_remove_grant_mappings(ipc_v1_max_grants_system, 0, mapping_slot);
}

i64 ipc_v1_destroy_grant(u32 slot) {
    if (slot >= ipc_v1_max_grants_system || !ipc_v1_grants[slot].used) return 0;
    const i64 result = ipc_v1_remove_grant_mappings(slot, 0, ipc_v1_max_grant_mappings_system);
    if (result) return result;
    for (auto& handle : ipc_v1_grant_handles) {
        if (handle.used && handle.object_slot == slot) { handle = ipc_v1_grant_handle_record{}; }
    }
    for (u32 i = 0; i < ipc_v1_grants[slot].page_count; ++i) {
        if (release_user_page(ipc_v1_grants[slot].pages[i]) != memory_result::none) { halt(); }
    }
    ipc_v1_grants[slot] = ipc_v1_grant_record{};
    return 0;
}

i64 ipc_v1_release_grant(u64 value, u64 holder) {
    auto* handle = ipc_v1_grant_handle_for(value, holder);
    if (!handle) return static_cast<i64>(ipc_v1_error::invalid_handle);
    const u32 slot = handle->object_slot;
    const auto status = ipc_v1_grant_release_status(slot, holder);
    if (status) return status;
    const auto removed = ipc_v1_remove_grant_mappings(slot, holder, ipc_v1_max_grant_mappings_system);
    if (removed) return removed;
    *handle = ipc_v1_grant_handle_record{};
    for (const auto& reference : ipc_v1_grant_handles)
        if (reference.used && reference.object_slot == slot) return 0;
    return ipc_v1_destroy_grant(slot);
}

void ipc_v1_retry_grant_cleanup() {
    // A failed map publication has no user-visible map_id to retry. Retain its
    // original owner/VMA/charges and retry at most one record per scheduler pass.
    static u32 cursor = 0;
    const u32 index = cursor++ % ipc_v1_max_grant_mappings_system;
    const auto& mapping = ipc_v1_grant_mappings[index];
    if (!mapping.used || !mapping.cleanup_pending) return;
    auto* owner = task_by_pid(mapping.holder_pid);
    const u64 length = u64{mapping.reserved_pages ? mapping.reserved_pages : mapping.page_count} * page_size;
    if (!owner || owner->continuation.active() || pinned_range(owner, mapping.address, mapping.address + length)) return;
    (void)ipc_v1_remove_grant_mapping(index);
}

u32 ipc_v1_allocate_wait_set_handle(u32 object_slot, u64 holder, u32 rights, u64 badge) {
    if (!ipc_v1_next_handle || ipc_v1_handle_count(holder) >= ipc_v1_handle_limit(holder)) {
        return ipc_v1_max_wait_sets_system * ipc_v1_max_handles_per_process;
    }
    for (u32 i = 0; i < ipc_v1_max_wait_sets_system * ipc_v1_max_handles_per_process; ++i) {
        if (!ipc_v1_wait_set_handles[i].used) {
            auto& handle = ipc_v1_wait_set_handles[i];
            handle = {true, object_slot, rights, ipc_v1_next_handle++, holder, badge};
            return i;
        }
    }
    return ipc_v1_max_wait_sets_system * ipc_v1_max_handles_per_process;
}

struct ipc_v1_ready_event {
    ipc_v1_wait_event event;
    u32 notification_slot;
};

u32 ipc_v1_collect_wait_set(u32 object_slot, ipc_v1_ready_event* output) {
    if (object_slot >= ipc_v1_max_wait_sets_system || !ipc_v1_wait_sets[object_slot].used) { return 0; }
    u32 count = 0;
    const auto& wait_set = ipc_v1_wait_sets[object_slot];
    for (const auto& source : wait_set.sources) {
        if (!source.used) { continue; }
        ipc_v1_wait_event event{};
        if (source.closed) {
            event.kind = static_cast<u32>(ipc_v1_wait_event_kind::closed);
        } else if (source.source_kind == static_cast<u32>(ipc_v1_wait_source::endpoint)) {
            if (source.object_slot >= ipc_v1_max_endpoints_system || !ipc_v1_endpoints[source.object_slot].used) {
                event.kind = static_cast<u32>(ipc_v1_wait_event_kind::closed);
            } else {
                bool queued = false;
                for (const auto& call : ipc_v1_calls) {
                    queued = queued || (call.state == ipc_v1_call_state::queued &&
                                        call.endpoint_slot == source.object_slot);
                }
                if (!queued) { continue; }
                event.kind = static_cast<u32>(ipc_v1_wait_event_kind::endpoint_ready);
            }
        } else if (source.source_kind == static_cast<u32>(ipc_v1_wait_source::notification)) {
            if (source.object_slot >= ipc_v1_max_notifications_system ||
                !ipc_v1_notifications[source.object_slot].used) {
                event.kind = static_cast<u32>(ipc_v1_wait_event_kind::closed);
            } else {
                const u64 bits = ipc_v1_notifications[source.object_slot].pending_bits;
                if (bits == 0) { continue; }
                event.kind = static_cast<u32>(ipc_v1_wait_event_kind::notification);
                event.value = bits;
            }
        } else { continue; }
        event.source_id = source.source_id;
        output[count].event = event;
        output[count].notification_slot = event.kind == static_cast<u32>(ipc_v1_wait_event_kind::notification)
            ? source.object_slot : ipc_v1_max_notifications_system;
        ++count;
    }
    for (u32 i = 1; i < count; ++i) {
        auto value = output[i];
        u32 j = i;
        while (j != 0 && output[j - 1].event.source_id > value.event.source_id) {
            output[j] = output[j - 1]; --j;
        }
        output[j] = value;
    }
    return count;
}

u32 ipc_v1_consume_wait_set(u32 object_slot, ipc_v1_wait_event* output, u32 capacity) {
    ipc_v1_ready_event ready[ipc_v1_max_wait_set_sources]{};
    const u32 count = ipc_v1_collect_wait_set(object_slot, ready);
    if (count > capacity) { return count; }
    for (u32 i = 0; i < count; ++i) {
        output[i] = ready[i].event;
        if (ready[i].notification_slot < ipc_v1_max_notifications_system) {
            ipc_v1_notifications[ready[i].notification_slot].pending_bits = 0;
        }
    }
    return count;
}

void ipc_v1_notify_wait_sets() {
    bool visited[system_thread_capacity]{};
    for (u32 n = 0; n < system_thread_capacity; ++n) {
        u32 selected = system_thread_capacity;
        for (u32 i = 0; i < system_thread_capacity; ++i) {
            if (!threads.get(i)) continue;
            const auto& thread = threads[i];
            if (visited[i] || thread.state != thread_state::blocked ||
                thread.wait_kind != thread_wait_kind::ipc_v1_wait_set) { continue; }
            if (selected == system_thread_capacity || thread.wait_order < threads[selected].wait_order) { selected = i; }
        }
        if (selected == system_thread_capacity) { return; }
        visited[selected] = true;
        auto& thread = threads[selected];
        ipc_v1_ready_event ready[ipc_v1_max_wait_set_sources]{};
        const u32 count = ipc_v1_collect_wait_set(thread.ipc_v1_call_slot, ready);
        if (count == 0) { continue; }
        if (count > thread.ipc_v1_payload_capacity) {
            thread.ipc_v1_event_count = count;
            ready_with(thread, static_cast<i64>(ipc_v1_error::buffer_too_small));
        } else {
            thread.ipc_v1_event_count = ipc_v1_consume_wait_set(thread.ipc_v1_call_slot,
                thread.ipc_v1_events, thread.ipc_v1_payload_capacity);
            ready_with(thread, 0);
        }
    }
}

u32 ipc_v1_allocate_notification_handle(u32 object_slot, u64 holder, u32 rights, u64 badge) {
    if (!ipc_v1_next_handle || ipc_v1_handle_count(holder) >= ipc_v1_handle_limit(holder)) {
        return ipc_v1_max_notifications_system * ipc_v1_max_handles_per_process;
    }
    for (u32 i = 0; i < ipc_v1_max_notifications_system * ipc_v1_max_handles_per_process; ++i) {
        if (!ipc_v1_notification_handles[i].used) {
            auto& handle = ipc_v1_notification_handles[i];
            handle = {true, object_slot, rights, ipc_v1_next_handle++, holder, badge};
            return i;
        }
    }
    return ipc_v1_max_notifications_system * ipc_v1_max_handles_per_process;
}

void ipc_v1_wake_notification_waiter(u32 object_slot) {
    if (object_slot >= ipc_v1_max_notifications_system) { return; }
    auto& object = ipc_v1_notifications[object_slot];
    if (!object.used || object.pending_bits == 0) { return; }
    thread_record* waiter = nullptr;
    for (auto& thread : threads) {
        if (thread.state != thread_state::blocked ||
            thread.wait_kind != thread_wait_kind::ipc_v1_notification) { continue; }
        auto* handle = ipc_v1_notification_handle_for(thread.wait_target, thread.process->pid);
        if (handle == nullptr || handle->object_slot != object_slot) { continue; }
        if (waiter == nullptr || thread.wait_order < waiter->wait_order) { waiter = &thread; }
    }
    if (waiter != nullptr) {
        waiter->ipc_v1_label = object.pending_bits;
        object.pending_bits = 0;
        ready_with(*waiter, 0);
    }
}

u32 ipc_v1_token_count(u64 pid) {
    u32 count = 0;
    for (const auto& call : ipc_v1_calls) {
        if (call.state == ipc_v1_call_state::delivered && call.reply_token != 0 && call.receiver_pid == pid) { ++count; }
    }
    return count;
}

bool ipc_v1_pin(thread_record& thread, u32 slot, u64 address, u64 length) {
    if (length == 0) { return true; }
    if (slot >= 3 || !thread.ipc_v1_pins[slot].set(address, length)) { return false; }
    return true;
}

void ipc_v1_unpin(thread_record& thread) {
    for (auto& pin : thread.ipc_v1_pins) { pin.clear(); }
}

bool ipc_v1_header_valid(const ipc_v1_header& header, u32 expected) {
    return header.version == ipc_v1_version && header.size == expected && header.reserved == 0;
}

i64 ipc_v1_query_grant_references(u64 address) {
    ipc_v1_grant_reference_snapshot request{};
    if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false))
        return static_cast<i64>(ipc_v1_error::address);
    copy_from_user(&request, address, sizeof(request));
    if (request.header.version != ipc_v1_version) return static_cast<i64>(ipc_v1_error::unsupported);
    if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.holders || request.mappings || request.reserved)
        return static_cast<i64>(ipc_v1_error::invalid_argument);
    if (!active_process() || active_process()->closing) return static_cast<i64>(ipc_v1_error::state);
    const auto* handle = ipc_v1_grant_handle_for(request.handle, active_process()->pid);
    if (!handle || handle->object_slot >= ipc_v1_max_grants_system || !ipc_v1_grants[handle->object_slot].used)
        return static_cast<i64>(ipc_v1_error::invalid_handle);

    ipc_v1_grant_reference_snapshot output{};
    output.header = request.header; output.handle = request.handle;
    for (const auto& holder : ipc_v1_grant_handles)
        if (holder.used && holder.object_slot == handle->object_slot) ++output.holders;
    for (const auto& mapping : ipc_v1_grant_mappings)
        if (mapping.used && mapping.grant_slot == handle->object_slot) ++output.mappings;
    // The existing syscall gate serializes this complete snapshot with grant
    // delegation, local release, global close and process cleanup. No pin or
    // foreign VM state is changed or required just to observe these counts.
    if (!user_range_ok(address, sizeof(output), true)) return static_cast<i64>(ipc_v1_error::address);
    copy_to_user(address, &output, sizeof(output));
    return 0;
}

bool ipc_v1_ranges_overlap(u64 first, u64 first_length, u64 second, u64 second_length) {
    return first_length != 0 && second_length != 0 && first < second + second_length &&
           second < first + first_length;
}

u32 ipc_v1_free_handle_slot() {
    for (u32 i = 0; i < ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process; ++i) {
        if (!ipc_v1_handles[i].used) { return i; }
    }
    return ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process;
}

u32 ipc_v1_free_call_slot() {
    for (u32 i = 0; i < ipc_v1_max_pending_calls; ++i) {
        if (ipc_v1_calls[i].state == ipc_v1_call_state::free) { return i; }
    }
    return ipc_v1_max_pending_calls;
}

bool ipc_v1_call_room(u32 count) {
    u32 claimed = ipc_v1_pager_reservations;
    for (const auto& call : ipc_v1_calls) {
        if (call.state != ipc_v1_call_state::free && !call.pager_binding) ++claimed;
    }
    return count <= ipc_v1_max_pending_calls && claimed <= ipc_v1_max_pending_calls - count;
}

bool ipc_v1_has_ordinary_call_room() {
    return ipc_v1_call_room(1);
}

u32 ipc_v1_allocate_handle(u32 endpoint_slot, u64 holder, u32 rights, u64 badge) {
    if (!ipc_v1_next_handle || ipc_v1_handle_count(holder) >= ipc_v1_handle_limit(holder)) {
        return ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process;
    }
    const u32 slot = ipc_v1_free_handle_slot();
    if (slot == ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process) { return slot; }
    auto& handle = ipc_v1_handles[slot];
    const u64 value = ipc_v1_next_handle;
    handle = {true, endpoint_slot, rights, value, holder, badge};
    if (!ipc_v1_endpoint_handle_index_insert(value, slot)) {
        handle = ipc_v1_handle_record{};
        return ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process;
    }
    ++ipc_v1_next_handle;
    return slot;
}

bool pager_endpoint_bound_to(const ipc_v1_endpoint_record& endpoint, const process_record& client) {
    return endpoint.used && !endpoint.closed && endpoint.page_fault && endpoint.binding &&
        endpoint.client_pid == client.pid && endpoint.client_generation == client.image_generation;
}

bool pager_client_has_binding(u64 pid, u64 generation) {
    for (const auto& endpoint : ipc_v1_endpoints) {
        if (endpoint.used && !endpoint.closed && endpoint.page_fault && endpoint.binding &&
            endpoint.client_pid == pid && endpoint.client_generation == generation) return true;
    }
    return false;
}

u32 pager_endpoint_slot(const process_record& client, u64 binding) {
    for (u32 slot = 0; slot < ipc_v1_max_endpoints_system; ++slot) {
        const auto& endpoint = ipc_v1_endpoints[slot];
        if (endpoint.binding == binding && pager_endpoint_bound_to(endpoint, client)) return slot;
    }
    return ipc_v1_max_endpoints_system;
}

thread_record* pager_fault_waiter(const ipc_v1_call_record& call, u32 slot) {
    auto* waiter = call.caller_thread_slot < system_thread_capacity ? threads.get(call.caller_thread_slot) : nullptr;
    if (!waiter || waiter->state != thread_state::blocked || waiter->wait_kind != thread_wait_kind::file_fault ||
        waiter->ipc_v1_call_slot != slot || waiter->tid != call.pager_caller_tid ||
        !waiter->process || waiter->process->pid != call.caller_pid ||
        waiter->process->image_generation != call.pager_caller_generation) return nullptr;
    const auto area = process_areas(waiter->process).find(waiter->wait_target);
    return area.type == vma::kind::pager && area.owner == call.pager_binding ? waiter : nullptr;
}

void ipc_v1_wake_call(u32 slot, i64 result) {
    if (slot >= ipc_v1_max_pending_calls) { return; }
    const auto& call = ipc_v1_calls[slot];
    if (call.pager_binding) {
        auto* waiter = pager_fault_waiter(call, slot);
        if (!waiter) return;
        waiter->ipc_v1_call_slot = ipc_v1_max_pending_calls;
        waiter->deadline_ns = 0;
        ready_with(*waiter, result);
        return;
    }
    if (call.caller_thread_slot >= system_thread_capacity || !threads.get(call.caller_thread_slot)) { return; }
    auto& waiter = threads[call.caller_thread_slot];
    if (waiter.state != thread_state::blocked || waiter.wait_kind != thread_wait_kind::ipc_v1_call ||
        waiter.ipc_v1_call_slot != slot) { return; }
    waiter.ipc_v1_phase = call.state == ipc_v1_call_state::queued
        ? static_cast<u32>(ipc_v1_call_phase::not_delivered)
        : static_cast<u32>(ipc_v1_call_phase::delivered);
    if (call.state == ipc_v1_call_state::replied) {
        waiter.ipc_v1_phase = static_cast<u32>(ipc_v1_call_phase::replied);
        waiter.ipc_v1_length = call.reply_length;
        waiter.ipc_v1_label = call.reply_label;
        waiter.ipc_v1_payload_address = waiter.ipc_v1_reply_address;
        copy_ipc_payload(waiter.ipc_v1_payload, call.reply, call.reply_length);
    } else { waiter.ipc_v1_length = 0; }
    ready_with(waiter, result);
}

void ipc_v1_close_endpoint(u32 endpoint_slot, i64 result) {
    if (endpoint_slot >= ipc_v1_max_endpoints_system || !ipc_v1_endpoints[endpoint_slot].used) { return; }
    auto& endpoint = ipc_v1_endpoints[endpoint_slot];
    const bool bound_pager = endpoint.page_fault && endpoint.binding;
    const u64 client_pid = endpoint.client_pid;
    const u64 client_generation = endpoint.client_generation;
    endpoint.closed = true;
    // Losing the endpoint leaves the VMA and its resident page references intact.
    endpoint.binding = 0;
    endpoint.client_pid = 0;
    endpoint.client_generation = 0;
    // Publish removal before waking a fault waiter, whose teardown may also
    // close a different pager endpoint bound to this image.
    if (bound_pager && !pager_client_has_binding(client_pid, client_generation)) {
        for (auto& thread : threads)
            if (thread.process && thread.process->pid == client_pid &&
                thread.process->image_generation == client_generation) pager_release_thread(thread);
    }
    for (auto& wait_set : ipc_v1_wait_sets) {
        if (!wait_set.used) { continue; }
        for (auto& source : wait_set.sources) {
            if (source.used && source.source_kind == static_cast<u32>(ipc_v1_wait_source::endpoint) &&
                source.object_slot == endpoint_slot) { source.closed = true; }
        }
    }
    for (u32 i = 0; i < ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process; ++i) {
        if (ipc_v1_handles[i].used && ipc_v1_handles[i].endpoint_slot == endpoint_slot) {
            ipc_v1_clear_endpoint_handle(i);
        }
    }
    for (u32 i = 0; i < ipc_v1_max_pending_calls; ++i) {
        auto& call = ipc_v1_calls[i];
        if (call.state != ipc_v1_call_state::free && call.endpoint_slot == endpoint_slot) {
            ipc_v1_wake_call(i, result);
            call = ipc_v1_call_record{};
        }
    }
    for (auto& thread : threads) {
        if (thread.state == thread_state::blocked && thread.wait_kind == thread_wait_kind::ipc_v1_receive) {
            if (thread.ipc_v1_call_slot != endpoint_slot) { continue; }
            thread.ipc_v1_length = 0; thread.ipc_v1_token = 0;
            ready_with(thread, result);
        }
    }
    ipc_v1_endpoints[endpoint_slot] = ipc_v1_endpoint_record{};
    ipc_v1_notify_wait_sets();
}

void pager_close_client_endpoints(const process_record& owner) {
    // The client is leaving. Cancel its demand without scheduling its
    // exception, then close all endpoints bound to this image.
    for (u32 i = 0; i < ipc_v1_max_pending_calls; ++i) {
        auto& call = ipc_v1_calls[i];
        if (!call.pager_binding || call.caller_pid != owner.pid ||
            call.pager_caller_generation != owner.image_generation) continue;
        if (auto* waiter = pager_fault_waiter(call, i)) {
            waiter->wait_kind = thread_wait_kind::none;
            waiter->wait_target = 0;
            waiter->ipc_v1_call_slot = ipc_v1_max_pending_calls;
            waiter->deadline_ns = 0;
        }
        call = {};
    }
    for (u32 slot = 0; slot < ipc_v1_max_endpoints_system; ++slot) {
        if (pager_endpoint_bound_to(ipc_v1_endpoints[slot], owner))
            ipc_v1_close_endpoint(slot, static_cast<i64>(ipc_v1_error::closed));
    }
}

void ipc_v1_close_notification(u32 slot) {
    if (slot >= ipc_v1_max_notifications_system || !ipc_v1_notifications[slot].used) return;
    ipc_v1_notifications[slot] = {};
    for (auto& wait_set : ipc_v1_wait_sets) {
        if (!wait_set.used) continue;
        for (auto& source : wait_set.sources) {
            if (source.used && source.source_kind == static_cast<u32>(ipc_v1_wait_source::notification) &&
                source.object_slot == slot) source.closed = true;
        }
    }
    for (auto& candidate : ipc_v1_notification_handles)
        if (candidate.used && candidate.object_slot == slot) candidate = {};
    for (auto& thread : threads) {
        if (thread.state == thread_state::blocked && thread.wait_kind == thread_wait_kind::ipc_v1_notification &&
            thread.ipc_v1_call_slot == slot) {
            thread.ipc_v1_label = 0;
            ready_with(thread, static_cast<i64>(ipc_v1_error::closed));
        }
    }
    ipc_v1_notify_wait_sets();
}

void ipc_v1_close_wait_set(u32 slot) {
    if (slot >= ipc_v1_max_wait_sets_system || !ipc_v1_wait_sets[slot].used) return;
    ipc_v1_wait_sets[slot] = {};
    for (auto& candidate : ipc_v1_wait_set_handles)
        if (candidate.used && candidate.object_slot == slot) candidate = {};
    for (auto& thread : threads) {
        if (thread.state == thread_state::blocked && thread.wait_kind == thread_wait_kind::ipc_v1_wait_set &&
            thread.ipc_v1_call_slot == slot) {
            thread.ipc_v1_event_count = 0;
            ready_with(thread, static_cast<i64>(ipc_v1_error::closed));
        }
    }
}

void ipc_v1_wake_released_handle(u64 value, thread_wait_kind kind) {
    for (auto& thread : threads) {
        if (thread.process == active_process() && thread.state == thread_state::blocked &&
            thread.wait_kind == kind && thread.wait_target == value) {
            thread.ipc_v1_length = 0; thread.ipc_v1_label = 0; thread.ipc_v1_token = 0;
            thread.ipc_v1_event_count = 0;
            ready_with(thread, static_cast<i64>(ipc_v1_error::closed));
        }
    }
}

i64 ipc_v1_release_handle(u64 value, ipc_v1_object_kind kind) {
    if (!active_process()) return static_cast<i64>(ipc_v1_error::state);
    if (kind == ipc_v1_object_kind::endpoint) {
        auto* handle = ipc_v1_handle_for(value, active_process()->pid);
        if (!handle) return static_cast<i64>(ipc_v1_error::invalid_handle);
        const u32 slot = handle->endpoint_slot;
        const bool had_receive = (handle->rights & static_cast<u32>(ipc_v1_right::receive)) != 0;
        ipc_v1_clear_endpoint_handle(static_cast<u32>(handle - ipc_v1_handles));
        ipc_v1_wake_released_handle(value, thread_wait_kind::ipc_v1_receive);
        bool remains = false, receiver_remains = false;
        for (const auto& other : ipc_v1_handles) {
            if (!other.used || other.endpoint_slot != slot) continue;
            remains = true;
            receiver_remains = receiver_remains || (other.rights & static_cast<u32>(ipc_v1_right::receive));
        }
        // Preserve the existing last-receiver lifecycle rule. An ordinary
        // call-only holder dropping its reference never revokes another holder.
        if (!remains || (had_receive && !receiver_remains))
            ipc_v1_close_endpoint(slot, static_cast<i64>(ipc_v1_error::closed));
        return 0;
    }
    if (kind == ipc_v1_object_kind::notification) {
        auto* handle = ipc_v1_notification_handle_for(value, active_process()->pid);
        if (!handle) return static_cast<i64>(ipc_v1_error::invalid_handle);
        const u32 slot = handle->object_slot;
        *handle = {};
        ipc_v1_wake_released_handle(value, thread_wait_kind::ipc_v1_notification);
        for (const auto& other : ipc_v1_notification_handles)
            if (other.used && other.object_slot == slot) return 0;
        ipc_v1_close_notification(slot);
        return 0;
    }
    if (kind == ipc_v1_object_kind::wait_set) {
        auto* handle = ipc_v1_wait_set_handle_for(value, active_process()->pid);
        if (!handle) return static_cast<i64>(ipc_v1_error::invalid_handle);
        const u32 slot = handle->object_slot;
        *handle = {};
        ipc_v1_wake_released_handle(value, thread_wait_kind::ipc_v1_wait_set);
        for (const auto& other : ipc_v1_wait_set_handles)
            if (other.used && other.object_slot == slot) return 0;
        ipc_v1_close_wait_set(slot);
        return 0;
    }
    // Grant mappings/pins require the separate action24 preflight contract.
    return static_cast<i64>(ipc_v1_error::invalid_argument);
}

bool ipc_v1_revoke_grants(u64 pid) {
    // Exec/exit removes this holder's complete mapping set before dropping any
    // handle. A failed ACK rolls the whole set back, including across grants.
    if (ipc_v1_remove_grant_mappings(ipc_v1_max_grants_system, pid,
                                     ipc_v1_max_grant_mappings_system)) return false;
    bool had_grant[ipc_v1_max_grants_system]{};
    for (auto& handle : ipc_v1_grant_handles) {
        if (handle.used && handle.holder_pid == pid) {
            if (handle.object_slot < ipc_v1_max_grants_system) had_grant[handle.object_slot] = true;
            handle = {};
        }
    }
    for (u32 slot = 0; slot < ipc_v1_max_grants_system; ++slot) {
        if (!had_grant[slot] || !ipc_v1_grants[slot].used) continue;
        bool remains = false;
        for (const auto& handle : ipc_v1_grant_handles)
            remains = remains || (handle.used && handle.object_slot == slot);
        if (!remains && ipc_v1_destroy_grant(slot)) return false;
    }
    return true;
}

bool ipc_v1_revoke_process(u64 pid) {
    if (auto* owner = task_by_pid(pid)) pager_close_client_endpoints(*owner);
    expire_waiters();
    ipc_v1_revoke_permissions(pid);
    const bool reclaimed = ipc_v1_revoke_grants(pid);
    bool had_notification[ipc_v1_max_notifications_system]{};
    bool had_wait_set[ipc_v1_max_wait_sets_system]{};
    for (auto& handle : ipc_v1_notification_handles) {
        if (handle.used && handle.holder_pid == pid) {
            if (handle.object_slot < ipc_v1_max_notifications_system) {
                had_notification[handle.object_slot] = true;
            }
            handle = ipc_v1_notification_handle_record{};
        }
    }
    for (auto& handle : ipc_v1_wait_set_handles) {
        if (handle.used && handle.holder_pid == pid) {
            if (handle.object_slot < ipc_v1_max_wait_sets_system) { had_wait_set[handle.object_slot] = true; }
            handle = ipc_v1_wait_set_handle_record{};
        }
    }
    for (u32 slot = 0; slot < ipc_v1_max_wait_sets_system; ++slot) {
        if (!had_wait_set[slot] || !ipc_v1_wait_sets[slot].used) { continue; }
        bool remains = false;
        for (const auto& handle : ipc_v1_wait_set_handles) {
            remains = remains || (handle.used && handle.object_slot == slot);
        }
        if (!remains) {
            ipc_v1_wait_sets[slot] = ipc_v1_wait_set_record{};
            for (auto& thread : threads) {
                if (thread.state == thread_state::blocked &&
                    thread.wait_kind == thread_wait_kind::ipc_v1_wait_set && thread.ipc_v1_call_slot == slot) {
                    ready_with(thread, static_cast<i64>(ipc_v1_error::closed));
                }
            }
        }
    }
    for (u32 slot = 0; slot < ipc_v1_max_notifications_system; ++slot) {
        if (!had_notification[slot] || !ipc_v1_notifications[slot].used) { continue; }
        bool remains = false;
        for (const auto& handle : ipc_v1_notification_handles) {
            remains = remains || (handle.used && handle.object_slot == slot);
        }
        if (!remains) {
            ipc_v1_notifications[slot] = ipc_v1_notification_record{};
            for (auto& wait_set : ipc_v1_wait_sets) {
                for (auto& source : wait_set.sources) {
                    if (source.used && source.source_kind == static_cast<u32>(ipc_v1_wait_source::notification) &&
                        source.object_slot == slot) { source.closed = true; }
                }
            }
            for (auto& thread : threads) {
                if (thread.state == thread_state::blocked &&
                    thread.wait_kind == thread_wait_kind::ipc_v1_notification &&
                    thread.ipc_v1_call_slot == slot) {
                    thread.ipc_v1_label = 0;
                    ready_with(thread, static_cast<i64>(ipc_v1_error::closed));
                }
            }
            ipc_v1_notify_wait_sets();
        }
    }
    bool had_handle[ipc_v1_max_endpoints_system]{};
    bool had_receiver[ipc_v1_max_endpoints_system]{};
    for (const auto& handle : ipc_v1_handles) {
        if (handle.used && handle.holder_pid == pid && handle.endpoint_slot < ipc_v1_max_endpoints_system) {
            had_handle[handle.endpoint_slot] = true;
            if ((handle.rights & static_cast<u32>(ipc_v1_right::receive)) != 0) {
                had_receiver[handle.endpoint_slot] = true;
            }
        }
    }
    for (u32 i = 0; i < ipc_v1_max_pending_calls; ++i) {
        auto& call = ipc_v1_calls[i];
        if (call.state == ipc_v1_call_state::free) { continue; }
        if (call.caller_pid == pid) { call = ipc_v1_call_record{}; continue; }
        if (call.receiver_pid == pid && call.state == ipc_v1_call_state::delivered) {
            ipc_v1_wake_call(i, static_cast<i64>(ipc_v1_error::closed));
            call = ipc_v1_call_record{};
        }
    }
    for (u32 i = 0; i < ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process; ++i) {
        if (ipc_v1_handles[i].used && ipc_v1_handles[i].holder_pid == pid) {
            ipc_v1_clear_endpoint_handle(i);
        }
    }
    for (u32 slot = 0; slot < ipc_v1_max_endpoints_system; ++slot) {
        if (!had_handle[slot] || !ipc_v1_endpoints[slot].used) { continue; }
        bool receiver_remains = false;
        bool handle_remains = false;
        for (const auto& handle : ipc_v1_handles) {
            handle_remains = handle_remains || (handle.used && handle.endpoint_slot == slot);
            receiver_remains = receiver_remains || (handle.used && handle.endpoint_slot == slot &&
                (handle.rights & static_cast<u32>(ipc_v1_right::receive)) != 0);
        }
        if (!handle_remains || (had_receiver[slot] && !receiver_remains)) {
            ipc_v1_close_endpoint(slot, static_cast<i64>(ipc_v1_error::closed));
        }
    }
    for (auto& thread : threads) {
        if (thread.process == nullptr || thread.process->pid != pid) { continue; }
        ipc_v1_unpin(thread);
    }
    return reclaimed;
}

inline constexpr u32 ipc_v1_fastpath_max_bytes = 64;

thread_record* ipc_v1_receiver_for_call(u32 call_slot) {
    if (call_slot >= ipc_v1_max_pending_calls) { return nullptr; }
    const auto& call = ipc_v1_calls[call_slot];
    if (call.state != ipc_v1_call_state::delivered) { return nullptr; }
    for (auto& thread : threads) {
        if (thread.process != nullptr && thread.process->pid == call.receiver_pid &&
            thread.state == thread_state::ready && thread.wait_kind == thread_wait_kind::ipc_v1_receive &&
            thread.ipc_v1_call_slot == call_slot) { return &thread; }
    }
    return nullptr;
}

bool ipc_v1_deliver_to_waiter(u32 call_slot) {
    auto& call = ipc_v1_calls[call_slot];
    thread_record* waiter = nullptr;
    for (auto& thread : threads) {
        if (thread.state != thread_state::blocked || thread.wait_kind != thread_wait_kind::ipc_v1_receive) { continue; }
        auto* handle = ipc_v1_handle_for(thread.wait_target, thread.process->pid);
        if (handle == nullptr || handle->endpoint_slot != call.endpoint_slot) { continue; }
        if (waiter == nullptr || thread.wait_order < waiter->wait_order) { waiter = &thread; }
    }
    if (waiter == nullptr) { return false; }
    if (ipc_v1_token_count(waiter->process->pid) >= ipc_v1_max_reply_tokens_per_process ||
        !ipc_v1_next_reply_token) {
        waiter->ipc_v1_length = 0; waiter->ipc_v1_label = waiter->ipc_v1_badge = waiter->ipc_v1_token = 0;
        ready_with(*waiter, static_cast<i64>(ipc_v1_error::resources));
        return true;
    }
    if (call.payload_length > waiter->ipc_v1_payload_capacity) {
        waiter->ipc_v1_length = call.payload_length;
        waiter->ipc_v1_label = waiter->ipc_v1_badge = waiter->ipc_v1_token = 0;
        ready_with(*waiter, static_cast<i64>(ipc_v1_error::buffer_too_small));
        return true;
    }
    auto* receiver = ipc_v1_handle_for(waiter->wait_target, waiter->process->pid);
    if (receiver == nullptr) { return false; }
    call.state = ipc_v1_call_state::delivered;
    call.receiver_pid = waiter->process->pid;
    call.reply_token = ipc_v1_next_reply_token++;
    waiter->ipc_v1_length = call.payload_length;
    waiter->ipc_v1_label = call.label; waiter->ipc_v1_badge = call.badge;
    waiter->ipc_v1_token = call.reply_token; waiter->ipc_v1_call_slot = call_slot;
    copy_ipc_payload(waiter->ipc_v1_payload, call.payload, call.payload_length);
    ready_with(*waiter, 0);
    ipc_v1_notify_wait_sets();
    return true;
}

void ipc_v1_try_deliver_queued(u32 endpoint_slot) {
    for (;;) {
        u32 selected = ipc_v1_max_pending_calls;
        for (u32 i = 0; i < ipc_v1_max_pending_calls; ++i) {
            const auto& call = ipc_v1_calls[i];
            if (call.state == ipc_v1_call_state::queued && call.endpoint_slot == endpoint_slot &&
                (selected == ipc_v1_max_pending_calls || call.order < ipc_v1_calls[selected].order)) {
                selected = i;
            }
        }
        if (selected == ipc_v1_max_pending_calls || !ipc_v1_deliver_to_waiter(selected)) { return; }
    }
}

i64 ipc_v1_reply_token(u64 token, u64 label, const u8* payload, u32 length) {
    u32 call_slot = ipc_v1_max_pending_calls;
    for (u32 i = 0; i < ipc_v1_max_pending_calls; ++i) {
        if (ipc_v1_calls[i].state == ipc_v1_call_state::delivered && ipc_v1_calls[i].reply_token == token) {
            call_slot = i; break;
        }
    }
    if (call_slot == ipc_v1_max_pending_calls) { return static_cast<i64>(ipc_v1_error::stale_token); }
    auto& call = ipc_v1_calls[call_slot];
    if (call.pager_binding) return static_cast<i64>(ipc_v1_error::denied);
    if (call.receiver_pid != active_process()->pid) { return static_cast<i64>(ipc_v1_error::denied); }
    if (thread_deadline_reached(clock::monotonic_ns(), call.deadline_ns)) {
        ipc_v1_wake_call(call_slot, static_cast<i64>(ipc_v1_error::timeout));
        call = ipc_v1_call_record{};
        return static_cast<i64>(ipc_v1_error::stale_token);
    }
    if (length > call.reply_capacity) { return static_cast<i64>(ipc_v1_error::buffer_too_small); }
    call.reply_label = label; call.reply_length = length;
    if (length != 0) { copy_ipc_payload(call.reply, payload, length); }
    call.state = ipc_v1_call_state::replied;
    ipc_v1_wake_call(call_slot, 0);
    call = ipc_v1_call_record{};
    return 0;
}

bool page_fault_offer_allowed(const ipc_v1_endpoint_record& endpoint, const process_record* target, u32 rights) {
    if (!endpoint.page_fault) return true;
    if (!pager_process_live(target) || target == active_process() || owns_pager_endpoint(*target) || endpoint.binding ||
        rights != static_cast<u32>(ipc_v1_right::call)) return false;
    const u32 slot = static_cast<u32>(&endpoint - ipc_v1_endpoints);
    for (const auto& handle : ipc_v1_handles) {
        if (handle.used && handle.endpoint_slot == slot && handle.holder_pid != endpoint.owner_pid) return false;
    }
    return true;
}

bool can_create_pager_endpoint(const process_record& owner) {
    if (!pager_provider_live(&owner) || has_pager_mapping(owner)) return false;
    for (const auto& child : tasks) {
        if (child.state == task_state::building && child.fork_pending && child.fork_source == owner.pid) return false;
    }
    return true;
}

i64 map_pager(const vm_pager_request& request) {
    if (request.version != vm_abi_version || request.size != sizeof(request) || request.flags ||
        !request.length || request.length % page_size || request.length > anonymous_vm::max_reservation ||
        !request.endpoint_handle || !request.backing_cookie || request.reserved ||
        !request.fault_timeout_ns || request.fault_timeout_ns > 30000000000ull) return vm_error_invalid;
    if (request.address &&
        (request.address < vm_arena_begin || request.address >= vm_arena_end ||
         request.address % page_size || request.length > vm_arena_end - request.address)) return vm_error_invalid;
    if (active_process()->closing || active_process()->continuation.active()) return vm_error_closing;
    if (!pager_process_live(active_process()) || owns_pager_endpoint(*active_process())) return vm_error_denied;
    auto* handle = ipc_v1_handle_for(request.endpoint_handle, active_process()->pid);
    if (!handle || handle->rights != static_cast<u32>(ipc_v1_right::call)) return vm_error_denied;
    auto& endpoint = ipc_v1_endpoints[handle->endpoint_slot];
    auto* provider = task_by_pid(endpoint.owner_pid);
    if (!endpoint.used || !endpoint.page_fault || endpoint.closed || provider == active_process() || !pager_provider_live(provider) ||
        provider->image_generation != endpoint.pager_generation) return vm_error_denied;
    if (endpoint.binding) return vm_error_busy;
    if (!next_pager_binding) return vm_error_resources;
    const bool new_pager_client = !pager_client_has_binding(active_process()->pid, active_process()->image_generation);
    const u32 consumer_threads = pager_thread_count(*active_process());
    if (new_pager_client && (!consumer_threads || consumer_threads > ipc_v1_max_queue_per_endpoint ||
                            !ipc_v1_call_room(consumer_threads))) return vm_error_resources;

    auto& areas = process_areas(active_process());
    const u64 begin = request.address ? request.address
        : areas.find_gap(vm_arena_begin, vm_arena_end, request.length, page_size);
    if (!begin) return vm_error_resources;
    const u64 end = begin + request.length;
    const bool private_mapping = request.operation == static_cast<u32>(vm_operation::map_pager_private);
    const u8 protection = private_mapping ? vma::pager_private_protection : 0;
    const auto reserved = areas.insert({begin, end, next_pager_binding, vma::kind::pager, protection, false});
    if (reserved) return reserved;

    endpoint.binding = next_pager_binding++;
    endpoint.client_pid = active_process()->pid;
    endpoint.client_generation = active_process()->image_generation;
    endpoint.pager_cookie = request.backing_cookie;
    endpoint.pager_timeout_ns = request.fault_timeout_ns;
    endpoint.pager_badge = handle->badge;
    endpoint.pager_accepts_grant = private_mapping ||
        request.operation == static_cast<u32>(vm_operation::map_pager_shared);
    if (new_pager_client)
        for (auto& thread : threads) if (pager_thread_live(thread, *active_process())) pager_reserve_thread(thread);
    ipc_v1_clear_endpoint_handle(static_cast<u32>(handle - ipc_v1_handles));
    return static_cast<i64>(begin);
}

vm_step unmap_pager_step(void* opaque, vm_phase phase, u32 budget, i64& result) {
    auto& owner = *static_cast<process_record*>(opaque);
    if (phase == vm_phase::preparing) return vm_step::prepared;
    if (phase == vm_phase::rolling_back) { result = 0; return vm_step::finished; }
    if (phase != vm_phase::publishing) halt();

    auto& tx = owner.vm_release;
    auto& areas = process_areas(&owner);
    const auto area = areas.find(tx.begin);
    if (area.type != vma::kind::pager || area.owner != tx.pager_owner ||
        area.begin != tx.begin || area.end != tx.end) halt();
    if (tx.cursor == tx.begin) {
        const u32 slot = pager_endpoint_slot(owner, tx.pager_owner);
        if (slot < ipc_v1_max_endpoints_system)
            ipc_v1_close_endpoint(slot, static_cast<i64>(ipc_v1_error::closed));
    }

    u32 remaining = area.pager_resident;
    while (budget-- && remaining) {
        const u64 address = tx.cursor;
        bool found = false;
        if (tx.cursor == tx.end || vm_scan_page_in(owner.cr3, &tx.cursor, tx.end, &found) != memory_result::none)
            halt();
        if (!found) continue;
        u64 physical = 0;
        if (vm_remove_page_in(owner.cr3, address, &physical) != memory_result::none ||
            release_user_page(physical) != memory_result::none || !owner.user_pages) halt();
        --remaining;
        --owner.user_pages;
    }
    if (remaining) {
        if (!areas.set_pager_resident(tx.begin, tx.pager_owner, remaining)) halt();
        return vm_step::again;
    }
    if (areas.erase(tx.begin, tx.end - tx.begin, vma::kind::pager, tx.pager_owner)) halt();
    result = 0;
    return vm_step::finished;
}

bool queue_pager_fault(u64 fault_address, bool write) {
    const u64 page = fault_address & ~(page_size - 1);
    const auto area = process_areas(active_process()).find(page);
    if (area.type != vma::kind::pager || (write && area.protection != vma::pager_private_protection) ||
        !vm_empty_user_leaf_in(active_process()->cr3, page, false)) return false;
    const u32 endpoint_slot = pager_endpoint_slot(*active_process(), area.owner);
    if (endpoint_slot >= ipc_v1_max_endpoints_system) return false;
    const auto& endpoint = ipc_v1_endpoints[endpoint_slot];
    const auto* provider = task_by_pid(endpoint.owner_pid);
    if (!pager_provider_live(provider) || !active_thread()->pager_call_reserved ||
        provider->image_generation != endpoint.pager_generation) return false;
    const u32 slot = ipc_v1_free_call_slot();
    const u64 now = clock::monotonic_ns();
    if (slot == ipc_v1_max_pending_calls || !ipc_v1_next_wait_order || !ipc_v1_next_reply_token ||
        endpoint.pager_timeout_ns >= ipc_v1_deadline_infinite - now) return false;

    const ipc_v1_page_fault_message message{ipc_v1_version, sizeof(ipc_v1_page_fault_message),
        endpoint.pager_cookie, (page - area.begin) / page_size, now + endpoint.pager_timeout_ns};
    auto& call = ipc_v1_calls[slot];
    call = {};
    call.state = ipc_v1_call_state::queued;
    call.endpoint_slot = endpoint_slot;
    call.caller_thread_slot = slot_index(threads, active_thread());
    call.caller_pid = active_process()->pid;
    call.order = ipc_v1_next_wait_order++;
    call.deadline_ns = message.deadline_ns;
    call.label = ipc_v1_page_fault_label;
    call.badge = endpoint.pager_badge;
    call.payload_length = sizeof(message);
    call.pager_binding = area.owner;
    call.pager_caller_generation = active_process()->image_generation;
    call.pager_caller_tid = active_thread()->tid;
    copy_ipc_payload(call.payload, &message, sizeof(message));

    active_thread()->ipc_v1_call_slot = slot;
    active_thread()->wait_kind = thread_wait_kind::file_fault;
    active_thread()->wait_target = fault_address;
    active_thread()->deadline_ns = message.deadline_ns;
    arm_thread_wait(*active_thread());
    ipc_v1_try_deliver_queued(endpoint_slot);
    if (call.state == ipc_v1_call_state::queued) ipc_v1_notify_wait_sets();
    return true;
}

bool pager_source_page(u64 address, u64& physical) {
    const auto area = process_areas(active_process()).find(address);
    if (!area.end || area.end - address < page_size ||
        area.type == vma::kind::guard || area.type == vma::kind::shared ||
        area.type == vma::kind::device || area.type == vma::kind::dma ||
        area.type == vma::kind::pager || vma::domain_page(area.type)) return false;
    page_permissions permissions{};
    return query_page_in(active_process()->cr3, address, &physical, &permissions) == memory_result::none &&
        permissions.user && user_page_references(physical);
}

i64 pager_grant_source(u64 value, u32 page_index, u64& physical) {
    const auto* handle = ipc_v1_grant_handle_for(value, active_process()->pid);
    if (!handle || handle->object_slot >= ipc_v1_max_grants_system)
        return static_cast<i64>(ipc_v1_error::invalid_handle);
    const auto& grant = ipc_v1_grants[handle->object_slot];
    if (!grant.used) return static_cast<i64>(ipc_v1_error::invalid_handle);
    if (!grant.immutable || grant.owner_pid != active_process()->pid ||
        grant.owner_generation != active_process()->image_generation ||
        !(handle->rights & static_cast<u32>(ipc_v1_grant_right::read_mapping)))
        return static_cast<i64>(ipc_v1_error::denied);
    if (page_index >= grant.page_count)
        return static_cast<i64>(ipc_v1_error::invalid_argument);
    physical = grant.pages[page_index];
    return 0;
}

i64 pager_pressure(const process_record& owner, const char* cause, u32 free_pages, u64 domain = 0) {
    if (process_trace_enabled) {
        format::text("[pager-pressure] pid="); format::decimal(owner.pid);
        format::text(" generation="); format::decimal(owner.image_generation);
        format::text(" provider="); format::decimal(active_process()->pid);
        format::text(" provider_generation="); format::decimal(active_process()->image_generation);
        format::text(" cause="); format::text(cause);
        format::text(" free_pages="); format::decimal(free_pages);
        format::text(" domain="); format::decimal(domain);
        format::text("\r\n");
    }
    return static_cast<i64>(ipc_v1_error::resources);
}

enum class pager_reply_kind { copy, fail, grant };
i64 pager_complete_fault(u64 token, pager_reply_kind kind, u64 source, u32 grant_page = 0) {
    u32 slot = 0;
    while (slot < ipc_v1_max_pending_calls) {
        const auto& call = ipc_v1_calls[slot];
        if (call.state == ipc_v1_call_state::delivered && call.reply_token == token) break;
        ++slot;
    }
    constexpr i64 stale = static_cast<i64>(ipc_v1_error::stale_token);
    constexpr i64 denied = static_cast<i64>(ipc_v1_error::denied);
    if (slot == ipc_v1_max_pending_calls) return stale;
    auto& call = ipc_v1_calls[slot];
    if (!call.pager_binding || call.receiver_pid != active_process()->pid) return denied;
    if (call.endpoint_slot >= ipc_v1_max_endpoints_system) return stale;
    const auto& endpoint = ipc_v1_endpoints[call.endpoint_slot];
    if (active_process()->closing || !endpoint.used || endpoint.closed || endpoint.binding != call.pager_binding ||
        endpoint.owner_pid != active_process()->pid || endpoint.pager_generation != active_process()->image_generation) return stale;
    auto* waiter = pager_fault_waiter(call, slot);
    if (!waiter || !pager_process_live(waiter->process)) return stale;
    auto& owner = *waiter->process;
    const u64 page = waiter->wait_target & ~(page_size - 1);
    if (!pager_endpoint_bound_to(endpoint, owner) || owner.continuation.active() ||
        !vm_empty_user_leaf_in(owner.cr3, page, false)) return stale;

    if (thread_deadline_reached(clock::monotonic_ns(), call.deadline_ns)) {
        ipc_v1_wake_call(slot, static_cast<i64>(ipc_v1_error::timeout));
        call = {};
        return stale;
    }
    if (kind == pager_reply_kind::fail) {
        ipc_v1_wake_call(slot, static_cast<i64>(ipc_v1_error::state));
        call = {};
        return 0;
    }

    const bool shared = kind == pager_reply_kind::grant;
    u64 backing = 0;
    if (shared) {
        if (!endpoint.pager_accepts_grant) return denied;
        const i64 resolved = pager_grant_source(source, grant_page, backing);
        if (resolved != 0) return resolved;
    } else if (!pager_source_page(source, backing)) {
        return static_cast<i64>(ipc_v1_error::address);
    }
    auto& areas = process_areas(&owner);
    const auto area = areas.find(page);
    if (area.pager_resident >= (area.end - area.begin) / page_size) halt();
    if (owner.user_pages + owner.budget_reserved_pages >= process_max_pages)
        return pager_pressure(owner, "process_limit", memory_status().free_pages);
    u64 domain = 0;
    if (!budget_admit(owner, {0, 1, 0, 0, 0, 0}, &domain))
        return pager_pressure(owner, "tree_budget", memory_status().free_pages, domain);
    u64 physical = backing;
    if (shared) {
        if (retain_user_page(physical) != memory_result::none)
            return pager_pressure(owner, "grant_reference", memory_status().free_pages);
    } else {
        const auto allocated = allocate_user_page(&physical);
        if (allocated != memory_result::none) {
            const u32 free_pages = memory_status().free_pages;
            return pager_pressure(owner, allocated == memory_result::out_of_memory && !free_pages
                ? "physical_data" : "data_allocator", free_pages);
        }
        copy_bytes(physical_pointer(physical), physical_pointer(backing), page_size);
    }
    u32 table_free_pages = 0;
    const auto prepared = vm_prepare_page_in(owner.cr3, page, &table_free_pages);
    auto status = prepared;
    const bool expired = thread_deadline_reached(clock::monotonic_ns(), call.deadline_ns);
    if (status == memory_result::none && !expired) {
        const bool private_mapping = area.protection == vma::pager_private_protection;
        if (shared && private_mapping) {
            status = arch::cow1_install_shared_page(owner.cr3, page, physical);
        } else {
            status = vm_install_page_in(owner.cr3, page, physical, private_mapping
                ? vm_page_protection::read_write : vm_page_protection::read);
        }
    }
    if (status != memory_result::none || expired) {
        // vm_prepare_page_in can already have pruned temporary page tables.
        // Keep its allocation-site sample rather than the restored free count.
        const bool table_allocation = prepared == memory_result::out_of_memory;
        const u32 free_pages = table_allocation ? table_free_pages : memory_status().free_pages;
        const char* cause = table_allocation ? (free_pages ? "table_allocator" : "physical_table") : "table_state";
        if (release_user_page(physical) != memory_result::none) halt();
        vm_prune_empty_page_tables_in(owner.cr3, page);
        if (!expired) return pager_pressure(owner, cause, free_pages);
        ipc_v1_wake_call(slot, static_cast<i64>(ipc_v1_error::timeout));
        call = {};
        return stale;
    }
    ++owner.user_pages;
    if (!areas.set_pager_resident(page, call.pager_binding, area.pager_resident + 1)) halt();
    // A successful publication satisfies every waiter for this same leaf.
    // Copy identity before clearing any record, including the supplying token.
    const u64 binding = call.pager_binding;
    const u64 now = clock::monotonic_ns();
    for (u32 waiting_slot = 0; waiting_slot < ipc_v1_max_pending_calls; ++waiting_slot) {
        auto& pending = ipc_v1_calls[waiting_slot];
        if (pending.state == ipc_v1_call_state::free || pending.pager_binding != binding ||
            pending.caller_pid != owner.pid || pending.pager_caller_generation != owner.image_generation) continue;
        auto* peer = pager_fault_waiter(pending, waiting_slot);
        if (!peer || (peer->wait_target & ~(page_size - 1)) != page) continue;
        ipc_v1_wake_call(waiting_slot, thread_deadline_reached(now, pending.deadline_ns)
            ? static_cast<i64>(ipc_v1_error::timeout) : 0);
        pending = {};
    }
    return 0;
}

i64 pager_supply_page(const ipc_v1_pager_supply& request) {
    if (request.header.version != ipc_v1_version) return static_cast<i64>(ipc_v1_error::unsupported);
    if (!ipc_v1_header_valid(request.header, sizeof(request)) || !request.token || request.reserved0 ||
        request.reserved1 || request.disposition > 1 ||
        (request.disposition ? request.source != 0 : !request.source || request.source % page_size))
        return static_cast<i64>(ipc_v1_error::invalid_argument);
    const auto kind = request.disposition ? pager_reply_kind::fail : pager_reply_kind::copy;
    return pager_complete_fault(request.token, kind, request.source);
}

i64 pager_supply_grant_page(const ipc_v1_pager_supply_grant& request) {
    if (request.header.version != ipc_v1_version) return static_cast<i64>(ipc_v1_error::unsupported);
    if (!ipc_v1_header_valid(request.header, sizeof(request)) || !request.token ||
        !request.grant_handle || request.reserved0 || request.reserved1)
        return static_cast<i64>(ipc_v1_error::invalid_argument);
    return pager_complete_fault(request.token, pager_reply_kind::grant,
                                request.grant_handle, request.page_index);
}

void* ipc_v1_syscall(interrupt_frame* frame) {
    expire_waiters();
    const u64 action = frame->first, address = frame->second, flags = frame->third;
    i64 result = static_cast<i64>(ipc_v1_error::invalid_argument);
    const u64 allowed_flags = action == static_cast<u64>(ipc_v1_action::query_features)
        ? ipc_v1_query_flag_direct_switch_count | ipc_v1_query_flag_grant_release |
          ipc_v1_query_flag_delegation_consent : 0;
    if ((flags & ~allowed_flags) != 0) { frame->result = static_cast<u64>(result); return frame; }
    if (action == static_cast<u64>(ipc_v1_action::query_features)) {
        if (!user_range_ok(address, sizeof(ipc_v1_feature_query), false) ||
            !user_range_ok(address, sizeof(ipc_v1_feature_query), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        ipc_v1_feature_query query{};
        copy_from_user(&query, address, sizeof(query));
        const bool outputs_zero = query.known_features == 0 && query.supported_features == 0 &&
            query.max_message_bytes == 0 && query.max_handles_per_process == 0 &&
            query.max_endpoints_system == 0 && query.max_pending_calls == 0 &&
            query.max_queue_per_endpoint == 0 && query.max_reply_tokens_per_process == 0;
        if (query.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(query.header, sizeof(query)) || !outputs_zero ||
                 query.direct_switch_count != 0 || query.reserved != 0) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else {
            query.known_features = flags & ipc_v1_query_flag_delegation_consent ? ipc_v1_feature_known_mask :
                (flags & ipc_v1_query_flag_grant_release ? ipc_v1_feature_grant_release_mask : ipc_v1_feature_legacy_mask);
            query.supported_features = ipc_v1_feature_supported_mask & query.known_features;
            query.max_message_bytes = ipc_v1_max_message_bytes;
            query.max_handles_per_process = active_process() ? active_process()->ipc_v1_handle_capacity : ipc_v1_max_handles_per_process;
            query.max_endpoints_system = ipc_v1_max_endpoints_system;
            query.max_pending_calls = ipc_v1_max_pending_calls;
            query.max_queue_per_endpoint = ipc_v1_max_queue_per_endpoint;
            query.max_reply_tokens_per_process = ipc_v1_max_reply_tokens_per_process;
            query.direct_switch_count = (flags & ipc_v1_query_flag_direct_switch_count) != 0
                ? ipc_v1_direct_switch_count : 0;
            copy_to_user(address, &query, sizeof(query)); result = 0;
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::handle_profile)) {
        ipc_v1_handle_profile request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.reserved32 || request.reserved ||
                 (request.limit != ipc_v1_max_handles_per_process &&
                  request.limit != ipc_v1_extended_handles_per_process)) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (!active_process() || active_process()->closing) { result = static_cast<i64>(ipc_v1_error::state); }
        else if (request.limit < active_process()->ipc_v1_handle_capacity) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else {
            active_process()->ipc_v1_handle_capacity = request.limit;
            result = 0;
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::grant_reference_snapshot)) {
        result = ipc_v1_query_grant_references(address);
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::delegation_authorize)) {
        ipc_v1_delegation_authorize request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.reserved32 ||
                 request.handle_out || request.reserved[0] || request.reserved[1] ||
                 request.mode > static_cast<u32>(ipc_v1_delegation_mode::query)) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (!active_process() || active_process()->closing) { result = static_cast<i64>(ipc_v1_error::state); }
        else if (request.mode == static_cast<u32>(ipc_v1_delegation_mode::query)) {
            if (request.authorization_id || request.source_pid || request.source_handle || request.badge ||
                request.object_kind || request.rights) { result = static_cast<i64>(ipc_v1_error::invalid_argument); }
            else {
                const auto& permission = active_process()->ipc_v1_permission;
                request.authorization_id = permission.id; request.source_pid = permission.source_pid;
                request.source_handle = permission.source_handle; request.badge = permission.badge;
                request.object_kind = permission.object_kind; request.rights = permission.rights;
                request.handle_out = permission.received_handle;
                copy_to_user(address, &request, sizeof(request)); result = 0;
            }
        }
        else if (request.mode == static_cast<u32>(ipc_v1_delegation_mode::finish)) {
            if (!request.authorization_id || request.source_pid || request.source_handle || request.badge ||
                request.object_kind || request.rights) { result = static_cast<i64>(ipc_v1_error::invalid_argument); }
            else if (active_process()->ipc_v1_permission.id != request.authorization_id) {
                result = static_cast<i64>(ipc_v1_error::stale_token);
            } else {
                request.handle_out = active_process()->ipc_v1_permission.received_handle;
                copy_to_user(address, &request, sizeof(request));
                active_process()->ipc_v1_permission = {}; result = 0;
            }
        } else {
            const u32 rights_mask = ipc_v1_object_right_mask(request.object_kind);
            const auto* source = task_by_pid(request.source_pid);
            if (request.authorization_id || !rights_mask || !request.rights ||
                (request.rights & ~rights_mask) ||
                (request.object_kind == static_cast<u32>(ipc_v1_object_kind::grant) && request.badge) ||
                !source || source == active_process() || source->closing || source->state == task_state::dead ||
                source->state == task_state::building) { result = static_cast<i64>(ipc_v1_error::invalid_argument); }
            else if (active_process()->ipc_v1_permission.id) { result = static_cast<i64>(ipc_v1_error::busy); }
            else if (!ipc_v1_next_authorization) { result = static_cast<i64>(ipc_v1_error::resources); }
            else {
                commit_user_output();
                request.authorization_id = ipc_v1_next_authorization++;
                active_process()->ipc_v1_permission = {request.authorization_id, source->pid, source->image_generation,
                    active_process()->image_generation, request.source_handle, request.badge, request.object_kind, request.rights, 0};
                copy_to_user(address, &request, sizeof(request)); result = 0;
            }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::handle_release)) {
        ipc_v1_handle_release request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.reserved32 ||
                 request.reserved[0] || request.reserved[1]) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else { result = ipc_v1_release_handle(request.handle, static_cast<ipc_v1_object_kind>(request.object_kind)); }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::grant_create)) {
        ipc_v1_grant_create request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.flags ||
                 request.length_out || request.handle_out || request.reserved[0] || request.reserved[1] ||
                 !request.length || request.length > u64{ipc_v1_max_grant_pages} * page_size ||
                 !request.rights || (request.rights & ~ipc_v1_grant_right_all)) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (request.source && !user_range_ok(request.source, request.length, false)) {
            result = static_cast<i64>(ipc_v1_error::address);
        } else if (active_process() == nullptr || active_process()->closing || active_process()->continuation.active()) {
            result = static_cast<i64>(ipc_v1_error::state);
        } else if (!budget_admit(*active_process(), {0, (request.length + page_size - 1) / page_size, 0, 1, 0, 0})) {
            result = static_cast<i64>(ipc_v1_error::resources);
        } else if (!ipc_v1_next_handle || ipc_v1_handle_count(active_process()->pid) >= active_process()->ipc_v1_handle_capacity) {
            result = static_cast<i64>(ipc_v1_error::resources);
        } else {
            u32 grant_slot = ipc_v1_max_grants_system;
            for (u32 i = 0; i < ipc_v1_max_grants_system; ++i) {
                if (!ipc_v1_grants[i].used) { grant_slot = i; break; }
            }
            u32 handle_slot = ipc_v1_max_grants_system * ipc_v1_max_handles_per_process;
            for (u32 i = 0; i < ipc_v1_max_grants_system * ipc_v1_max_handles_per_process; ++i) {
                if (!ipc_v1_grant_handles[i].used) { handle_slot = i; break; }
            }
            if (grant_slot == ipc_v1_max_grants_system ||
                handle_slot == ipc_v1_max_grants_system * ipc_v1_max_handles_per_process) {
                result = static_cast<i64>(ipc_v1_error::resources);
            } else {
                const u32 page_count = static_cast<u32>((request.length + page_size - 1) / page_size);
                ipc_v1_grant_record grant{};
                grant.used = true; grant.page_count = page_count; grant.length = request.length;
                // A delegated handle can only reduce the creation rights.
                grant.immutable = !(request.rights & static_cast<u32>(ipc_v1_grant_right::write_mapping));
                grant.owner_pid = active_process()->pid;
                grant.owner_generation = active_process()->image_generation;
                grant.budget_mask = active_process()->budget_mask;
                bool allocated = true;
                u64 offset = 0;
                for (u32 i = 0; i < page_count; ++i) {
                    u64 physical = 0;
                    if (allocate_user_page(&physical) != memory_result::none) { allocated = false; break; }
                    grant.pages[i] = physical;
                    auto* bytes = static_cast<u8*>(physical_pointer(physical));
                    // allocate_user_page already cleared the entire page,
                    // including the final partial extent and source-less grants.
                    const u64 count = request.length - offset < page_size ? request.length - offset : page_size;
                    if (request.source && count) {
                        copy_from_user(bytes, request.source + offset, count);
                    }
                    offset += count;
                }
                if (!allocated) {
                    for (u32 i = 0; i < page_count; ++i) {
                        if (grant.pages[i]) { (void)release_user_page(grant.pages[i]); }
                    }
                    result = static_cast<i64>(ipc_v1_error::resources);
                } else {
                    ipc_v1_grants[grant_slot] = grant;
                    const u32 allocated_handle = ipc_v1_allocate_grant_handle(grant_slot, active_process()->pid, request.rights);
                    if (allocated_handle == ipc_v1_max_grants_system * ipc_v1_max_handles_per_process) {
                        ipc_v1_destroy_grant(grant_slot);
                        result = static_cast<i64>(ipc_v1_error::resources);
                    } else {
                        request.length_out = request.length;
                        request.handle_out = ipc_v1_grant_handles[allocated_handle].value;
                        copy_to_user(address, &request, sizeof(request)); result = 0;
                    }
                }
            }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::grant_delegate)) {
        ipc_v1_object_delegate request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* source = active_process() ? ipc_v1_grant_handle_for(request.handle, active_process()->pid) : nullptr;
        process_record* target = task_by_pid(request.target_pid);
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.flags || request.badge ||
                 request.handle_out || request.reserved[0] || request.reserved[1] || !request.target_pid ||
                 !request.rights || (request.rights & ~ipc_v1_grant_right_all)) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (!source) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if (!(source->rights & static_cast<u32>(ipc_v1_grant_right::delegate)) ||
                 (request.rights & ~source->rights)) { result = static_cast<i64>(ipc_v1_error::denied); }
        else if (!target || target->closing || target->state == task_state::dead || target->state == task_state::building) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (!ipc_v1_delegation_allowed(request.target_pid, ipc_v1_object_kind::grant,
                                              request.handle, request.rights, 0)) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else {
            commit_user_output();
            const u32 slot = ipc_v1_allocate_grant_handle(source->object_slot, request.target_pid, request.rights, source->value);
            if (slot == ipc_v1_max_grants_system * ipc_v1_max_handles_per_process) {
                result = static_cast<i64>(ipc_v1_error::resources);
            } else { request.handle_out = ipc_v1_grant_handles[slot].value;
                ipc_v1_consume_delegation(request.target_pid, request.handle_out);
                copy_to_user(address, &request, sizeof(request)); result = 0; }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::grant_map)) {
        ipc_v1_grant_map request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* handle = active_process() ? ipc_v1_grant_handle_for(request.handle, active_process()->pid) : nullptr;
        const bool address_valid = request.address && request.address % page_size == 0 &&
            request.address >= anonymous_vm::arena_begin && request.address < anonymous_vm::arena_end;
        const u64 rounded = handle && handle->object_slot < ipc_v1_max_grants_system &&
            ipc_v1_grants[handle->object_slot].used ?
            ((ipc_v1_grants[handle->object_slot].length + page_size - 1) & ~(page_size - 1)) : 0;
        const u32 charged_pages = active_process() ? active_process()->user_pages + active_process()->budget_reserved_pages : 0;
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.reserved32 ||
                 request.map_id_out || request.length_out || request.reserved[0] || request.reserved[1] ||
                 !address_valid ||
                 (request.access != static_cast<u32>(ipc_v1_grant_access::read) &&
                  request.access != static_cast<u32>(ipc_v1_grant_access::read_write))) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (!handle) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if (!rounded || rounded > anonymous_vm::arena_end - request.address) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (!(handle->rights & static_cast<u32>(ipc_v1_grant_right::read_mapping)) ||
                 (request.access == static_cast<u32>(ipc_v1_grant_access::read_write) &&
                  !(handle->rights & static_cast<u32>(ipc_v1_grant_right::write_mapping)))) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else if (active_process()->closing || active_process()->continuation.active()) { result = static_cast<i64>(ipc_v1_error::state); }
        else if (!ipc_v1_next_map_id || charged_pages > process_max_pages ||
                 rounded / page_size > process_max_pages - charged_pages ||
                 !budget_admit(*active_process(), {0, rounded / page_size, 0, 0, 0, 0})) {
            result = static_cast<i64>(ipc_v1_error::resources);
        } else {
            u32 map_slot = ipc_v1_max_grant_mappings_system;
            for (u32 i = 0; i < ipc_v1_max_grant_mappings_system; ++i) {
                if (!ipc_v1_grant_mappings[i].used) { map_slot = i; break; }
            }
            if (map_slot == ipc_v1_max_grant_mappings_system) { result = static_cast<i64>(ipc_v1_error::resources); }
            else {
                auto& grant = ipc_v1_grants[handle->object_slot];
                const u32 page_count = grant.page_count;
                const auto reserved = process_areas(active_process()).insert({request.address, request.address + rounded,
                    ipc_v1_next_map_id, vma::kind::shared, static_cast<u8>(request.access ==
                        static_cast<u32>(ipc_v1_grant_access::read) ? 1 : 3), true});
                if (reserved < 0) { result = reserved == anonymous_vm::collision
                    ? static_cast<i64>(ipc_v1_error::address) : static_cast<i64>(ipc_v1_error::resources); }
                else {
                    const u64 map_id = ipc_v1_next_map_id++;
                    auto& mapping = ipc_v1_grant_mappings[map_slot];
                    mapping = {true, handle->object_slot, 0, request.access, map_id,
                        active_process()->pid, request.address, page_count, true};
                    bool prepared = true;
                    u32 done = 0;
                    for (; done < page_count; ++done) {
                        const u64 page_address = request.address + u64{done} * page_size;
                        u64 physical = 0; vm_page_protection prior{};
                        if (vm_lookup_page_in(active_process()->cr3, page_address, &physical, &prior) != memory_result::not_mapped ||
                            vm_prepare_page_in(active_process()->cr3, page_address) != memory_result::none) {
                            vm_prune_empty_page_tables_in(active_process()->cr3, page_address);
                            prepared = false; break;
                        }
                        if (retain_user_page(grant.pages[done]) != memory_result::none) {
                            vm_prune_empty_page_tables_in(active_process()->cr3, page_address);
                            prepared = false; break;
                        }
                        if (vm_install_page_in(active_process()->cr3, page_address, grant.pages[done],
                                request.access == static_cast<u32>(ipc_v1_grant_access::read)
                                    ? vm_page_protection::read : vm_page_protection::read_write) != memory_result::none) {
                            if (release_user_page(grant.pages[done]) != memory_result::none) { halt(); }
                            vm_prune_empty_page_tables_in(active_process()->cr3, page_address);
                            prepared = false; break;
                        }
                        ++mapping.page_count;
                        ++active_process()->user_pages;
                    }
                    if (!prepared) {
                        // A failed rollback retains this unpublished record,
                        // its full VMA and every remaining page/charge. The
                        // scheduler, release or exit can reconcile it later.
                        (void)ipc_v1_remove_grant_mapping(map_slot);
                        result = static_cast<i64>(ipc_v1_error::resources);
                    } else {
                        mapping.cleanup_pending = false;
                        request.map_id_out = map_id; request.length_out = grant.length;
                        copy_to_user(address, &request, sizeof(request)); result = 0;
                    }
                }
            }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::grant_unmap)) {
        ipc_v1_grant_unmap request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* handle = active_process() ? ipc_v1_grant_handle_for(request.handle, active_process()->pid) : nullptr;
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || !request.map_id || request.reserved[0] || request.reserved[1]) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (!handle) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if (!(handle->rights & static_cast<u32>(ipc_v1_grant_right::read_mapping))) { result = static_cast<i64>(ipc_v1_error::denied); }
        else {
            u32 found = ipc_v1_max_grant_mappings_system;
            for (u32 i = 0; i < ipc_v1_max_grant_mappings_system; ++i) {
                const auto& mapping = ipc_v1_grant_mappings[i];
                if (mapping.used && mapping.map_id == request.map_id && mapping.holder_pid == active_process()->pid &&
                    mapping.grant_slot == handle->object_slot) { found = i; break; }
            }
            if (found == ipc_v1_max_grant_mappings_system) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
            else {
                const auto mapping = ipc_v1_grant_mappings[found];
                if (pinned_range(active_process(), mapping.address, mapping.address + u64{mapping.page_count} * page_size)) {
                    result = static_cast<i64>(ipc_v1_error::busy);
                } else if (!process_areas(active_process()).contains(mapping.address, u64{mapping.page_count} * page_size,
                                                           vma::kind::shared, mapping.map_id) ||
                           !process_areas(active_process()).can_erase(mapping.address, u64{mapping.page_count} * page_size,
                                                            vma::kind::shared, mapping.map_id)) {
                    // Recoverable capacity error before any state changes.
                    result = static_cast<i64>(ipc_v1_error::resources);
                } else if (active_process()->continuation.active()) {
                    // The grant leaf may share page tables with unpublished
                    // anonymous pages. Let the VM continuation finish first.
                    result = static_cast<i64>(ipc_v1_error::state);
                } else { result = ipc_v1_remove_grant_mapping(found); }
            }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::grant_close) ||
        action == static_cast<u64>(ipc_v1_action::grant_release)) {
        const bool local_release = action == static_cast<u64>(ipc_v1_action::grant_release);
        ipc_v1_object_close request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* handle = active_process() ? ipc_v1_grant_handle_for(request.handle, active_process()->pid) : nullptr;
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.reserved[0] || request.reserved[1]) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (!handle) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if (!local_release && !(handle->rights & static_cast<u32>(ipc_v1_grant_right::manage))) { result = static_cast<i64>(ipc_v1_error::denied); }
        else if (local_release) { result = ipc_v1_release_grant(request.handle, active_process()->pid); }
        else {
            const u32 slot = handle->object_slot;
            result = ipc_v1_grant_close_status(slot);
            if (result == 0) result = ipc_v1_destroy_grant(slot);
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::endpoint_create)) {
        ipc_v1_endpoint_create request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        const bool page_fault = (request.flags & ipc_v1_endpoint_flag_page_fault) != 0;
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) ||
                 (request.flags & ~ipc_v1_endpoint_flag_page_fault) ||
                 request.handle_out != 0 || request.reserved[0] != 0 || request.reserved[1] != 0 ||
                 request.rights == 0 || (request.rights & ~ipc_v1_right_all) != 0 ||
                 (page_fault && request.rights != ipc_v1_right_all)) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (active_process() == nullptr || active_process()->closing) { result = static_cast<i64>(ipc_v1_error::state); }
        else if (page_fault && !can_create_pager_endpoint(*active_process())) { result = static_cast<i64>(ipc_v1_error::denied); }
        else if (!budget_admit(*active_process(), {0, 0, 0, 1, 0, 0})) { result = static_cast<i64>(ipc_v1_error::resources); }
        else if (ipc_v1_handle_count(active_process()->pid) >= active_process()->ipc_v1_handle_capacity || !ipc_v1_next_handle) {
            result = static_cast<i64>(ipc_v1_error::resources);
        } else {
            u32 endpoint_slot = ipc_v1_max_endpoints_system;
            for (u32 i = 0; i < ipc_v1_max_endpoints_system; ++i) {
                if (!ipc_v1_endpoints[i].used) { endpoint_slot = i; break; }
            }
            if (endpoint_slot == ipc_v1_max_endpoints_system) { result = static_cast<i64>(ipc_v1_error::resources); }
            else {
                auto& endpoint = ipc_v1_endpoints[endpoint_slot];
                endpoint = {true, false, active_process()->pid, active_process()->budget_mask};
                endpoint.page_fault = page_fault;
                if (page_fault) endpoint.pager_generation = active_process()->image_generation;
                const u32 handle_slot = ipc_v1_allocate_handle(endpoint_slot, active_process()->pid, request.rights, 0);
                if (handle_slot == ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process) {
                    endpoint = {};
                    result = static_cast<i64>(ipc_v1_error::resources);
                } else {
                    request.handle_out = ipc_v1_handles[handle_slot].value;
                    copy_to_user(address, &request, sizeof(request)); result = 0;
                }
            }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::endpoint_delegate)) {
        ipc_v1_endpoint_delegate request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* source = ipc_v1_handle_for(request.handle, active_process()->pid);
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.flags != 0 ||
                 request.handle_out != 0 || request.reserved[0] != 0 || request.reserved[1] != 0 ||
                 request.target_pid == 0 || request.rights == 0 || (request.rights & ~ipc_v1_right_all) != 0) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (source == nullptr) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if ((source->rights & static_cast<u32>(ipc_v1_right::delegate)) == 0) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else if ((request.rights & ~source->rights) != 0) { result = static_cast<i64>(ipc_v1_error::denied); }
        else if (task_by_pid(request.target_pid) == nullptr || task_by_pid(request.target_pid)->closing ||
                 task_by_pid(request.target_pid)->state == task_state::dead ||
                 task_by_pid(request.target_pid)->state == task_state::building) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (!page_fault_offer_allowed(ipc_v1_endpoints[source->endpoint_slot],
                                             task_by_pid(request.target_pid), request.rights)) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else if (!ipc_v1_delegation_allowed(request.target_pid, ipc_v1_object_kind::endpoint,
                                              request.handle, request.rights, request.badge)) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else {
            commit_user_output();
            const u32 slot = ipc_v1_allocate_handle(source->endpoint_slot, request.target_pid,
                                                     request.rights, request.badge);
            if (slot == ipc_v1_max_endpoints_system * ipc_v1_max_handles_per_process) {
                result = static_cast<i64>(ipc_v1_error::resources);
            } else { request.handle_out = ipc_v1_handles[slot].value;
                ipc_v1_consume_delegation(request.target_pid, request.handle_out);
                copy_to_user(address, &request, sizeof(request)); result = 0; }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::endpoint_close)) {
        ipc_v1_endpoint_close request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* handle = ipc_v1_handle_for(request.handle, active_process()->pid);
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.reserved[0] != 0 || request.reserved[1] != 0) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (handle == nullptr) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if ((handle->rights & static_cast<u32>(ipc_v1_right::manage)) == 0) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else { ipc_v1_close_endpoint(handle->endpoint_slot, static_cast<i64>(ipc_v1_error::closed)); result = 0; }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::notification_create) ||
        action == static_cast<u64>(ipc_v1_action::wait_set_create)) {
        ipc_v1_object_create request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        const bool notification = action == static_cast<u64>(ipc_v1_action::notification_create);
        const u32 rights_mask = notification ? ipc_v1_notification_right_all : ipc_v1_wait_set_right_all;
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.flags != 0 ||
                 request.handle_out != 0 || request.reserved[0] != 0 || request.reserved[1] != 0 ||
                 request.rights == 0 || (request.rights & ~rights_mask) != 0) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (active_process() == nullptr || active_process()->closing) { result = static_cast<i64>(ipc_v1_error::state); }
        else if (!budget_admit(*active_process(), {0, 0, 0, 1, 0, 0})) { result = static_cast<i64>(ipc_v1_error::resources); }
        else if (!notification) {
            u32 object_slot = ipc_v1_max_wait_sets_system;
            for (u32 i = 0; i < ipc_v1_max_wait_sets_system; ++i) {
                if (!ipc_v1_wait_sets[i].used) { object_slot = i; break; }
            }
            if (object_slot == ipc_v1_max_wait_sets_system) { result = static_cast<i64>(ipc_v1_error::resources); }
            else {
                ipc_v1_wait_sets[object_slot] = ipc_v1_wait_set_record{true, 1, {}, active_process()->pid, active_process()->budget_mask};
                const u32 slot = ipc_v1_allocate_wait_set_handle(object_slot, active_process()->pid, request.rights, 0);
                if (slot == ipc_v1_max_wait_sets_system * ipc_v1_max_handles_per_process) {
                    ipc_v1_wait_sets[object_slot] = ipc_v1_wait_set_record{};
                    result = static_cast<i64>(ipc_v1_error::resources);
                } else {
                    request.handle_out = ipc_v1_wait_set_handles[slot].value;
                    copy_to_user(address, &request, sizeof(request)); result = 0;
                }
            }
        }
        else {
            u32 object_slot = ipc_v1_max_notifications_system;
            for (u32 i = 0; i < ipc_v1_max_notifications_system; ++i) {
                if (!ipc_v1_notifications[i].used) { object_slot = i; break; }
            }
            if (object_slot == ipc_v1_max_notifications_system) { result = static_cast<i64>(ipc_v1_error::resources); }
            else {
                ipc_v1_notifications[object_slot] = {true, 0, active_process()->pid, active_process()->budget_mask};
                const u32 slot = ipc_v1_allocate_notification_handle(object_slot, active_process()->pid, request.rights, 0);
                if (slot == ipc_v1_max_notifications_system * ipc_v1_max_handles_per_process) {
                    ipc_v1_notifications[object_slot] = ipc_v1_notification_record{};
                    result = static_cast<i64>(ipc_v1_error::resources);
                } else {
                    request.handle_out = ipc_v1_notification_handles[slot].value;
                    copy_to_user(address, &request, sizeof(request)); result = 0;
                }
            }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::notification_delegate) ||
        action == static_cast<u64>(ipc_v1_action::wait_set_delegate)) {
        ipc_v1_object_delegate request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        const bool notification = action == static_cast<u64>(ipc_v1_action::notification_delegate);
        auto* notification_source = notification ? ipc_v1_notification_handle_for(request.handle, active_process()->pid) : nullptr;
        auto* wait_set_source = notification ? nullptr : ipc_v1_wait_set_handle_for(request.handle, active_process()->pid);
        const u32 rights_mask = notification ? ipc_v1_notification_right_all : ipc_v1_wait_set_right_all;
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.flags != 0 ||
                 request.handle_out != 0 || request.reserved[0] != 0 || request.reserved[1] != 0 ||
                 request.target_pid == 0 || request.rights == 0 || (request.rights & ~rights_mask) != 0) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if ((notification && notification_source == nullptr) || (!notification && wait_set_source == nullptr)) {
            result = static_cast<i64>(ipc_v1_error::invalid_handle);
        } else if (notification
            ? ((notification_source->rights & static_cast<u32>(ipc_v1_notification_right::delegate)) == 0 ||
               (request.rights & ~notification_source->rights) != 0)
            : ((wait_set_source->rights & static_cast<u32>(ipc_v1_wait_set_right::delegate)) == 0 ||
               (request.rights & ~wait_set_source->rights) != 0)) { result = static_cast<i64>(ipc_v1_error::denied); }
        else if (task_by_pid(request.target_pid) == nullptr || task_by_pid(request.target_pid)->closing ||
                 task_by_pid(request.target_pid)->state == task_state::dead ||
                 task_by_pid(request.target_pid)->state == task_state::building) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (!ipc_v1_delegation_allowed(request.target_pid, notification ? ipc_v1_object_kind::notification :
                                              ipc_v1_object_kind::wait_set, request.handle, request.rights, request.badge)) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else {
            commit_user_output();
            if (notification) {
                const u32 slot = ipc_v1_allocate_notification_handle(notification_source->object_slot,
                                                                      request.target_pid, request.rights, request.badge);
                if (slot == ipc_v1_max_notifications_system * ipc_v1_max_handles_per_process) {
                    result = static_cast<i64>(ipc_v1_error::resources);
                } else { request.handle_out = ipc_v1_notification_handles[slot].value;
                    ipc_v1_consume_delegation(request.target_pid, request.handle_out);
                    copy_to_user(address, &request, sizeof(request)); result = 0; }
            } else {
                const u32 slot = ipc_v1_allocate_wait_set_handle(wait_set_source->object_slot,
                                                                  request.target_pid, request.rights, request.badge);
                if (slot == ipc_v1_max_wait_sets_system * ipc_v1_max_handles_per_process) {
                    result = static_cast<i64>(ipc_v1_error::resources);
                } else { request.handle_out = ipc_v1_wait_set_handles[slot].value;
                    ipc_v1_consume_delegation(request.target_pid, request.handle_out);
                    copy_to_user(address, &request, sizeof(request)); result = 0; }
            }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::notification_signal)) {
        ipc_v1_notification_signal request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* handle = ipc_v1_notification_handle_for(request.handle, active_process()->pid);
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.reserved[0] != 0 ||
                 request.reserved[1] != 0) { result = static_cast<i64>(ipc_v1_error::invalid_argument); }
        else if (handle == nullptr) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if ((handle->rights & static_cast<u32>(ipc_v1_notification_right::signal)) == 0) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else {
            auto& object = ipc_v1_notifications[handle->object_slot];
            if (!object.used) { result = static_cast<i64>(ipc_v1_error::closed); }
            else {
                object.pending_bits |= handle->badge;
                ipc_v1_wake_notification_waiter(handle->object_slot);
                ipc_v1_notify_wait_sets();
                result = 0;
            }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::wait_set_add)) {
        ipc_v1_wait_set_add request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* wait_handle = ipc_v1_wait_set_handle_for(request.wait_set_handle, active_process()->pid);
        auto* endpoint_handle = request.source_kind == static_cast<u32>(ipc_v1_wait_source::endpoint)
            ? ipc_v1_handle_for(request.source_handle, active_process()->pid) : nullptr;
        auto* notification_handle = request.source_kind == static_cast<u32>(ipc_v1_wait_source::notification)
            ? ipc_v1_notification_handle_for(request.source_handle, active_process()->pid) : nullptr;
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.flags != 0 ||
                 request.source_id_out != 0 || request.reserved32 != 0 ||
                 request.reserved[0] != 0 || request.reserved[1] != 0 ||
                 (request.source_kind != static_cast<u32>(ipc_v1_wait_source::endpoint) &&
                  request.source_kind != static_cast<u32>(ipc_v1_wait_source::notification))) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (wait_handle == nullptr) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if ((wait_handle->rights & static_cast<u32>(ipc_v1_wait_set_right::manage)) == 0) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else if ((request.source_kind == static_cast<u32>(ipc_v1_wait_source::endpoint) && endpoint_handle == nullptr) ||
                   (request.source_kind == static_cast<u32>(ipc_v1_wait_source::notification) && notification_handle == nullptr)) {
            result = static_cast<i64>(ipc_v1_error::invalid_handle);
        } else if (request.source_kind == static_cast<u32>(ipc_v1_wait_source::endpoint) &&
                   (endpoint_handle->rights & static_cast<u32>(ipc_v1_right::receive)) == 0) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else if (request.source_kind == static_cast<u32>(ipc_v1_wait_source::notification) &&
                   (notification_handle->rights & static_cast<u32>(ipc_v1_notification_right::wait)) == 0) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else {
            auto& object = ipc_v1_wait_sets[wait_handle->object_slot];
            u32 source_slot = ipc_v1_max_wait_set_sources;
            for (u32 i = 0; i < ipc_v1_max_wait_set_sources; ++i) {
                if (!object.sources[i].used) { source_slot = i; break; }
            }
            if (source_slot == ipc_v1_max_wait_set_sources || !object.next_source_id) {
                result = static_cast<i64>(ipc_v1_error::resources);
            } else {
                auto& source = object.sources[source_slot];
                source.used = true; source.closed = false; source.source_id = object.next_source_id++;
                source.source_kind = request.source_kind;
                source.object_slot = request.source_kind == static_cast<u32>(ipc_v1_wait_source::endpoint)
                    ? endpoint_handle->endpoint_slot : notification_handle->object_slot;
                request.source_id_out = source.source_id;
                copy_to_user(address, &request, sizeof(request)); result = 0;
                ipc_v1_notify_wait_sets();
            }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::wait_set_remove)) {
        ipc_v1_wait_set_remove request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* handle = ipc_v1_wait_set_handle_for(request.wait_set_handle, active_process()->pid);
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.source_id == 0 ||
                 request.reserved32 != 0 || request.reserved[0] != 0 || request.reserved[1] != 0) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (handle == nullptr) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if ((handle->rights & static_cast<u32>(ipc_v1_wait_set_right::manage)) == 0) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
            auto& object = ipc_v1_wait_sets[handle->object_slot];
            for (auto& source : object.sources) {
                if (source.used && source.source_id == request.source_id) {
                    source = ipc_v1_wait_set_source_record{}; result = 0; break;
                }
            }
            if (result == 0) { ipc_v1_notify_wait_sets(); }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::wait_set_wait)) {
        ipc_v1_wait_set_wait request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* handle = ipc_v1_wait_set_handle_for(request.handle, active_process()->pid);
        const u64 event_bytes = static_cast<u64>(request.capacity) * sizeof(ipc_v1_wait_event);
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.count_out != 0 ||
                 request.capacity > ipc_v1_max_wait_set_sources || (request.capacity != 0 && request.events == 0) ||
                 request.reserved[0] != 0 || request.reserved[1] != 0 ||
                 ipc_v1_ranges_overlap(address, sizeof(request), request.events, event_bytes)) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (!user_range_ok(request.events, event_bytes, true)) { result = static_cast<i64>(ipc_v1_error::address); }
        else if (handle == nullptr) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if ((handle->rights & static_cast<u32>(ipc_v1_wait_set_right::wait)) == 0) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else {
            ipc_v1_ready_event ready[ipc_v1_max_wait_set_sources]{};
            const u32 count = ipc_v1_collect_wait_set(handle->object_slot, ready);
            if (count != 0 && count > request.capacity) {
                request.count_out = count; copy_to_user(address, &request, sizeof(request));
                result = static_cast<i64>(ipc_v1_error::buffer_too_small);
            } else if (count != 0) {
                ipc_v1_wait_event events[ipc_v1_max_wait_set_sources]{};
                request.count_out = ipc_v1_consume_wait_set(handle->object_slot, events, request.capacity);
                if (request.count_out != 0) copy_to_user(request.events, events,
                    static_cast<u64>(request.count_out) * sizeof(ipc_v1_wait_event));
                copy_to_user(address, &request, sizeof(request)); result = 0;
            } else if (request.deadline_ns == 0) { result = static_cast<i64>(ipc_v1_error::would_block); }
            else if (thread_deadline_reached(clock::monotonic_ns(), request.deadline_ns)) {
                result = static_cast<i64>(ipc_v1_error::timeout);
            } else if (!ipc_v1_next_wait_order ||
                       !ipc_v1_pin(*active_thread(), 0, address, sizeof(request)) ||
                       !ipc_v1_pin(*active_thread(), 1, request.events, event_bytes)) {
                ipc_v1_unpin(*active_thread()); result = static_cast<i64>(ipc_v1_error::resources);
            } else {
                active_thread()->ipc_v1_request_address = address;
                active_thread()->ipc_v1_payload_address = request.events;
                active_thread()->ipc_v1_payload_capacity = request.capacity;
                active_thread()->ipc_v1_call_slot = handle->object_slot;
                active_thread()->ipc_v1_event_count = 0;
                commit_user_output();
                active_thread()->wait_target = request.handle;
                active_thread()->wait_order = ipc_v1_next_wait_order++;
                active_thread()->deadline_ns = request.deadline_ns;
                active_thread()->wait_kind = thread_wait_kind::ipc_v1_wait_set;
                arm_thread_wait(*active_thread());
                frame->result = 0; return schedule(frame);
            }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::notification_close)) {
        ipc_v1_object_close request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* handle = ipc_v1_notification_handle_for(request.handle, active_process()->pid);
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) ||
                 request.reserved[0] != 0 || request.reserved[1] != 0) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (handle == nullptr) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if ((handle->rights & static_cast<u32>(ipc_v1_notification_right::manage)) == 0) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else { ipc_v1_close_notification(handle->object_slot); result = 0; }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::wait_set_close)) {
        ipc_v1_object_close request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* handle = ipc_v1_wait_set_handle_for(request.handle, active_process()->pid);
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) ||
                 request.reserved[0] != 0 || request.reserved[1] != 0) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (handle == nullptr) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if ((handle->rights & static_cast<u32>(ipc_v1_wait_set_right::manage)) == 0) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else { ipc_v1_close_wait_set(handle->object_slot); result = 0; }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::notification_wait)) {
        ipc_v1_notification_wait request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* handle = ipc_v1_notification_handle_for(request.handle, active_process()->pid);
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.bits_out != 0 ||
                 request.reserved[0] != 0 || request.reserved[1] != 0) { result = static_cast<i64>(ipc_v1_error::invalid_argument); }
        else if (handle == nullptr) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if ((handle->rights & static_cast<u32>(ipc_v1_notification_right::wait)) == 0) {
            result = static_cast<i64>(ipc_v1_error::denied);
        } else {
            auto& object = ipc_v1_notifications[handle->object_slot];
            if (!object.used) { result = static_cast<i64>(ipc_v1_error::closed); }
            else if (object.pending_bits != 0) {
                request.bits_out = object.pending_bits; object.pending_bits = 0;
                copy_to_user(address, &request, sizeof(request)); result = 0;
            } else if (request.deadline_ns == 0) { result = static_cast<i64>(ipc_v1_error::would_block); }
            else if (thread_deadline_reached(clock::monotonic_ns(), request.deadline_ns)) {
                result = static_cast<i64>(ipc_v1_error::timeout);
            } else if (!ipc_v1_next_wait_order || !ipc_v1_pin(*active_thread(), 0, address, sizeof(request))) {
                ipc_v1_unpin(*active_thread()); result = static_cast<i64>(ipc_v1_error::resources);
            } else {
                active_thread()->ipc_v1_request_address = address;
                active_thread()->ipc_v1_label = 0;
                commit_user_output();
                active_thread()->ipc_v1_call_slot = handle->object_slot;
                active_thread()->wait_target = request.handle;
                active_thread()->wait_order = ipc_v1_next_wait_order++;
                active_thread()->deadline_ns = request.deadline_ns;
                active_thread()->wait_kind = thread_wait_kind::ipc_v1_notification;
                arm_thread_wait(*active_thread());
                frame->result = 0; return schedule(frame);
            }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::call)) {
        ipc_v1_call request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* handle = ipc_v1_handle_for(request.handle, active_process()->pid);
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.reserved != 0 ||
                 request.reply_length_out != 0 || request.phase_out != 0 || request.reply_label_out != 0 ||
                 request.send_length > ipc_v1_max_message_bytes || request.reply_capacity > ipc_v1_max_message_bytes ||
                 (request.send_length != 0 && request.send_buffer == 0) ||
                 (request.reply_capacity != 0 && request.reply_buffer == 0)) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (handle == nullptr) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if ((handle->rights & static_cast<u32>(ipc_v1_right::call)) == 0) { result = static_cast<i64>(ipc_v1_error::denied); }
        else if (ipc_v1_endpoints[handle->endpoint_slot].page_fault) { result = static_cast<i64>(ipc_v1_error::denied); }
        else if (!user_range_ok(request.send_buffer, request.send_length, false) ||
                 !user_range_ok(request.reply_buffer, request.reply_capacity, true)) {
            result = static_cast<i64>(ipc_v1_error::address);
        } else if (ipc_v1_ranges_overlap(address, sizeof(request), request.reply_buffer, request.reply_capacity)) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else {
            u32 endpoint_slot = handle->endpoint_slot;
            bool receiver_can_accept = false;
            for (const auto& thread : threads) {
                if (thread.state == thread_state::blocked && thread.wait_kind == thread_wait_kind::ipc_v1_receive) {
                    auto* receive_handle = ipc_v1_handle_for(thread.wait_target, thread.process->pid);
                    if (receive_handle != nullptr && receive_handle->endpoint_slot == endpoint_slot) {
                        receiver_can_accept = receiver_can_accept ||
                            (thread.ipc_v1_payload_capacity >= request.send_length &&
                             ipc_v1_token_count(thread.process->pid) < ipc_v1_max_reply_tokens_per_process);
                    }
                }
            }
            u32 queue_depth = 0;
            for (const auto& call : ipc_v1_calls) {
                if (call.state == ipc_v1_call_state::queued && call.endpoint_slot == endpoint_slot) { ++queue_depth; }
            }
            if (thread_deadline_reached(clock::monotonic_ns(), request.deadline_ns) &&
                request.deadline_ns != 0 && !receiver_can_accept) {
                request.phase_out = static_cast<u32>(ipc_v1_call_phase::not_delivered);
                copy_to_user(address, &request, sizeof(request)); result = static_cast<i64>(ipc_v1_error::timeout);
            } else if (request.deadline_ns == 0 && !receiver_can_accept) {
                result = static_cast<i64>(ipc_v1_error::would_block);
            } else if (queue_depth >= ipc_v1_max_queue_per_endpoint && !receiver_can_accept) {
                result = static_cast<i64>(ipc_v1_error::queue_full);
            } else {
                const u32 slot = ipc_v1_free_call_slot();
                if (slot == ipc_v1_max_pending_calls || !ipc_v1_next_wait_order ||
                    (ipc_v1_pager_reservations && !ipc_v1_has_ordinary_call_room())) {
                    result = static_cast<i64>(ipc_v1_error::resources);
                }
                else if (!ipc_v1_pin(*active_thread(), 0, address, sizeof(request)) ||
                         !ipc_v1_pin(*active_thread(), 1, request.reply_buffer, request.reply_capacity)) {
                    ipc_v1_unpin(*active_thread()); result = static_cast<i64>(ipc_v1_error::resources);
                } else {
                    commit_user_output();
                    auto& call = ipc_v1_calls[slot]; call = ipc_v1_call_record{};
                    call.state = ipc_v1_call_state::queued; call.endpoint_slot = endpoint_slot;
                    call.caller_thread_slot = slot_index(threads, active_thread());
                    call.caller_pid = active_process()->pid; call.deadline_ns = request.deadline_ns;
                    call.order = ipc_v1_next_wait_order++; call.label = request.label;
                    call.badge = handle->badge;
                    call.payload_length = request.send_length; call.reply_capacity = request.reply_capacity;
                    if (request.send_length != 0) copy_from_user(call.payload, request.send_buffer, request.send_length);
                    active_thread()->ipc_v1_request_address = address;
                    active_thread()->ipc_v1_reply_address = request.reply_buffer;
                    active_thread()->ipc_v1_call_slot = slot;
                    active_thread()->ipc_v1_phase = static_cast<u32>(ipc_v1_call_phase::not_delivered);
                    active_thread()->ipc_v1_length = 0;
                    active_thread()->deadline_ns = request.deadline_ns;
                    ipc_v1_try_deliver_queued(endpoint_slot);
                    if (call.state == ipc_v1_call_state::queued) { ipc_v1_notify_wait_sets(); }
                    thread_record* direct_receiver = nullptr;
                    if (request.deadline_ns != 0 && request.send_length <= ipc_v1_fastpath_max_bytes &&
                        request.reply_capacity <= ipc_v1_fastpath_max_bytes &&
                        call.state == ipc_v1_call_state::delivered) {
                        direct_receiver = ipc_v1_receiver_for_call(slot);
                    }
                    if (request.deadline_ns == 0 && call.state == ipc_v1_call_state::queued) {
                        call = ipc_v1_call_record{}; ipc_v1_unpin(*active_thread());
                        active_thread()->ipc_v1_request_address = active_thread()->ipc_v1_reply_address = 0;
                        result = static_cast<i64>(ipc_v1_error::would_block);
                        frame->result = static_cast<u64>(result); return frame;
                    }
                    active_thread()->wait_kind = thread_wait_kind::ipc_v1_call;
                    arm_thread_wait(*active_thread());
                    frame->result = 0; return schedule(frame, direct_receiver);
                }
            }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::receive)) {
        ipc_v1_receive request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        auto* handle = ipc_v1_handle_for(request.handle, active_process()->pid);
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.reserved[0] != 0 ||
                 request.reserved[1] != 0 || request.message_length_out != 0 || request.label_out != 0 ||
                 request.badge_out != 0 || request.reply_token_out != 0 || request.capacity > ipc_v1_max_message_bytes ||
                 (request.capacity != 0 && request.buffer == 0)) { result = static_cast<i64>(ipc_v1_error::invalid_argument); }
        else if (handle == nullptr) { result = static_cast<i64>(ipc_v1_error::invalid_handle); }
        else if ((handle->rights & static_cast<u32>(ipc_v1_right::receive)) == 0) { result = static_cast<i64>(ipc_v1_error::denied); }
        else if (!user_range_ok(request.buffer, request.capacity, true)) { result = static_cast<i64>(ipc_v1_error::address); }
        else if (ipc_v1_ranges_overlap(address, sizeof(request), request.buffer, request.capacity)) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        }
        else {
            u32 call_slot = ipc_v1_max_pending_calls;
            for (u32 i = 0; i < ipc_v1_max_pending_calls; ++i) {
                if (ipc_v1_calls[i].state == ipc_v1_call_state::queued && ipc_v1_calls[i].endpoint_slot == handle->endpoint_slot &&
                    (call_slot == ipc_v1_max_pending_calls || ipc_v1_calls[i].order < ipc_v1_calls[call_slot].order)) call_slot = i;
            }
            if (call_slot != ipc_v1_max_pending_calls) {
                auto& call = ipc_v1_calls[call_slot];
                if (call.payload_length > request.capacity) {
                    request.message_length_out = call.payload_length; copy_to_user(address, &request, sizeof(request));
                    result = static_cast<i64>(ipc_v1_error::buffer_too_small);
                } else if (ipc_v1_token_count(active_process()->pid) >= ipc_v1_max_reply_tokens_per_process || !ipc_v1_next_reply_token) {
                    result = static_cast<i64>(ipc_v1_error::resources);
                } else {
                    call.state = ipc_v1_call_state::delivered; call.receiver_pid = active_process()->pid;
                    call.reply_token = ipc_v1_next_reply_token++;
                    request.message_length_out = call.payload_length; request.label_out = call.label;
                    request.badge_out = call.badge; request.reply_token_out = call.reply_token;
                    copy_to_user(address, &request, sizeof(request));
                    if (call.payload_length) copy_ipc_payload(reinterpret_cast<void*>(request.buffer),
                                                              call.payload, call.payload_length);
                    ipc_v1_try_deliver_queued(handle->endpoint_slot);
                    ipc_v1_notify_wait_sets();
                    result = 0;
                }
            } else if (request.deadline_ns == 0) { result = static_cast<i64>(ipc_v1_error::would_block); }
            else if (thread_deadline_reached(clock::monotonic_ns(), request.deadline_ns)) { result = static_cast<i64>(ipc_v1_error::timeout); }
            else if (!ipc_v1_next_wait_order) { result = static_cast<i64>(ipc_v1_error::resources); }
            else if (!ipc_v1_pin(*active_thread(), 0, address, sizeof(request)) ||
                     !ipc_v1_pin(*active_thread(), 1, request.buffer, request.capacity)) {
                ipc_v1_unpin(*active_thread()); result = static_cast<i64>(ipc_v1_error::resources);
            } else {
                commit_user_output();
                active_thread()->ipc_v1_request_address = address; active_thread()->ipc_v1_payload_address = request.buffer;
                active_thread()->ipc_v1_payload_capacity = request.capacity; active_thread()->ipc_v1_length = 0;
                active_thread()->ipc_v1_call_slot = handle->endpoint_slot;
                active_thread()->wait_target = request.handle; active_thread()->wait_order = ipc_v1_next_wait_order++;
                active_thread()->deadline_ns = request.deadline_ns; active_thread()->wait_kind = thread_wait_kind::ipc_v1_receive;
                arm_thread_wait(*active_thread());
                ipc_v1_try_deliver_queued(handle->endpoint_slot);
                frame->result = 0; return schedule(frame);
            }
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::pager_supply)) {
        ipc_v1_pager_supply request{};
        if ((address & 7u) || !user_range_ok(address, sizeof(request), false)) {
            frame->result = static_cast<u64>(ipc_v1_error::address);
        } else {
            copy_from_user(&request, address, sizeof(request));
            frame->result = static_cast<u64>(pager_supply_page(request));
        }
        return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::pager_supply_grant)) {
        ipc_v1_pager_supply_grant request{};
        if ((address & 7u) || !user_range_ok(address, sizeof(request), false)) {
            frame->result = static_cast<u64>(ipc_v1_error::address);
        } else {
            copy_from_user(&request, address, sizeof(request));
            frame->result = static_cast<u64>(pager_supply_grant_page(request));
        }
        return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::reply)) {
        ipc_v1_reply request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.reserved32 != 0 ||
                 request.reserved[0] != 0 || request.reserved[1] != 0 || request.length > ipc_v1_max_message_bytes ||
                 (request.length != 0 && request.buffer == 0)) { result = static_cast<i64>(ipc_v1_error::invalid_argument); }
        else if (!user_range_ok(request.buffer, request.length, false)) { result = static_cast<i64>(ipc_v1_error::address); }
        else {
            u8 payload[ipc_v1_max_message_bytes]{};
            if (request.length) copy_from_user(payload, request.buffer, request.length);
            result = ipc_v1_reply_token(request.reply_token, request.label, payload, request.length);
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    if (action == static_cast<u64>(ipc_v1_action::reply_receive)) {
        ipc_v1_reply_receive request{};
        if ((address & 7u) != 0 || !user_range_ok(address, sizeof(request), false) ||
            !user_range_ok(address, sizeof(request), true)) {
            frame->result = static_cast<u64>(ipc_v1_error::address); return frame;
        }
        copy_from_user(&request, address, sizeof(request));
        if (request.header.version != ipc_v1_version) { result = static_cast<i64>(ipc_v1_error::unsupported); }
        else if (!ipc_v1_header_valid(request.header, sizeof(request)) || request.reply_consumed_out != 0 ||
                 request.receive_length_out != 0 || request.label_out != 0 || request.badge_out != 0 ||
                 request.next_reply_token_out != 0 || request.reserved[0] != 0 || request.reserved[1] != 0 ||
                 request.reply_length > ipc_v1_max_message_bytes || request.receive_capacity > ipc_v1_max_message_bytes ||
                 (request.reply_length != 0 && request.reply_buffer == 0) ||
                 (request.receive_capacity != 0 && request.receive_buffer == 0)) {
            result = static_cast<i64>(ipc_v1_error::invalid_argument);
        } else if (!user_range_ok(request.reply_buffer, request.reply_length, false)) {
            result = static_cast<i64>(ipc_v1_error::address);
        } else {
            u8 reply_payload[ipc_v1_max_message_bytes]{};
            if (request.reply_length) copy_from_user(reply_payload, request.reply_buffer, request.reply_length);
            // Reply and receive are separate commits: an unsuccessful receive
            // must still report that the reply token has already been consumed.
            commit_user_output();
            result = ipc_v1_reply_token(request.reply_token, request.reply_label,
                                        reply_payload, request.reply_length);
            if (result != 0) { frame->result = static_cast<u64>(result); return frame; }
            request.reply_consumed_out = ipc_v1_reply_consumed;
            auto finish_receive_error = [&](i64 error, u32 required = 0) {
                request.receive_length_out = required;
                copy_to_user(address, &request, sizeof(request));
                frame->result = static_cast<u64>(error);
                return static_cast<void*>(frame);
            };
            auto* receive_handle = ipc_v1_handle_for(request.receive_handle, active_process()->pid);
            if (receive_handle == nullptr) { return finish_receive_error(static_cast<i64>(ipc_v1_error::invalid_handle)); }
            if ((receive_handle->rights & static_cast<u32>(ipc_v1_right::receive)) == 0) {
                return finish_receive_error(static_cast<i64>(ipc_v1_error::denied));
            }
            if (!user_range_ok(request.receive_buffer, request.receive_capacity, true)) {
                return finish_receive_error(static_cast<i64>(ipc_v1_error::address));
            }
            if (ipc_v1_ranges_overlap(address, sizeof(request), request.receive_buffer, request.receive_capacity)) {
                return finish_receive_error(static_cast<i64>(ipc_v1_error::invalid_argument));
            }
            u32 call_slot = ipc_v1_max_pending_calls;
            for (u32 i = 0; i < ipc_v1_max_pending_calls; ++i) {
                if (ipc_v1_calls[i].state == ipc_v1_call_state::queued &&
                    ipc_v1_calls[i].endpoint_slot == receive_handle->endpoint_slot &&
                    (call_slot == ipc_v1_max_pending_calls || ipc_v1_calls[i].order < ipc_v1_calls[call_slot].order)) {
                    call_slot = i;
                }
            }
            if (call_slot != ipc_v1_max_pending_calls) {
                auto& call = ipc_v1_calls[call_slot];
                if (call.payload_length > request.receive_capacity) {
                    return finish_receive_error(static_cast<i64>(ipc_v1_error::buffer_too_small), call.payload_length);
                }
                if (ipc_v1_token_count(active_process()->pid) >= ipc_v1_max_reply_tokens_per_process || !ipc_v1_next_reply_token) {
                    return finish_receive_error(static_cast<i64>(ipc_v1_error::resources));
                }
                call.state = ipc_v1_call_state::delivered; call.receiver_pid = active_process()->pid;
                call.reply_token = ipc_v1_next_reply_token++;
                request.receive_length_out = call.payload_length; request.label_out = call.label;
                request.badge_out = call.badge; request.next_reply_token_out = call.reply_token;
                copy_to_user(address, &request, sizeof(request));
                if (call.payload_length) copy_ipc_payload(reinterpret_cast<void*>(request.receive_buffer),
                                                          call.payload, call.payload_length);
                ipc_v1_try_deliver_queued(receive_handle->endpoint_slot);
                ipc_v1_notify_wait_sets();
                frame->result = 0; return frame;
            }
            if (request.deadline_ns == 0) { return finish_receive_error(static_cast<i64>(ipc_v1_error::would_block)); }
            if (thread_deadline_reached(clock::monotonic_ns(), request.deadline_ns)) {
                return finish_receive_error(static_cast<i64>(ipc_v1_error::timeout));
            }
            if (!ipc_v1_next_wait_order || !ipc_v1_pin(*active_thread(), 0, address, sizeof(request)) ||
                !ipc_v1_pin(*active_thread(), 1, request.receive_buffer, request.receive_capacity)) {
                ipc_v1_unpin(*active_thread());
                return finish_receive_error(static_cast<i64>(ipc_v1_error::resources));
            }
            commit_user_output();
            active_thread()->ipc_v1_request_address = address;
            active_thread()->ipc_v1_payload_address = request.receive_buffer;
            active_thread()->ipc_v1_payload_capacity = request.receive_capacity;
            active_thread()->ipc_v1_reply_consumed = ipc_v1_reply_consumed;
            active_thread()->ipc_v1_wait_action = static_cast<u32>(ipc_v1_action::reply_receive);
            active_thread()->ipc_v1_length = 0;
            active_thread()->ipc_v1_call_slot = receive_handle->endpoint_slot;
            active_thread()->wait_target = request.receive_handle;
            active_thread()->wait_order = ipc_v1_next_wait_order++;
            active_thread()->deadline_ns = request.deadline_ns;
            active_thread()->wait_kind = thread_wait_kind::ipc_v1_receive;
            arm_thread_wait(*active_thread());
            ipc_v1_try_deliver_queued(receive_handle->endpoint_slot);
            frame->result = 0; return schedule(frame);
        }
        frame->result = static_cast<u64>(result); return frame;
    }
    frame->result = static_cast<u64>(ipc_v1_error::unsupported); return frame;
}

#include "device_tasks.inc"

i64 observe_ipc_v1_resources(u64 address, u64 flags) {
    if (!active_process() || !active_process()->supervisor) return static_cast<i64>(ipc_v1_error::denied);
    if (flags) return static_cast<i64>(ipc_v1_error::invalid_argument);
    if (address % alignof(ipc_v1_resource_snapshot) ||
        !user_range_ok(address, sizeof(ipc_v1_resource_snapshot), false))
        return static_cast<i64>(ipc_v1_error::address);

    ipc_v1_resource_snapshot sample{};
    copy_from_user(&sample, address, sizeof(sample));
    if (sample.header.version != ipc_v1_version) return static_cast<i64>(ipc_v1_error::unsupported);
    if (!ipc_v1_header_valid(sample.header, sizeof(sample)))
        return static_cast<i64>(ipc_v1_error::invalid_argument);
    const auto* bytes = reinterpret_cast<const u8*>(&sample);
    for (usize i = sizeof(sample.header); i < sizeof(sample); ++i)
        if (bytes[i] != 0) return static_cast<i64>(ipc_v1_error::invalid_argument);
    if (!user_range_ok(address, sizeof(sample), true))
        return static_cast<i64>(ipc_v1_error::address);

    // The syscall gate serializes the producer tables. A sample does not run
    // expiry, deliver queued calls or wake their waiters.
    sample.sampled_at_ns = clock::monotonic_ns();
    sample.endpoints.capacity = ipc_v1_max_endpoints_system;
    sample.notifications.capacity = ipc_v1_max_notifications_system;
    sample.wait_sets.capacity = ipc_v1_max_wait_sets_system;
    sample.grants.capacity = ipc_v1_max_grants_system;
    sample.grant_mappings.capacity = ipc_v1_max_grant_mappings_system;
    sample.pending_calls.capacity = ipc_v1_max_pending_calls;
    for (const auto& endpoint : ipc_v1_endpoints)
        if (endpoint.used) ++sample.endpoints.used;
    for (const auto& notification : ipc_v1_notifications)
        if (notification.used) ++sample.notifications.used;
    for (const auto& set : ipc_v1_wait_sets)
        if (set.used) ++sample.wait_sets.used;
    for (const auto& grant : ipc_v1_grants) {
        if (!grant.used) continue;
        ++sample.grants.used;
        sample.grant_backing_pages += grant.page_count;
    }
    for (const auto& mapping : ipc_v1_grant_mappings) {
        if (!mapping.used) continue;
        ++sample.grant_mappings.used;
        sample.mapped_pages += mapping.page_count;
    }
    for (const auto& call : ipc_v1_calls) {
        if (call.state == ipc_v1_call_state::free) continue;
        ++sample.pending_calls.used;
        if (call.state == ipc_v1_call_state::queued) ++sample.queued_calls;
        if (call.state == ipc_v1_call_state::delivered) ++sample.delivered_calls;
    }
    copy_to_user(address, &sample, sizeof(sample));
    return 0;
}

#if XOS_FOREIGN_DOMAIN
#include "../arch/x86_64/execution_domain.inc"
#endif

void* process_syscall(interrupt_frame* frame) {
    if (frame->result == sys_ipc_v1) {
        if (frame->first == static_cast<u64>(ipc_v1_action::resource_snapshot)) {
            frame->result = static_cast<u64>(observe_ipc_v1_resources(frame->second, frame->third));
            return frame;
        }
        return ipc_v1_syscall(frame);
    }
    i64 result = process_error_invalid;
    const u64 first = frame->first, second = frame->second, third = frame->third;
    switch (frame->result) {
#if XOS_PC_RUNTIME
    case sys_irq_event: {
        const auto action = static_cast<irq_event_action>(first);
        if (action == irq_event_action::bind) {
            if (second != pio_resource_com1 || third != 0) { break; }
            if (active_process()->pid != pio_com1_owner) { result = process_error_denied; break; }
            if (irq_token != 0 || irq_quarantined || irq_next_token > 0x7fffffffffffffffull) {
                result = process_error_state; break;
            }
            irq_owner = active_process()->pid;
            irq_token = irq_next_token++;
            irq_sequence = 0;
            irq_pending = false;
            platform::irq_unmask(platform::pc::com1_irq);
            result = static_cast<i64>(irq_token);
        } else {
            if (irq_token == 0 || second != irq_token || active_process()->pid != irq_owner) {
                result = process_error_denied; break;
            }
            if (action == irq_event_action::wait) {
                if (irq_pending) { result = static_cast<i64>(irq_sequence); break; }
                if (third == 0) { result = process_error_would_block; break; }
                if (thread_deadline_reached(clock::monotonic_ns(), third)) { result = thread_error_timeout; break; }
                active_thread()->wait_kind = thread_wait_kind::irq_event;
                active_thread()->wait_target = irq_token;
                active_thread()->deadline_ns = third;
                arm_thread_wait(*active_thread());
                frame->result = 0; return schedule(frame);
            }
            if (action == irq_event_action::ack) {
                if (!irq_pending || third != irq_sequence) { result = process_error_state; break; }
                irq_pending = false;
                platform::irq_unmask(platform::pc::com1_irq);
                result = 0;
            } else if (action == irq_event_action::close) {
                if (third != 0) { break; }
                release_irq(); result = 0;
            }
        }
        break;
    }
    case sys_pio_grant: {
        if (third == pio_resource_pc_speaker) {
            const auto speaker_action = static_cast<pio_grant_action>(first);
            if (speaker_action == pio_grant_action::delegate) {
                if (!active_process()->supervisor) { result = process_error_denied; break; }
                process_record* target = owned_process(second);
                if (target == nullptr || target->state != task_state::building || domains.target(target->pid) ||
                    target->replacement_pending || target->fork_pending || target->pc_speaker_controller) {
                    result = process_error_denied; break;
                }
                if (pio_speaker_delegated_controller != 0 || pio_speaker_owner != 0) {
                    result = process_error_state; break;
                }
                target->pc_speaker_controller = true;
                pio_speaker_delegated_controller = target->pid;
                result = 0;
                break;
            }
            if (speaker_action == pio_grant_action::release) {
                if (second != 0 || active_process()->pid != pio_speaker_owner) {
                    result = process_error_denied; break;
                }
                release_pc_speaker(active_process()); result = 0;
                break;
            }
            if (speaker_action == pio_grant_action::speaker_prepare) {
                if (second != 0 || active_process()->pid != pio_speaker_owner) {
                    result = process_error_denied; break;
                }
                platform::pc_speaker_prepare_tone(); result = 0;
                break;
            }
            if (speaker_action == pio_grant_action::controller) {
                if (second != 0) { break; }
                result = active_process()->pid == pio_speaker_owner && pio_speaker_controller != 0
                    ? static_cast<i64>(pio_speaker_controller) : process_error_denied;
                break;
            }
            if (speaker_action == pio_grant_action::query) {
                if (second != 0) { break; }
                if (!active_process()->supervisor && active_process()->pid != pio_speaker_delegated_controller) {
                    result = process_error_denied; break;
                }
                result = pio_speaker_owner != 0 ? 1 : 0;
            } else if (speaker_action == pio_grant_action::grant) {
                if (!active_process()->supervisor && active_process()->pid != pio_speaker_delegated_controller) {
                    result = process_error_denied; break;
                }
                process_record* target = owned_process(second);
                if (target == nullptr || target->state != task_state::building || domains.target(target->pid) ||
                    target->replacement_pending || target->fork_pending || target->pc_speaker_io ||
                    target->pc_speaker_controller) {
                    result = process_error_denied; break;
                }
                if (pio_speaker_owner != 0) { result = process_error_state; break; }
                target->pc_speaker_io = true;
                target->pc_speaker_lease_started = false;
                target->pc_speaker_deadline_ns = 0;
                pio_speaker_owner = target->pid;
                pio_speaker_controller = active_process()->pid;
                result = 0;
            } else if (speaker_action == pio_grant_action::revoke) {
                process_record* target = task_by_pid(second);
                if (target != nullptr && target->pid == pio_speaker_delegated_controller &&
                    active_process()->supervisor && target->parent == active_process()->pid) {
                    revoke_pc_speaker_controller(target);
                    result = 0; break;
                }
                if ((!active_process()->supervisor && active_process()->pid != pio_speaker_delegated_controller) ||
                    target == nullptr || target->parent != active_process()->pid ||
                    target->pid != pio_speaker_owner || pio_speaker_controller != active_process()->pid) {
                    result = process_error_denied; break;
                }
                release_pc_speaker(target); result = 0;
            }
            break;
        }
        if (third != pio_resource_com1) { break; }
        const auto action = static_cast<pio_grant_action>(first);
        if (action == pio_grant_action::controller) {
            if (second != 0) { break; }
            result = active_process()->pid == pio_com1_owner && pio_com1_controller != 0
                ? static_cast<i64>(pio_com1_controller) : process_error_denied;
            break;
        }
        if (!active_process()->supervisor) { result = process_error_denied; break; }
        if (action == pio_grant_action::query) {
            if (second != 0) { break; }
            result = pio_com1_quarantined ? 2 : pio_com1_owner != 0 ? 1 : 0;
        } else if (action == pio_grant_action::grant) {
            process_record* target = owned_process(second);
            if (target == nullptr || target->state != task_state::building || domains.target(target->pid) || target->replacement_pending ||
                target->fork_pending || target->io_window_length != 0) {
                result = process_error_denied; break;
            }
            if (pio_com1_owner != 0 || pio_com1_quarantined) { result = process_error_state; break; }
            if (platform::debug_serial_attached() && !platform::debug_detach_serial()) {
                result = process_error_busy; break;
            }
            platform::irq_mask(platform::pc::com1_irq);
            target->io_window_first = platform::pc::com1_port;
            target->io_window_length = platform::pc::com1_length;
            pio_com1_owner = target->pid;
            pio_com1_controller = active_process()->pid;
            result = 0;
        } else if (action == pio_grant_action::recover) {
            if (second != 0) { break; }
            // COM1 has no DMA and IRQ4 is exclusively routed. Reset only the
            // kernel's access/interrupt bookkeeping; the next user driver must
            // reinitialize the device and cannot infer prior I/O results.
            if (!pio_com1_quarantined || pio_com1_owner != 0 || irq_owner != 0 || irq_token != 0 ||
                platform::debug_serial_attached()) { result = process_error_state; break; }
            platform::irq_mask(platform::pc::com1_irq);
            irq_quarantined = false;
            pio_com1_quarantined = false;
            result = 0;
        } else if (action == pio_grant_action::revoke) {
            process_record* target = task_by_pid(second);
            if (target == nullptr || target->parent != active_process()->pid || target->pid != pio_com1_owner) {
                result = process_error_denied; break;
            }
            quarantine_com1(target); result = 0;
        }
        break;
    }
#else
    case sys_irq_event: case sys_pio_grant: result = process_error_denied; break;
#endif
    case sys_channel: {
        const auto action = static_cast<channel_action>(first);
        if (action == channel_action::create || action == channel_action::create_extended) {
            if (third != 0 || !user_range_ok(second, sizeof(channel_create), false)) { break; }
            channel_create request{};
            copy_from_user(&request, second, sizeof(request));
            if (request.version != channel_version || request.size != sizeof(request) || request.reserved != 0 ||
                request.capacity == 0 || request.capacity > file_message_bytes ||
                request.sender_pid == request.receiver_pid) { break; }
            process_record* sender = task_by_pid(request.sender_pid);
            process_record* receiver = task_by_pid(request.receiver_pid);
            auto controlled = [](const process_record* task) {
                return task != nullptr && task->state != task_state::dead && !task->closing &&
                    !task->replacement_pending && !domains.process_child(task->pid) &&
                    (task == active_process() || (task->parent == active_process()->pid &&
                     completion_for(active_process()->pid, task->pid) != nullptr));
            };
            if (!controlled(sender) || !controlled(receiver)) { result = process_error_denied; break; }
            u32 owned = 0;
            for (const auto& endpoint : endpoints) {
                if (endpoint.used && endpoint.generic_channel && endpoint.owner_pid == active_process()->pid) { ++owned; }
            }
            const u32 owner_limit = action == channel_action::create_extended ? 6 : 4;
            if (owned >= owner_limit || !budget_admit(*active_process(), {0, 0, 0, 1, 0, 0})) { result = process_error_resources; break; }
            const u32 handle = endpoint_attach(receiver->pid, sender->pid, active_process()->pid, request.capacity);
            if (handle == 0) { result = process_error_resources; break; }
            endpoint_for(handle)->generic_channel = true;
            result = static_cast<i64>(handle);
        } else if (action == channel_action::fork_pair) {
            if (third != 0 || !user_range_ok(second, sizeof(channel_fork_pair), false) ||
                !user_range_ok(second, sizeof(channel_fork_pair), true)) break;
            channel_fork_pair request{};
            copy_from_user(&request, second, sizeof(request));
            if (request.version != channel_version || request.size != sizeof(request) ||
                request.child_send != 0 || request.child_receive != 0 ||
                request.source_send == request.source_receive) break;
            endpoint_record* send = endpoint_for(request.source_send);
            endpoint_record* receive = endpoint_for(request.source_receive);
            process_record* child = owned_process(request.child_pid);
            if (child == nullptr || child->state != task_state::building || !child->fork_pending ||
                child->fork_source != active_process()->pid || child->parent != active_process()->pid ||
                completion_for(active_process()->pid, child->pid) == nullptr || send == nullptr || receive == nullptr ||
                !send->generic_channel || !receive->generic_channel || send->sender_pid != active_process()->pid ||
                receive->receiver_pid != active_process()->pid || send->receiver_pid != receive->sender_pid ||
                send->owner_pid != receive->owner_pid || send->pending || receive->pending) {
                result = process_error_denied; break;
            }
            const u64 peer = send->receiver_pid;
            process_record* peer_task = task_by_pid(peer);
            process_record* owner = task_by_pid(send->owner_pid);
            if (peer_task == nullptr || peer_task->closing || peer_task->state == task_state::dead ||
                owner == nullptr || owner->closing || owner->state == task_state::dead) {
                result = process_error_state; break;
            }
            u32 free_count = 0, owned = 0;
            bool duplicate = false;
            for (const auto& endpoint : endpoints) {
                if (!endpoint.used) { ++free_count; continue; }
                if (!endpoint.generic_channel) continue;
                if (endpoint.owner_pid == send->owner_pid) ++owned;
                if ((endpoint.sender_pid == child->pid && endpoint.receiver_pid == peer) ||
                    (endpoint.receiver_pid == child->pid && endpoint.sender_pid == peer)) duplicate = true;
            }
            if (duplicate) { result = process_error_state; break; }
            if (owned > 6 || free_count < 2 || next_endpoint_handle > 0xfffffffeull ||
                !budget_admit(*owner, {0, 0, 0, 2, 0, 0})) {
                result = process_error_resources; break;
            }
            request.child_send = endpoint_attach(peer, child->pid, send->owner_pid, send->capacity);
            request.child_receive = endpoint_attach(child->pid, peer, send->owner_pid, receive->capacity);
            // Free slots and handle space were reserved by checks in this
            // non-preemptible kernel section; both allocations must succeed.
            endpoint_for(request.child_send)->generic_channel = true;
            endpoint_for(request.child_receive)->generic_channel = true;
            endpoint_for(request.child_send)->derived_from = request.source_send;
            endpoint_for(request.child_receive)->derived_from = request.source_receive;
            copy_to_user(second, &request, sizeof(request));
            result = 0;
        } else if (action == channel_action::verify_fork_pair) {
            if (third != 0 || !user_range_ok(second, sizeof(channel_fork_verification), false)) break;
            channel_fork_verification request{};
            copy_from_user(&request, second, sizeof(request));
            if (request.version != channel_version || request.size != sizeof(request)) break;
            endpoint_record* source_in = endpoint_for(request.source_incoming);
            endpoint_record* source_out = endpoint_for(request.source_outgoing);
            endpoint_record* child_in = endpoint_for(request.child_incoming);
            endpoint_record* child_out = endpoint_for(request.child_outgoing);
            process_record* child = task_by_pid(request.child_pid);
            if (source_in == nullptr || source_out == nullptr || child_in == nullptr || child_out == nullptr ||
                child == nullptr || child->state != task_state::building || !child->fork_pending ||
                !source_in->generic_channel || !source_out->generic_channel ||
                !child_in->generic_channel || !child_out->generic_channel ||
                source_in->receiver_pid != active_process()->pid || source_out->sender_pid != active_process()->pid ||
                child_in->receiver_pid != active_process()->pid || child_out->sender_pid != active_process()->pid ||
                source_in->sender_pid != source_out->receiver_pid ||
                child->parent != source_in->sender_pid || child->fork_source != child->parent ||
                child_in->sender_pid != child->pid || child_out->receiver_pid != child->pid ||
                source_in->owner_pid != source_out->owner_pid ||
                child_in->owner_pid != source_in->owner_pid || child_out->owner_pid != source_in->owner_pid ||
                child_in->derived_from != source_in->handle || child_out->derived_from != source_out->handle) {
                result = process_error_denied; break;
            }
            result = 0;
        } else if (action == channel_action::enumerate) {
            if (second >= max_endpoints || !user_range_ok(third, sizeof(channel_info), true)) { break; }
            u64 ordinal = 0;
            result = thread_error_not_found;
            for (const auto& endpoint : endpoints) {
                if (!endpoint.used || !endpoint.generic_channel ||
                    (endpoint.sender_pid != active_process()->pid && endpoint.receiver_pid != active_process()->pid)) { continue; }
                if (ordinal++ != second) { continue; }
                const bool sender = endpoint.sender_pid == active_process()->pid;
                const channel_info info{channel_version, sizeof(channel_info), endpoint.handle,
                    sender ? channel_send : channel_receive,
                    sender ? endpoint.receiver_pid : endpoint.sender_pid, endpoint.owner_pid};
                copy_to_user(third, &info, sizeof(info)); result = 0; break;
            }
        } else if (action == channel_action::close) {
            if (third != 0) { break; }
            endpoint_record* endpoint = endpoint_for(second);
            if (endpoint == nullptr || !endpoint->generic_channel ||
                (endpoint->owner_pid != active_process()->pid && endpoint->sender_pid != active_process()->pid &&
                 endpoint->receiver_pid != active_process()->pid)) { result = process_error_denied; break; }
            close_channel(*endpoint); result = 0;
        } else if (action == channel_action::wait_many) {
            if (!user_range_ok(second, sizeof(channel_wait_many_request), false)) break;
            channel_wait_many_request request{};
            copy_from_user(&request, second, sizeof(request));
            if (request.version != channel_version || request.size != sizeof(request) || request.reserved != 0 ||
                request.count == 0 || request.count > channel_wait_many_max) break;
            u32 ready = 0;
            bool valid = true;
            for (u32 i = 0; i < request.count; ++i) {
                endpoint_record* endpoint = endpoint_for(request.handles[i]);
                if (endpoint == nullptr || !endpoint->generic_channel ||
                    (endpoint->sender_pid != active_process()->pid && endpoint->receiver_pid != active_process()->pid)) {
                    result = process_error_denied; valid = false; break;
                }
                for (u32 j = 0; j < i; ++j) if (request.handles[j] == request.handles[i]) valid = false;
                if (!valid) { result = process_error_invalid; break; }
                const bool sender = endpoint->sender_pid == active_process()->pid;
                if (sender ? !endpoint->pending : endpoint->pending) ready |= 1u << i;
            }
            if (!valid) break;
            if (ready != 0) { result = static_cast<i64>(ready); break; }
            if (third == 0) { result = process_error_would_block; break; }
            if (thread_deadline_reached(clock::monotonic_ns(), third)) { result = thread_error_timeout; break; }
            for (u32 i = 0; i < request.count; ++i) active_thread()->wait_channels[i] = request.handles[i];
            active_thread()->wait_channel_count = request.count;
            active_thread()->wait_kind = thread_wait_kind::channel_many;
            active_thread()->deadline_ns = third;
            arm_thread_wait(*active_thread());
            frame->result = 0; return schedule(frame);
        } else if (action == channel_action::wait) {
            endpoint_record* endpoint = endpoint_for(second);
            if (endpoint == nullptr || !endpoint->generic_channel ||
                (endpoint->sender_pid != active_process()->pid && endpoint->receiver_pid != active_process()->pid)) {
                result = process_error_denied; break;
            }
            const bool sender = endpoint->sender_pid == active_process()->pid;
            if (sender ? !endpoint->pending : endpoint->pending) { result = 0; break; }
            if (third == 0) { result = process_error_would_block; break; }
            if (thread_deadline_reached(clock::monotonic_ns(), third)) { result = thread_error_timeout; break; }
            active_thread()->wait_kind = sender ? thread_wait_kind::channel_write : thread_wait_kind::channel_read;
            active_thread()->wait_target = endpoint->handle;
            active_thread()->deadline_ns = third;
            arm_thread_wait(*active_thread());
            frame->result = 0; return schedule(frame);
        }
        break;
    }
    case sys_stream_lease: {
        if (first != 0 || (active_process()->stdio_mask & 1u) == 0 ||
            !active_process()->stdio[0].valid || !active_process()->stdio[0].console || active_process()->stdio[0].writable) {
            result = process_error_denied; break;
        }
        const auto action = static_cast<stream_lease_action>(second);
        if (action == stream_lease_action::claim) {
            if (third != 0) { break; }
            if (!active_process()->supervisor) { result = process_error_denied; break; }
            // User-mode UART and a non-kernel terminal cancellation policy
            // are prerequisites. Do not activate a lease with unsafe semantics.
            result = thread_error_unsupported;
        } else if (action == stream_lease_action::delegate) {
            if (!input_lease.active() || input_lease.holder() != active_process()->pid) {
                result = process_error_denied; break;
            }
            process_record* child = task_by_pid(third);
            if (child == nullptr || child->parent != active_process()->pid || completion_for(active_process()->pid, third) == nullptr ||
                child->state == task_state::dead || child->replacement_pending ||
                (child->stdio_mask & 1u) == 0 || !child->stdio[0].valid ||
                !child->stdio[0].console || child->stdio[0].writable) {
                result = process_error_denied; break;
            }
            result = input_lease.delegate(active_process()->pid, child->pid) ? 0 : process_error_state;
        } else if (action == stream_lease_action::reclaim) {
            if (third != 0) { break; }
            if (!input_lease.contains(active_process()->pid)) { result = process_error_denied; break; }
            result = input_lease.reclaim(active_process()->pid) ? 0 : process_error_state;
        } else if (action == stream_lease_action::query) {
            if (third != 0) { break; }
            result = input_lease.contains(active_process()->pid) ? static_cast<i64>(input_lease.holder()) : process_error_denied;
        } else { break; }
        break;
    }
    case sys_process_guard: {
        if (third != 0) { break; }
        const auto action = static_cast<process_guard_action>(first);
        if (action == process_guard_action::query) {
            if (!user_range_ok(second, sizeof(admission_guard), true)) { break; }
            copy_to_user(second, &admission_guard, sizeof(admission_guard)); result = 0; break;
        }
        if (!active_process()->supervisor) { result = process_error_denied; break; }
        if (second != 0) { break; }
        if (action == process_guard_action::begin) {
            if (admission_guard.owner_pid != 0) { result = process_error_busy; break; }
            bool busy = false;
            for (const auto& task : tasks) {
                if (task.state != task_state::free && task.state != task_state::dead &&
                    &task != active_process() && task.pid != files_pid
#if XOS_USER_CONSOLE
                    && task.pid != console_pid
#endif
                    ) { busy = true; }
            }
            if (busy) { result = process_error_busy; break; }
            admission_guard = {active_process()->pid, 0}; result = 0; break;
        }
        if (admission_guard.owner_pid != active_process()->pid) { result = process_error_state; break; }
        const process_record* worker = task_by_pid(admission_guard.worker_pid);
        if (worker != nullptr && worker->state != task_state::dead) { result = process_error_busy; break; }
        if (action == process_guard_action::end) { admission_guard = {}; result = 0; }
        else if (action == process_guard_action::rearm) { admission_guard.worker_pid = 0; result = 0; }
        break;
    }
    case sys_process_exec_prepare: {
        if (admission_guard.owner_pid != 0) { result = process_error_busy; break; }
        if (first != 0 || third > 11 ||
            (third != 0 && !user_range_ok(second, third, false))) { break; }
        result = replacement_caller_error();
        if (result != 0) { break; }
        if (owns_pager_endpoint(*active_process())) { result = process_error_busy; break; }
        // A single-threaded process can have only one replacement transaction.
        // This is not authority to reserve arbitrary child process slots.
        bool pending = false;
        for (const auto& task : tasks) {
            pending = pending || (task.parent == active_process()->pid && task.replacement_pending &&
                                   task.state != task_state::free && task.state != task_state::dead);
        }
        if (pending) { result = process_error_state; break; }
        char name[12] = "exec";
        if (third != 0) { copy_from_user(name, second, third); name[third] = '\0'; }
        process_record* stage = prepare_task(name);
        if (stage == nullptr) { result = process_error_resources; break; }
        stage->parent = active_process()->pid;
        stage->budget_mask = active_process()->budget_mask;
        stage->cancel_parent = active_process()->pid;
        stage->can_create = active_process()->can_create;
        stage->replacement_pending = true;
        stage->stdio_mask = 0;
        for (auto& route : stage->stdio) { route = stdio_route{}; }
        if (process_trace_enabled) {
            format::text("[process] event=exec_prepared pid="); format::decimal(active_process()->pid);
            format::text(" staging_pid="); format::decimal(stage->pid); format::text("\r\n");
        }
        result = static_cast<i64>(stage->pid);
        break;
    }
    case sys_process_exec_commit: {
        if (admission_guard.owner_pid != 0) { result = process_error_busy; break; }
        result = replacement_caller_error();
        if (result != 0) { break; }
        if (owns_pager_endpoint(*active_process())) { result = process_error_busy; break; }
        process_record* stage = owned_process(first);
        if (stage == nullptr) { result = process_error_denied; break; }
        if (stage->state != task_state::building || !stage->replacement_pending) {
            result = process_error_state; break;
        }
        // Validate the complete request while the original user mappings and
        // identity remain intact. Every fallible check precedes the first
        // state/queue mutation below.
        result = process_error_invalid;
        process_entry entry{};
        process_exec_channel_entry extended{};
        const bool preserve_channels = (third & exec_preserve_channels_flag) != 0;
        const u64 depth_mode = third & ~exec_preserve_channels_flag;
        if (preserve_channels) {
            if (!user_range_ok(second, sizeof(extended), false)) { break; }
            copy_from_user(&extended, second, sizeof(extended));
            if (extended.version != 1 || extended.size != sizeof(extended) ||
                extended.count == 0 || extended.count > exec_preserve_channels_max || extended.reserved != 0) break;
            bool channels_valid = true;
            for (u32 i = 0; i < extended.count; ++i) {
                endpoint_record* endpoint = endpoint_for(extended.channels[i]);
                if (endpoint == nullptr || !endpoint->generic_channel || endpoint->pending ||
                    (endpoint->sender_pid != active_process()->pid && endpoint->receiver_pid != active_process()->pid)) {
                    channels_valid = false; break;
                }
                bool duplicate = false;
                for (u32 j = 0; j < i; ++j) if (extended.channels[j] == extended.channels[i]) duplicate = true;
                if (duplicate) { channels_valid = false; break; }
            }
            if (!channels_valid) break;
            entry = extended.entry;
        } else {
            if (!user_range_ok(second, sizeof(entry), false)) { break; }
            copy_from_user(&entry, second, sizeof(entry));
        }
        if (!valid_process_entry(stage, entry)) { break; }
        u32 depth = active_process()->spawn_depth;
        if (depth_mode != 0) {
            if (depth_mode - 1 > process_max_spawn_depth || depth_mode - 1 >= active_process()->spawn_depth) {
                result = process_error_delegation; break;
            }
            depth = static_cast<u32>(depth_mode - 1);
        }
        endpoint_record* request = endpoint_for(active_process()->session_request_handle);
        endpoint_record* response = endpoint_for(active_process()->session_response_handle);
        if (!files_service_live() || request == nullptr || response == nullptr || request == response ||
            request->owner_pid != active_process()->pid || request->sender_pid != active_process()->pid ||
            request->receiver_pid != files_pid || request->session_response ||
            request->capacity != file_message_bytes ||
            response->owner_pid != active_process()->pid || response->receiver_pid != active_process()->pid ||
            response->sender_pid != files_pid || !response->session_response ||
            response->capacity != file_message_bytes || active_process()->send_handle != request->handle ||
            active_process()->recv_handle != response->handle) {
            result = process_error_state; break;
        }
        if (next_endpoint_handle > 0xfffffffeull || active_process()->image_generation == ~u64{0}) {
            result = process_error_resources; break;
        }
        if (!ipc_v1_revoke_grants(active_process()->pid)) {
            result = process_error_resources; break;
        }
        (void)ipc_v1_revoke_process(active_process()->pid);
        revoke_generic_ipc_process(active_process()->pid);
        device_revoke_process(active_process()->pid);
#if XOS_PC_RUNTIME
        release_pc_speaker(active_process());
        revoke_pc_speaker_controller(active_process());
        quarantine_com1(active_process());
#endif
        release_channels(active_process()->pid, extended.channels, preserve_channels ? extended.count : 0);
#if XOS_PC_RUNTIME
        display_release(active_process()->pid);
#endif
        const u64 old_space = active_process()->cr3;
        const u32 old_pages = active_process()->user_pages;
        const u32 old_demand_zero_resident = active_process()->demand_zero_resident;
        const u32 old_depth = active_process()->spawn_depth;
        const auto& staged_thread = main_thread(stage);
        // The new client starts a fresh request-ID sequence. Re-key the same
        // two session slots so a pending/late old-image reply cannot match it.
        // PID and files-service open descriptions survive; opaque IPC tokens
        // do not. No fallible step follows the first queue replacement.
        *request = endpoint_record{};
        request->used = true;
        request->handle = static_cast<u32>(next_endpoint_handle++);
        request->receiver_pid = files_pid;
        request->sender_pid = request->owner_pid = active_process()->pid;
        request->capacity = file_message_bytes;
        *response = endpoint_record{};
        response->used = true;
        response->handle = static_cast<u32>(next_endpoint_handle++);
        response->receiver_pid = response->owner_pid = active_process()->pid;
        response->sender_pid = files_pid;
        response->capacity = file_message_bytes;
        response->session_response = true;
        active_process()->send_handle = active_process()->session_request_handle = request->handle;
        active_process()->recv_handle = active_process()->session_response_handle = response->handle;
        active_process()->cr3 = stage->cr3;
        ++active_process()->image_generation;
        active_process()->ipc_v1_handle_capacity = ipc_v1_max_handles_per_process;
#if XOS_PC_RUNTIME
        active_process()->io_window_first = active_process()->io_window_length = 0;
        (void)set_user_io_permissions(0, 0, false);
#endif
        active_process()->user_pages = stage->user_pages;
        active_process()->demand_zero_resident = stage->demand_zero_resident;
        active_process()->entry = entry.entry;
        active_process()->initial_stack = entry.stack;
        active_process()->startup = entry.startup;
        active_process()->heap_break = process_heap_begin;
        active_process()->spawn_depth = depth;
        copy_name(active_process()->name, stage->name);
        active_thread()->thread_pointer = staged_thread.thread_pointer;
        active_thread()->stack_bottom = staged_thread.stack_bottom;
        active_thread()->stack_top = staged_thread.stack_top;
        active_thread()->tls_begin = staged_thread.tls_begin;
        active_thread()->tls_end = staged_thread.tls_end;
        active_thread()->entry = 0;
        active_thread()->argument = 0;
        active_thread()->initial_stack = 0;
        active_thread()->wait_kind = thread_wait_kind::none;
        active_thread()->wait_target = active_thread()->wait_buffer = 0;
        active_thread()->deadline_ns = active_thread()->wait_order = 0;
        active_thread()->kernel_rsp = reinterpret_cast<u64>(frame);
        copy_bytes(active_thread()->fpu_state, fpu_template, sizeof(fpu_template));
        *frame = interrupt_frame{};
        initial_frame(*frame, entry.entry, entry.stack, entry.startup);
        // The staging identity never runs and never receives the caller's
        // handles or children. It retires only the old image and its own spare
        // kernel stack; the caller keeps PID/TID, parent/completion, session
        // slots, stdio/pipe references, fork depth, and its active kernel stack.
        stage->cr3 = old_space;
        stage->user_pages = old_pages;
        stage->demand_zero_resident = old_demand_zero_resident;
        vm1_probe_regions[slot_index(tasks, stage)].swap(vm1_probe_regions[slot_index(tasks, active_process())]);
        load_address_space(active_process()->cr3);
        set_thread_pointer(active_thread()->thread_pointer);
        if (process_trace_enabled) {
            format::text("[process] event=exec_replaced old_pid="); format::decimal(active_process()->pid);
            format::text(" current_pid="); format::decimal(active_process()->pid);
            format::text(" target_pid="); format::decimal(active_process()->pid);
            format::text(" staging_pid="); format::decimal(stage->pid);
            format::text(" tid="); format::decimal(active_thread()->tid);
            format::text(" old_address_space="); format::hex(old_space);
            format::text(" address_space="); format::hex(active_process()->cr3);
            format::text(" file_session_rekeyed=1 old_spawn_depth="); format::decimal(old_depth);
            format::text(" spawn_depth="); format::decimal(active_process()->spawn_depth); format::text("\r\n");
        }
        destroy_task(stage);
        fpu_restore(active_thread()->fpu_state);
        // Return the replacement frame directly. Assigning the ordinary
        // syscall result or returning to the old user continuation is wrong.
        return frame;
    }
    case sys_process_fork_prepare:
        if (admission_guard.owner_pid != 0) { result = process_error_busy; break; }
        if (has_pager_role(*active_process())) { result = process_error_busy; break; }
        if (first == 0 && second == 0 && third == 0) {
            result = prepare_fork(frame);
            if(result==fork_async_result) { frame->result=0;return schedule(frame); }
        }
        break;
    case sys_process_fork_commit: {
        if (admission_guard.owner_pid != 0) { result = process_error_busy; break; }
        if (has_pager_role(*active_process())) { result = process_error_busy; break; }
        if (second != 0 || third != 0) { break; }
        process_record* child = owned_process(first);
        if (child == nullptr) { result = process_error_denied; break; }
        if (!fork_admission_open(*active_process()) || child->state != task_state::building || !child->fork_pending ||
            child->fork_source != active_process()->pid || !child->fork_files_ack) {
            result = process_error_state; break;
        }
        child->fork_pending = false;
        child->state = task_state::ready;
        if (child->completion_slot != 0) completions[child->completion_slot - 1].published = true;
        if (process_trace_enabled) {
            format::text("[process] event=fork_committed pid="); format::decimal(child->pid);
            format::text(" parent="); format::decimal(child->parent); format::text("\r\n");
        }
        result = 0; break;
    }
    case sys_process_fork_files: {
        if (admission_guard.owner_pid != 0) { result = process_error_busy; break; }
        if (active_process() == nullptr || !active_process()->block_access || active_process()->pid != files_pid) {
            result = process_error_denied; break;
        }
        if (third > 1) { break; }
        process_record* child = task_by_pid(first);
        process_record* source = task_by_pid(second);
        if (child == nullptr || source == nullptr || source->closing ||
            source->state == task_state::building || source->state == task_state::dead ||
            has_pager_role(*source) ||
            child->state != task_state::building || !child->fork_pending ||
            child->fork_source != second || child->parent != second) {
            result = process_error_denied; break;
        }
        if (third == 1) {
#if XOS_COW1_PROBE
            if (source->cow1_probe_enabled && source->cow1_probe_fail_files_ack) {
                source->cow1_probe_fail_files_ack=false;
                format::text("[cow1-probe] fork_files_ack=injected_failure\r\n");
                result=process_error_resources; break;
            }
#endif
            child->fork_files_ack = true;
        }
        result = 0; break;
    }
    case sys_boot_payload: {
        if (active_process() == nullptr || !active_process()->supervisor) {
            result = process_error_denied;
            break;
        }
        if (second == 0 && third == 0) {
            result = static_cast<i64>(boot_payload_size);
            break;
        }
        if (first > boot_payload_size) {
            result = process_error_invalid;
            break;
        }
        u64 length = third;
        if (length > boot_payload_size - first) { length = boot_payload_size - first; }
        if (!user_range_ok(second, length, true)) { break; }
        copy_to_user(second, boot_payload + first, length);
        result = static_cast<i64>(length);
        break;
    }
    case sys_debug_trace:
        if (active_process() == nullptr || !active_process()->supervisor) {
            result = process_error_denied;
            break;
        }
        if (first > 1 || second != 0 || third != 0) {
            result = process_error_invalid;
            break;
        }
        process_trace_enabled = first != 0;
        result = 0;
        break;
    case sys_handle_write: {
        const u64 handle = first & ~pipe_write_atomic_flag;
        if (handle > 2 || handle == 0) { result = process_error_denied; break; }
        result = stdio_write(active_process(), static_cast<u32>(handle), second, third,
                             (first & pipe_write_atomic_flag) != 0);
        break;
    }
    case sys_handle_read: {
        if (first != 0) { result = process_error_denied; break; }
        if (active_process()->stdio[0].valid && active_process()->stdio[0].console &&
            cancel_foreground() && active_process()->state == task_state::dead) { return schedule(frame); }
        result = stdio_read(active_process(), 0, second, third, true);
        break;
    }
    case sys_handle_close:
        if (first > 2 || (active_process()->stdio_mask & (1u << first)) == 0) {
            result = process_error_denied;
        } else {
            if (first == 0 && active_process()->stdio[0].console) {
                (void)input_lease.remove(active_process()->pid);
            }
            active_process()->stdio_mask &= ~(1u << first);
            stdio_route_release(active_process(), active_process()->stdio[first]);
            result = 0;
        }
        break;
    case sys_image_info:
    case sys_image_read: {
        if (!active_process()->supervisor) { result = process_error_denied; break; }
        constexpr u64 count = sizeof(user_images::catalog) / sizeof(user_images::catalog[0]);
        if (first == 0 || first > count) { result = process_error_denied; break; }
        const auto& image = user_images::catalog[first - 1];
        if (frame->result == sys_image_info) {
            if (!user_range_ok(second, sizeof(image_info), true)) { break; }
            image_info info{};
            info.size = image.size;
            for (u32 i = 0; i + 1 < sizeof(info.name) && image.name[i] != '\0'; ++i) {
                info.name[i] = image.name[i];
            }
            copy_to_user(second, &info, sizeof(info)); result = 0;
        } else {
            if (!user_range_ok(second, sizeof(image_read_request), false)) { break; }
            image_read_request request{};
            copy_from_user(&request, second, sizeof(request));
            if (request.offset > image.size || request.length > 131072) { break; }
            const u64 length = request.length < image.size - request.offset ? request.length : image.size - request.offset;
            if (!user_range_ok(request.destination, length, true)) { break; }
            copy_to_user(request.destination, image.bytes + request.offset, length);
            result = static_cast<i64>(length);
        }
        break;
    }
    case sys_process_create: {
        if (admission_guard.owner_pid != 0 &&
            (active_process()->pid != admission_guard.owner_pid || admission_guard.worker_pid != 0)) {
            result = process_error_busy; break;
        }
        if (!active_process()->supervisor && active_process()->spawn_depth == 0 && !active_process()->can_create) {
            result = process_error_denied; break;
        }
        if (first > 7 || (first & ~u64{active_process()->stdio_mask}) != 0 || third > 11 ||
            (third != 0 && !user_range_ok(second, third, false))) { break; }
        if (!files_service_live()) { result = process_error_resources; break; }
        completion_record* slot = nullptr;
        slot = free_completion();
        if (slot == nullptr) { result = process_error_resources; break; }
        if (!budget_admit(*active_process(), {1, 0, 1, 0, 0, 0})) { result = process_error_resources; break; }
        char name[12] = "elf";
        if (third != 0) { copy_from_user(name, second, third); name[third] = '\0'; }
        process_record* task = prepare_task(name);
        if (task == nullptr) { result = process_error_resources; break; }
        task->parent = active_process()->pid;
        task->budget_mask = active_process()->budget_mask;
        task->cancel_parent = active_process()->pid;
        if (!inherit_stdio(task, active_process(), static_cast<u32>(first))) {
            destroy_task(task); result = process_error_state; break;
        }
        {
            u32 free_count = 0;
            for (const auto& endpoint : endpoints) { if (!endpoint.used) { ++free_count; } }
            if (free_count < 2) {
                destroy_task(task); result = process_error_resources; break;
            }
            task->session_request_handle = endpoint_attach(files_pid, task->pid, task->pid,
                file_message_bytes);
            task->session_response_handle = endpoint_attach(task->pid, files_pid, task->pid,
                file_message_bytes, true);
            if (task->session_request_handle == 0 || task->session_response_handle == 0) {
                destroy_task(task); result = process_error_resources; break;
            }
            task->send_handle = task->session_request_handle;
            task->recv_handle = task->session_response_handle;
        }
        *slot = completion_record{};
        slot->used = true; slot->parent = active_process()->pid; slot->status.pid = task->pid;
        task->completion_slot = slot_index(completions, slot) + 1;
        if (admission_guard.owner_pid != 0) { admission_guard.worker_pid = task->pid; }
        result = static_cast<i64>(task->pid);
        break;
    }
    case sys_process_grant: {
        if (admission_guard.owner_pid != 0) { result = process_error_denied; break; }
        if (!active_process()->supervisor) { result = process_error_denied; break; }
        if (second > 1) { break; }
        process_record* task = owned_process(first);
        if (task == nullptr) { result = process_error_denied; break; }
        if (task->state != task_state::building || task->replacement_pending || domains.target(task->pid)) {
            result = process_error_state; break;
        }
        task->spawn_depth = second != 0 ? 1 : 0;
        task->can_create = second != 0;
        result = 0;
        break;
    }
    case sys_process_delegate: {
        if (admission_guard.owner_pid != 0) { result = process_error_denied; break; }
        if (active_process() == nullptr || second > process_max_spawn_depth) {
            result = process_error_invalid; break;
        }
        if (!active_process()->supervisor && (active_process()->spawn_depth < 2 || second >= active_process()->spawn_depth)) {
            result = process_error_delegation; break;
        }
        process_record* task = owned_process(first);
        if (task == nullptr) { result = process_error_delegation; break; }
        if (task->state != task_state::building || task->replacement_pending || domains.target(task->pid)) {
            result = process_error_state; break;
        }
        task->spawn_depth = static_cast<u32>(second);
        task->can_create = second != 0;
        result = 0;
        break;
    }
    case sys_process_authority: {
        // SL1: identity-carried create authority on a building child (or query).
        // mode 0 clear, 1 set, 2 copy from caller, 3 query (result = 0/1).
        if (admission_guard.owner_pid != 0) { result = process_error_denied; break; }
        const auto mode = static_cast<process_authority_mode>(second);
        if (second > static_cast<u64>(process_authority_mode::budget_query)) {
            result = process_error_invalid; break;
        }
        process_record* task = nullptr;
        if (first == active_process()->pid) {
            task = active_process();  // self-query
        } else {
            task = owned_process(first);
        }
        if (task == nullptr) { result = process_error_denied; break; }
        const bool is_parent = task->parent == active_process()->pid;
        if (mode == process_authority_mode::budget_set) {
            if (domains.process_child(task->pid)) { result = process_error_state; break; }
            result = budget_set(*task, third); break;
        }
        if (mode == process_authority_mode::budget_query) {
            result = budget_query(*task, third); break;
        }
        if (mode == process_authority_mode::query) {
            // Self, parent, or supervisor may query.
            if (task != active_process() && !is_parent && !active_process()->supervisor) {
                result = process_error_denied; break;
            }
            result = task->can_create ? 1 : 0;
            break;
        }
        if (task->state != task_state::building || task->replacement_pending || domains.target(task->pid)) {
            result = process_error_state; break;
        }
        if (!active_process()->supervisor && !is_parent) {
            result = process_error_denied; break;
        }
        if (mode == process_authority_mode::clear) {
            // Full reduction: drop new-track authority and legacy depth so the
            // child cannot create through either track (shell_launch §3).
            task->can_create = false;
            task->spawn_depth = 0;
            result = 0;
            break;
        }
        // set / copy_from_caller: caller must already hold create authority.
        if (!active_process()->supervisor && !active_process()->can_create) {
            result = process_error_denied; break;
        }
        task->can_create = true;
        result = 0;
        break;
    }
    case sys_process_tls: {
        if (third == static_cast<u64>(process_tls_mode::current_thread)) {
            if (first != active_process()->pid) { result = process_error_denied; break; }
            if (active_process()->closing || active_thread()->leaving) { result = process_error_state; break; }
            const bool image_or_heap = second >= process_user_begin && second <= process_user_end - 16;
            const bool anonymous = second >= vm_arena_begin && second <= vm_arena_end - 16;
            const u64 worker_end = active_process()->thread_arena_base + u64{active_process()->thread_limit} * thread_slot_bytes;
            const bool worker = active_process()->threads_enabled && second >= active_process()->thread_arena_base &&
                                second <= worker_end - 16;
            if ((!image_or_heap && !anonymous && !worker) || second % 16 != 0 ||
                !user_range_ok(second, 16, true)) { break; }
            // Keep the scheduler's saved pointer and active CPU register in sync.
            // The runtime owns the TCB layout and its storage lifetime.
            active_thread()->thread_pointer = second;
            set_thread_pointer(second);
            result = 0;
            break;
        }
        if (third != static_cast<u64>(process_tls_mode::building_child)) { break; }
        process_record* task = owned_process(first);
        if (task == nullptr) { result = process_error_denied; break; }
        if (task->state != task_state::building) { result = process_error_state; break; }
        if (domains.process_child(task->pid)) { result = process_error_state; break; }
        if (second < process_tls_begin || second > process_tls_end - 16 || second % 16 != 0 ||
            !space_range_ok(task->cr3, second, 16, true)) { break; }
        main_thread(task).thread_pointer = second;
        result = 0;
        break;
    }
    case sys_heap_break:
        result = set_heap_break(first);
        break;
    case sys_process_cancel: {
        if (second != 0 || third != 0) { break; }
        process_record* task = owned_process(first);
        if (task == nullptr) { result = process_error_denied; break; }
        if (task->state == task_state::building) { result = process_error_state; break; }
        finish_task(task, process_outcome::killed, -9);
        destroy_task(task);
        result = 0; break;
    }
    case sys_process_foreground: {
        if (second > 1 || third != 0 || !user_range_ok(first, sizeof(process_foreground), false)) { break; }
        process_foreground request{};
        copy_from_user(&request, first, sizeof(request));
        if (request.version != 1 || request.size != sizeof(request) || request.reserved != 0 ||
            request.count > process_pipeline_max || (second == 0 && request.count != 0)) { break; }
        bool valid = true;
        for (u32 i = 0; i < process_pipeline_max; ++i) {
            if (i >= request.count) { valid = valid && request.pids[i] == 0; continue; }
            valid = valid && completion_for(active_process()->pid, request.pids[i]) != nullptr;
            for (u32 j = 0; j < i; ++j) { valid = valid && request.pids[j] != request.pids[i]; }
        }
        if (!valid) { result = process_error_denied; break; }
        if (second == 1 && active_process()->foreground_active && active_process()->foreground_cancelled) {
            result = process_error_state; break;
        }
        active_process()->foreground = request;
        active_process()->foreground_active = second == 1;
        active_process()->foreground_cancelled = false;
        result = 0; break;
    }
    case sys_pipe_wait: {
        const bool query = second == pipe_wait_query_mode;
        if (!query && second > process_pipe_bytes) { result = process_error_invalid; break; }
        u32 pipe_index = process_max_pipes;
        bool writable = false;
        if (first < 3) {
            if ((active_process()->stdio_mask & (1u << first)) == 0 ||
                !active_process()->stdio[first].valid) { result = process_error_denied; break; }
            const auto& route = active_process()->stdio[first];
            if (route.console) {
                if (query) { result = process_error_invalid; break; }
                if (input_lease.active() && input_lease.holder() != active_process()->pid) {
                    result = process_error_denied; break;
                }
                result = second != 0 && !route.writable
                    ? process_error_invalid : process_error_would_block;
                break;
            }
            pipe_index = route.pipe_index;
            writable = route.writable;
        } else {
            const pipe_reference* reference = pipe_reference_for(active_process(), first);
            if (reference == nullptr) { result = process_error_denied; break; }
            pipe_index = reference->pipe_index;
            writable = reference->writable;
        }
        if (pipe_index >= process_max_pipes || pipes.get(pipe_index) == nullptr || !pipes[pipe_index].used) {
            result = process_error_invalid; break;
        }
        if (query) {
            // Ownership is checked before touching the caller's output. COW
            // preparation can fail; never publish a partial or borrowed view.
            if (!user_range_ok(third, sizeof(pipe_status_snapshot), false) ||
                !user_range_ok(third, sizeof(pipe_status_snapshot), true)) {
                result = process_error_invalid; break;
            }
            pipe_status_snapshot request{};
            copy_from_user(&request, third, sizeof(request));
            if (request.version != pipe_status_version || request.size != sizeof(request) ||
                request.readable || request.writable || request.flags || request.reserved || request.reserved2) {
                result = process_error_invalid; break;
            }
            // syscalls run in one non-preemptible critical section. Read the
            // live pipe only after output validation, without consuming bytes.
            const auto& pipe = pipes[pipe_index];
            request.flags = writable ? pipe_status_write_end : pipe_status_read_end;
            if (writable) {
                request.writable = process_pipe_bytes - pipe.length;
                if (pipe.reader_references == 0) request.flags |= pipe_status_peer_closed;
            } else {
                request.readable = pipe.length;
                if (pipe.writer_references == 0) request.flags |= pipe_status_peer_closed;
            }
            copy_to_user(third, &request, sizeof(request));
            result = 0; break;
        }
        if (!writable && second != 0) { result = process_error_invalid; break; }
        const auto& pipe = pipes[pipe_index];
        const bool ready = writable
            ? pipe.reader_references == 0 || process_pipe_bytes - pipe.length >= (second == 0 ? 1 : second)
            : pipe.writer_references == 0 || pipe.length != 0;
        if (ready) { result = 0; break; }
        if (third != 0 && thread_deadline_reached(clock::monotonic_ns(), third)) {
            result = thread_error_timeout; break;
        }
        // Check and sleep in one non-preemptible kernel critical section.
        // A subsequent read/write rechecks the pipe and its own user buffer.
        active_thread()->wait_kind = writable ? thread_wait_kind::pipe_write : thread_wait_kind::pipe_read;
        active_thread()->wait_target = pipe_index;
        active_thread()->deadline_ns = third == 0 ? thread_deadline_infinite : third;
        arm_thread_wait(*active_thread());
        frame->result = 0;
        return schedule(frame);
    }
    case sys_pipe_create: {
        if (!user_range_ok(first, sizeof(pipe_handles), true)) { break; }
        if (next_pipe_token + 1 > 0xffffffffull ||
            active_process()->pipe_reference_count > process_max_pipe_refs - 2 ||
            !budget_admit(*active_process(), {0, 0, 0, 0, 0, 1})) {
            result = process_error_resources; break;
        }
        u32 pipe_index = process_max_pipes;
        for (u32 i = 0; i < process_max_pipes; ++i) {
            if (pipes.get(i) == nullptr) { pipe_index = i; break; }
        }
        pipe_reference* first_reference = nullptr;
        pipe_reference* second_reference = nullptr;
        for (auto& reference : active_process()->pipe_references) {
            if (reference.used) { continue; }
            if (first_reference == nullptr) { first_reference = &reference; }
            else { second_reference = &reference; break; }
        }
        if (pipe_index == process_max_pipes || first_reference == nullptr || second_reference == nullptr ||
            !pipes.ensure(pipe_index)) {
            result = process_error_resources; break;
        }
        const u32 read_token = static_cast<u32>(next_pipe_token++);
        const u32 write_token = static_cast<u32>(next_pipe_token++);
        pipes[pipe_index] = pipe_object{};
        pipes[pipe_index].used = true;
        pipes[pipe_index].owner_pid = active_process()->pid;
        pipes[pipe_index].budget_mask = active_process()->budget_mask;
        pipes[pipe_index].references = 2;
        pipes[pipe_index].reader_references = 1;
        pipes[pipe_index].writer_references = 1;
        *first_reference = {true, read_token, static_cast<u8>(pipe_index), false};
        *second_reference = {true, write_token, static_cast<u8>(pipe_index), true};
        active_process()->pipe_reference_count += 2;
        const pipe_handles handles{read_token, write_token};
        copy_to_user(first, &handles, sizeof(handles));
        result = 0;
        break;
    }
    case sys_pipe_read:
    case sys_pipe_write: {
        const bool atomic = frame->result == sys_pipe_write && (first & pipe_write_atomic_flag) != 0;
        pipe_reference* reference = pipe_reference_for(active_process(), atomic ? first & ~pipe_write_atomic_flag : first);
        if (reference == nullptr ||
            (frame->result == sys_pipe_read && reference->writable) ||
            (frame->result == sys_pipe_write && !reference->writable)) {
            result = process_error_denied; break;
        }
        result = frame->result == sys_pipe_read
            ? pipe_read_from(reference->pipe_index, second, third)
            : pipe_write_to(reference->pipe_index, second, third, atomic);
        break;
    }
    case sys_pipe_close: {
        pipe_reference* reference = pipe_reference_for(active_process(), first);
        if (reference == nullptr) { result = process_error_invalid; break; }
        pipe_reference_close(active_process(), reference);
        result = 0;
        break;
    }
    case sys_process_stdio: {
        if (second == process_pipe_transfer_mode) {
            process_record* child = owned_process(first);
            if (child == nullptr) { result = process_error_denied; break; }
            if (child->state != task_state::building || child->replacement_pending || child->fork_pending ||
                domains.process_child(child->pid)) {
                result = process_error_state; break;
            }
            if (!user_range_ok(third, sizeof(process_pipe_transfer), false)) { break; }
            process_pipe_transfer request{};
            copy_from_user(&request, third, sizeof(request));
            if (request.version != 1 || request.size != sizeof(request) || request.reserved != 0 ||
                request.count == 0 || request.count > process_max_pipe_refs) { break; }
            const pipe_reference* sources[process_max_pipe_refs]{};
            pipe_reference* destinations[process_max_pipe_refs]{};
            result = 0;
            for (u32 index = 0; index < process_max_pipe_refs; ++index) {
                const auto& entry = request.entries[index];
                if (entry.target != 0 || (index >= request.count && entry.source != 0)) {
                    result = process_error_invalid; break;
                }
                if (index >= request.count) continue;
                for (u32 prior = 0; prior < index; ++prior) {
                    if (request.entries[prior].source == entry.source) result = process_error_invalid;
                }
                if (result != 0) break;
                sources[index] = pipe_reference_for(active_process(), entry.source);
                if (sources[index] == nullptr) { result = process_error_denied; break; }
                if (pipe_reference_for(child, entry.source) != nullptr) {
                    result = process_error_state; break;
                }
                if (sources[index]->pipe_index >= process_max_pipes ||
                    pipes.get(sources[index]->pipe_index) == nullptr || !pipes[sources[index]->pipe_index].used) { result = process_error_state; break; }
            }
            if (result != 0) break;
            if (child->pipe_reference_count > process_max_pipe_refs - request.count) {
                result = process_error_resources; break;
            }
            u32 available = 0;
            for (auto& reference : child->pipe_references) {
                if (!reference.used && available < request.count) destinations[available++] = &reference;
            }
            if (available != request.count) { result = process_error_resources; break; }
            // All authority/capacity checks and fallible COW output preparation
            // precede mutation. The current syscall section cannot be preempted.
            if (!user_range_ok(third, sizeof(request), true)) { result = process_error_invalid; break; }
            commit_user_output();
            for (u32 index = 0; index < request.count; ++index) {
                const auto& source = *sources[index];
                *destinations[index] = source;
                pipe_retain(source.pipe_index, source.writable);
                ++child->pipe_reference_count;
                request.entries[index].target = source.token;
            }
            // Existing object owner/budget_mask stays charged until its last
            // reference. Copying a reference does not create another object.
            copy_to_user(third, &request, sizeof(request));
            result = 0;
            break;
        }
        // PID zero is a read-only query of this process's fixed kernel route.
        if (first == 0) {
            if (second > 2 || third != 0) { break; }
            const auto& route = active_process()->stdio[second];
            result = (active_process()->stdio_mask & (1u << second)) && route.valid
                ? (route.console ? 1 : 0) : process_error_denied;
            break;
        }
        if (second >= 3) { break; }
        process_record* child = owned_process(first);
        if (child == nullptr) { result = process_error_denied; break; }
        if (child->state != task_state::building || child->replacement_pending || domains.process_child(child->pid)) {
            result = process_error_state; break;
        }
        auto& destination = child->stdio[second];
        stdio_route replacement{};
        const bool target_writable = second != 0;
        if (third == process_stdio_close) {
            if (second == 0 && destination.valid && destination.console &&
                input_lease.contains(child->pid)) { (void)input_lease.remove(child->pid); }
            child->stdio_mask &= ~(1u << second);
            stdio_route_release(child, destination);
            result = 0;
            break;
        }
        const bool can_route_pipe = child->pipe_reference_count < process_max_pipe_refs ||
                                    (destination.valid && !destination.console);
        if (third <= 2) {
            const u32 source_fd = static_cast<u32>(third);
            const auto& source = active_process()->stdio[source_fd];
            if ((active_process()->stdio_mask & (1u << source_fd)) == 0 ||
                !source.valid || source.writable != target_writable ||
                (!source.console && !can_route_pipe)) {
                result = process_error_denied; break;
            }
            replacement = source;
        } else {
            pipe_reference* reference = pipe_reference_for(active_process(), third);
            if (reference == nullptr || reference->writable != target_writable) {
                result = process_error_denied; break;
            }
            if (!can_route_pipe) {
                result = process_error_resources; break;
            }
            replacement = {true, false, reference->writable, reference->pipe_index};
        }
        // Retain first so rebinding the same pipe keeps it live. Charge only
        // after retiring the old route, so replacement needs no extra slot.
        if (!replacement.console) pipe_retain(replacement.pipe_index, replacement.writable);
        if (second == 0 && destination.valid && destination.console && !replacement.console &&
            input_lease.contains(child->pid)) { (void)input_lease.remove(child->pid); }
        stdio_route_release(child, destination);
        destination = replacement;
        if (!replacement.console) ++child->pipe_reference_count;
        child->stdio_mask |= 1u << second;
        result = 0;
        break;
    }
    case sys_file_session: {
        if (active_process() == nullptr || !active_process()->block_access || active_process()->pid != files_pid) {
            result = process_error_denied; break;
        }
        if (first >= file_session_count ||
            !user_range_ok(second, sizeof(file_session_info), true)) { break; }
        file_session_info info{};
        const auto* found = tasks.get(static_cast<u32>(first));
        if (!found) { copy_to_user(second, &info, sizeof(info)); result = 0; break; }
        const process_record& client = *found;
        if (client.state != task_state::free && client.state != task_state::dead &&
            client.session_request_handle != 0 && client.session_response_handle != 0) {
            info.pid = client.pid;
            info.parent_pid = client.parent;
            info.request_handle = client.session_request_handle;
            info.response_handle = client.session_response_handle;
        }
        copy_to_user(second, &info, sizeof(info));
        result = 0;
        break;
    }
    case sys_process_map: {
        process_record* task = owned_process(first);
        if (task == nullptr) { result = process_error_denied; break; }
        if (task->state != task_state::building) { result = process_error_state; break; }
        if (domains.process_child(task->pid)) { result = process_error_state; break; }
        if (!user_range_ok(second, sizeof(process_page), false)) { break; }
        process_page page{}; copy_from_user(&page, second, sizeof(page));
        const bool stack_or_startup = page.address >= process_stack_bottom &&
                                      page.address < process_user_end;
        const bool image_page = page.address >= process_user_begin &&
                                page.address < process_stack_guard;
        if ((!image_page && !stack_or_startup) ||
            (page.address >= process_heap_begin && page.address < process_heap_end) ||
            page.address % page_size != 0 || page.length > page_size ||
            (page.permissions & ~u32{7}) != 0 || (page.permissions & map_read) == 0 ||
            (page.permissions & 3) == 3 || !user_range_ok(page.source, page.length, false)) { break; }
        if (stack_or_startup && page.permissions != (map_read | map_write)) { break; }
        if (task->user_pages == process_max_pages) { result = process_error_resources; break; }
        const page_permissions permissions{(page.permissions & 2) != 0, (page.permissions & 1) != 0, true};
        result = add_user_page(task, page.address, reinterpret_cast<const u8*>(page.source), page.length,
                               0, permissions, vma::kind::image, 0, true) ? 0 : process_error_resources;
        break;
    }
    case sys_process_start: {
        process_record* task = owned_process(first);
        if (task == nullptr) { result = process_error_denied; break; }
        if (auto* binding = domains.target(first); binding && (!binding->confirmed || binding->process_child)) { result=process_error_state; break; }
        // A copied continuation must use fork_commit after authenticated files
        // cloning; the ordinary ELF start API cannot bypass that barrier.
        if (task->state != task_state::building || task->fork_pending || task->replacement_pending) {
            result = process_error_state; break;
        }
        if (!user_range_ok(second, sizeof(process_entry), false)) { break; }
        process_entry entry{}; copy_from_user(&entry, second, sizeof(entry));
        if (!valid_process_entry(task, entry)) { break; }
        task->entry = entry.entry; task->initial_stack = entry.stack; task->startup = entry.startup;
        task->state = task_state::fresh;
#if !XOS_PC_RUNTIME
        place_fresh(main_thread(task));
#endif
        if (task->completion_slot != 0) completions[task->completion_slot - 1].published = true;
        if (process_trace_enabled) {
            format::text("[process] event=started pid="); format::decimal(task->pid);
            format::text(" parent="); format::decimal(task->parent); format::text("\r\n");
            format::text("[process] pid="); format::decimal(task->pid);
            format::text(" address_space="); format::hex(task->cr3); format::text("\r\n");
        }
        result = 0;
        break;
    }
    case sys_process_abort: {
        process_record* task = owned_process(first);
        if (task == nullptr) { result = process_error_denied; break; }
        if (task->state != task_state::building) { result = process_error_state; break; }
        if (task->completion_slot != 0) { completions[task->completion_slot - 1] = completion_record{}; }
        destroy_task(task); result = 0;
        break;
    }
    case sys_process_wait: {
        if ((third & ~(process_wait_nonblocking | process_wait_any)) != 0 ||
            ((third & process_wait_any) != 0 && first != 0)) { break; }
        if (!user_range_ok(second, sizeof(process_status), true)) { break; }
        const bool any = (third & process_wait_any) != 0;
        bool has_children = false;
        completion_record* item = any ? next_process_completion(active_process()->pid, has_children)
            : completion_for(active_process()->pid, first);
        if (item == nullptr && (!any || !has_children)) { result = process_error_denied; break; }
        if ((item == nullptr || !item->ready) && (third & process_wait_nonblocking) != 0) {
            result = process_error_would_block; break;
        }
        // A woken waiter still owns the completion until deliver_wait copies it.
        if (!any && process_completion_claimed(active_process()->pid, first)) {
            result = thread_error_busy; break;
        }
        if (item != nullptr && item->ready) {
            copy_to_user(second, &item->status, sizeof(process_status));
            active_process()->child_cpu.include(item->cpu);
            *item = completion_record{}; result = 0;
            wake_process_waiters(active_process()->pid);
        } else {
            if (!any) {
                process_record* child = owned_process(first);
                if (child == nullptr || child->state == task_state::building) { result = process_error_state; break; }
            }
            if (!active_thread()->user_pin.set(second, sizeof(process_status))) { result = thread_error_busy; break; }
            commit_user_output();
            active_thread()->wait_target = any ? 0 : first; active_thread()->wait_buffer = second;
            active_thread()->wait_kind = thread_wait_kind::process;
            arm_thread_wait(*active_thread()); frame->result = 0;
            if (process_trace_enabled) {
                format::text("[process] event=wait_blocked parent="); format::decimal(active_process()->pid);
                format::text(" child="); format::decimal(first); format::text("\r\n");
            }
            return schedule(frame);
        }
        break;
    }
    case sys_process_stats: {
        if (second == process_stats_limits) {
            // Read only the request header; the remaining fields are output.
            // In particular, a caller cannot select another process by PID.
            thread_header header{};
            if (third || !user_range_ok(first, sizeof(header), false)) break;
            copy_from_user(&header, first, sizeof(header));
            if (header.version != XOS_RESOURCE_LIMITS_VERSION ||
                header.size != sizeof(resource_limits) || header.reserved ||
                !user_range_ok(first, sizeof(resource_limits), true)) break;
            resource_limits status{};
            status.version = XOS_RESOURCE_LIMITS_VERSION;
            status.size = sizeof(status);
            status.processes = process_capacity;
            status.system_threads = system_thread_capacity;
            status.completions = completion_capacity;
            status.process_threads = active_process()->threads_enabled ? active_process()->thread_limit : 1;
            status.process_pages = process_max_pages;
            status.owned_pages = active_process()->user_pages;
            for (const auto& thread : threads)
                if (thread.process == active_process() && thread.state != thread_state::free) ++status.owned_threads;
            if (active_process()->threads_enabled) status.flags |= XOS_RESOURCE_THREADS_ENABLED;
            if (active_process()->threads_prepared) status.flags |= XOS_RESOURCE_THREADS_FIXED;
            if (active_process()->closing) status.flags |= XOS_RESOURCE_CLOSING;
            if (active_process()->threads_enabled && active_process()->thread_arena_base == thread_extended_arena_begin)
                status.flags |= XOS_RESOURCE_EXTENDED_THREADS;
            status.pid = active_process()->pid;
            status.image_generation = active_process()->image_generation;
            copy_to_user(first, &status, sizeof(status)); result = 0;
            break;
        }
        if (second != 0) break;
        if (!active_process()->supervisor) { result = process_error_denied; break; }
        if (!user_range_ok(first, sizeof(process_stats), true)) { break; }
        process_stats status{memory_status().free_pages, task_total, 0, 0};
        for (const auto& item : completions) { if (item.used) { ++status.completions; } }
        copy_to_user(first, &status, sizeof(status)); result = 0;
        break;
    }
    case sys_ipc_handles: {
        if (!user_range_ok(first, 2 * sizeof(u32), true)) { break; }
        u32 values[2] = {active_process()->send_handle, active_process()->recv_handle};
        copy_to_user(first, values, sizeof(values)); result = 0;
        break;
    }
    case sys_ipc_endpoint: {
        const auto action = static_cast<ipc_endpoint_action>(first);
        if (action == ipc_endpoint_action::query_peer_budget) {
            result = query_ipc_peer_budget(second, third);
            break;
        }
        if (action == ipc_endpoint_action::create) {
            process_record* peer = task_by_pid(second == 0 ? active_process()->parent : second);
            if (peer == nullptr || peer == active_process() || peer->state == task_state::building ||
                peer->state == task_state::dead || peer->closing ||
                !user_range_ok(third, sizeof(ipc_channel), true)) {
                result = process_error_invalid; break;
            }
            ipc_channel channel{}, peer_channel{};
            if (!create_generic_channel(active_process()->pid, peer->pid, active_process()->pid,
                                        channel, peer_channel)) {
                result = process_error_resources; break;
            }
            (void)peer_channel;
            copy_to_user(third, &channel, sizeof(channel));
            result = 0;
            break;
        }
        if (action == ipc_endpoint_action::revoke && third == 0) {
            auto* endpoint = endpoint_for(second);
            if (endpoint == nullptr || !endpoint->generic || endpoint->owner_pid != active_process()->pid) {
                result = process_error_denied; break;
            }
            revoke_ipc_channel(endpoint->channel_id, pipe_error_broken);
            result = 0;
            break;
        }
        if (action == ipc_endpoint_action::close && third == 0) {
            auto* endpoint = endpoint_for(second);
            if (endpoint == nullptr || !endpoint->generic ||
                (endpoint->sender_pid != active_process()->pid && endpoint->receiver_pid != active_process()->pid)) {
                result = process_error_denied; break;
            }
            revoke_ipc_channel(endpoint->channel_id, pipe_error_broken);
            result = 0;
            break;
        }
        if (action == ipc_endpoint_action::query_peer &&
            user_range_ok(third, sizeof(u64), true)) {
            const auto* endpoint = endpoint_for(second);
            if (endpoint == nullptr || !endpoint->generic) { result = process_error_denied; break; }
            u64 peer = 0;
            if (endpoint->sender_pid == active_process()->pid) peer = endpoint->receiver_pid;
            else if (endpoint->receiver_pid == active_process()->pid) peer = endpoint->sender_pid;
            else { result = process_error_denied; break; }
            copy_to_user(third, &peer, sizeof(peer));
            result = 0;
            break;
        }
        break;
    }
    case sys_ipc_wait: {
        const auto mode = static_cast<ipc_wait_mode>(second);
        const bool file_reply = mode == ipc_wait_mode::file_reply_until;
        const bool generic_deadline = mode == ipc_wait_mode::receive_until || mode == ipc_wait_mode::send_until;
        if (file_reply ? third == 0 : (!generic_deadline && (third != 0 || mode > ipc_wait_mode::try_send))) { break; }
        auto* endpoint = endpoint_for(first);
        if (endpoint == nullptr ||
            (file_reply ? (!endpoint->session_response || endpoint->owner_pid != active_process()->pid ||
                           active_process()->session_response_handle != first || active_process()->recv_handle != first ||
                           endpoint->sender_pid != files_pid)
                        : !endpoint->generic)) {
            result = process_error_denied; break;
        }
        const bool receiving = file_reply || mode == ipc_wait_mode::receive || mode == ipc_wait_mode::try_receive ||
                               mode == ipc_wait_mode::receive_until;
        const bool nonblocking = mode == ipc_wait_mode::try_receive || mode == ipc_wait_mode::try_send;
        if ((receiving && endpoint->receiver_pid != active_process()->pid) ||
            (!receiving && endpoint->sender_pid != active_process()->pid)) {
            result = process_error_denied; break;
        }
        const process_record* peer = task_by_pid(receiving ? endpoint->sender_pid : endpoint->receiver_pid);
        if (peer == nullptr || peer->state == task_state::dead || peer->closing ||
            (file_reply && (peer->state == task_state::building || !peer->block_access))) {
            result = pipe_error_broken; break;
        }
        if (file_reply && thread_deadline_reached(clock::monotonic_ns(), third)) {
            result = thread_error_timeout; break;
        }
        if ((receiving && endpoint->pending) || (!receiving && !endpoint->pending)) {
            result = 0; break;
        }
        if (generic_deadline && thread_deadline_reached(clock::monotonic_ns(), third)) {
            result = thread_error_timeout; break;
        }
        if (nonblocking) { result = process_error_would_block; break; }
        active_thread()->wait_kind = receiving ? thread_wait_kind::ipc_receive : thread_wait_kind::ipc_send;
        active_thread()->wait_target = endpoint->handle;
        active_thread()->deadline_ns = third;
        arm_thread_wait(*active_thread());
        frame->result = 0;
        return schedule(frame);
    }
    case sys_ipc_name: {
        const auto action = static_cast<ipc_name_action>(first);
        if (action == ipc_name_action::publish || action == ipc_name_action::unpublish ||
            action == ipc_name_action::connect) {
            if (action != ipc_name_action::connect && third != 0) { break; }
            char name[32]{};
            if (!copy_ipc_name(second, name)) { result = process_error_invalid; break; }
            auto* entry = find_ipc_name(name);
            if (action == ipc_name_action::publish) {
                if (entry != nullptr) {
                    result = entry->owner_pid == active_process()->pid ? 0 : process_error_busy;
                    break;
                }
                if (active_process()->closing) { result = process_error_state; break; }
                u32 owned_count = 0;
                for (const auto& registration : ipc_names) {
                    if (registration.used && registration.owner_pid == active_process()->pid) ++owned_count;
                }
                if (owned_count >= ipc_max_owned_names ||
                    !budget_admit(*active_process(), {0, 0, 0, 0, 1, 0})) { result = process_error_resources; break; }
                for (auto& slot : ipc_names) {
                    if (!slot.used) {
                        slot.used = true;
                        slot.owner_pid = active_process()->pid;
                        for (u32 i = 0; i < sizeof(slot.name); ++i) slot.name[i] = name[i];
                        result = 0;
                        break;
                    }
                }
                if (result == sys_error_invalid_argument) result = process_error_resources;
                break;
            }
            if (action == ipc_name_action::unpublish) {
                if (entry == nullptr || entry->owner_pid != active_process()->pid) {
                    result = process_error_denied; break;
                }
                *entry = ipc_name_record{};
                if (!ipc_service_published(active_process()->pid)) {
                    wake_ipc_acceptors(active_process()->pid, pipe_error_broken);
                    for (auto& connection : ipc_connections) {
                        if (connection.used && connection.service_pid == active_process()->pid) {
                            revoke_ipc_channel(connection.channel_id, pipe_error_broken);
                        }
                    }
                }
                result = 0;
                break;
            }
            if (!user_range_ok(third, sizeof(ipc_channel), true)) { break; }
            if (entry == nullptr) { result = ipc_error_name_not_found; break; }
            process_record* server = task_by_pid(entry->owner_pid);
            if (server == nullptr || server == active_process() || server->state == task_state::dead ||
                server->state == task_state::building || server->closing) {
                result = ipc_error_name_not_found; break;
            }
            ipc_connection_record* slot = nullptr;
            for (auto& connection : ipc_connections) {
                if (!connection.used) { slot = &connection; break; }
            }
            if (slot == nullptr) { result = process_error_resources; break; }
            ipc_channel client_channel{}, service_channel{};
            if (!create_generic_channel(active_process()->pid, server->pid, active_process()->pid,
                                        client_channel, service_channel)) {
                result = process_error_resources; break;
            }
            slot->used = true;
            slot->service_pid = server->pid;
            slot->client_pid = active_process()->pid;
            slot->channel_id = client_channel.send;
            slot->service_channel = service_channel;
            copy_to_user(third, &client_channel, sizeof(client_channel));
            wake_ipc_acceptors(server->pid, 0);
            result = 0;
            break;
        }
        if (action == ipc_name_action::accept) {
            if (third != 0 || !user_range_ok(second, sizeof(ipc_channel), true)) { break; }
            if (!ipc_service_published(active_process()->pid)) { result = process_error_denied; break; }
            for (auto& connection : ipc_connections) {
                if (!connection.used || connection.service_pid != active_process()->pid) continue;
                copy_to_user(second, &connection.service_channel, sizeof(ipc_channel));
                connection = ipc_connection_record{};
                result = 0;
                break;
            }
            if (result == sys_error_invalid_argument) result = process_error_would_block;
            break;
        }
        if (action == ipc_name_action::wait_accept && second == 0 && third == 0) {
            if (!ipc_service_published(active_process()->pid)) { result = process_error_denied; break; }
            bool pending = false;
            for (const auto& connection : ipc_connections) {
                pending |= connection.used && connection.service_pid == active_process()->pid;
            }
            if (pending) { result = 0; break; }
            active_thread()->wait_kind = thread_wait_kind::ipc_accept;
            active_thread()->wait_target = active_process()->pid;
            arm_thread_wait(*active_thread());
            frame->result = 0;
            return schedule(frame);
        }
        break;
    }
#if XOS_PC_RUNTIME
    case sys_block_read:
    case sys_block_write: {
        if (active_process() == nullptr || !active_process()->block_access) { result = block_error_denied; break; }
        const u64 sector = first;
        const u64 address = second;
        const u64 count = third;
        const u64 bytes = count * block::sector_size;
        if (count == 0 || count > block::max_transfer_sectors ||
            sector >= block::sector_count() || sector + count > block::sector_count() ||
            !user_range_ok(address, bytes, frame->result == sys_block_write ? false : true)) {
            result = block_error_invalid; break;
        }
        if (frame->result == sys_block_write) {
            copy_from_user(block_buffer, address, bytes);
            result = block_status(block::write(sector, block_buffer, static_cast<u32>(count)));
        } else {
            const block::result read_result = block::read(sector, block_buffer, static_cast<u32>(count));
            if (read_result != block::result::none) { result = block_status(read_result); break; }
            if (address >= user_base && address < user_limit) {
                commit_user_output();
                copy_ipc_payload(reinterpret_cast<void*>(address), block_buffer, static_cast<u32>(bytes));
            } else {
                copy_to_user(address, block_buffer, bytes);
            }
            result = 0;
        }
        break;
    }
    case sys_block_sync:
        if (active_process() == nullptr || !active_process()->block_access) { result = block_error_denied; break; }
        result = block_status(block::sync());
        break;
    case sys_block_info: {
        if (active_process() == nullptr || !active_process()->block_access) { result = block_error_denied; break; }
        if (!user_range_ok(first, sizeof(u64), true)) { result = block_error_invalid; break; }
        const u64 sectors = block::sector_count();
        copy_to_user(first, &sectors, sizeof(sectors)); result = 0;
        break;
    }
#else
    case sys_block_read: case sys_block_write: case sys_block_sync: case sys_block_info:
        result = active_process()->block_access ? block_error_no_device : block_error_denied; break;
#endif
    default: break;
    }
    frame->result = static_cast<u64>(result);
    return frame;
}
}

void* validate_user_return(interrupt_frame* frame) {
    if (valid_user_return(active_process(), *frame)) return frame;
    reject_user_return();
    return schedule(frame);
}

void cpu_interrupt_enter(interrupt_frame* frame) {
#if XOS_USER_TP_WRITABLE
    if (interrupted_user(*frame) && active_thread()) active_thread()->thread_pointer = thread_pointer();
#endif
    if (local_accounting().valid && interrupted_user(*frame) && active_thread() != nullptr) {
        local_accounting().select(&active_process()->cpu, &active_thread()->cpu, true, execution_counter());
    }
}

void cpu_interrupt_leave(interrupt_frame* frame) {
    if (local_accounting().valid && interrupted_user(*frame) && active_thread() != nullptr) {
        local_accounting().select(&active_process()->cpu, &active_thread()->cpu, false, execution_counter());
    }
}

#if !XOS_PC_RUNTIME
bool defer_user_dispatch() {
    return active_process() && active_thread() && active_process()->continuation.active() &&
        active_process()->continuation.owner_tid != active_thread()->tid;
}
#endif
bool cpu_dispatch_allowed() {
    return active_process() && active_thread() && !active_process()->remote_exit_pending &&
        (!active_process()->closing || (!XOS_PC_RUNTIME &&
            (active_process()->exit_owner == active_thread()->tid || active_thread()->leaving))) &&
        active_thread()->state != thread_state::dead;
}

void* reschedule_entry(interrupt_frame* frame) {
    drain_scheduler_wakes();
    if (!interrupted_user(*frame)) return frame;
    if (active_process() && active_process()->remote_exit_pending) {
        auto* task = active_process();
        finish_task(task, task->deferred_outcome, task->deferred_code,
                    task->deferred_vector, task->deferred_address, task->deferred_instruction);
    }
    if (frame->vector == local_timer_vector && active_process() && active_thread() &&
        active_thread()->state == thread_state::running) ++active_process()->ticks;
    return schedule(frame);
}

extern "C" [[noreturn]] void scheduler_idle_entry() {
    // Assembly has already abandoned the old thread's stack and CR3. Retire
    // the final CPU-local reference only now; reapers can safely run remotely.
    active_thread() = nullptr;
    active_process() = nullptr;
    local_core().running_tid = 0;
    local_core().idle = true;
    auto* frame = schedule(nullptr);
    cpu_interrupt_leave(frame);
    kernel_gate_leave();
    enter_frame(frame);
}

#if XOS_PC_RUNTIME
void* input_entry(interrupt_frame* frame) {
    if (platform::pc::device_irq(frame->vector)) {
        const u8 irq = static_cast<u8>(frame->vector - platform::pc::pic_base);
        if (!device_store.interrupt(device_backend, irq)) platform::irq_mask(irq);
        platform::irq_acknowledge(irq);
        return frame;
    }
    if (frame->vector == platform::pc::pic_base + platform::pc::com1_irq) {
        platform::irq_mask(platform::pc::com1_irq);
        platform::irq_acknowledge(platform::pc::com1_irq);
        if (irq_token != 0 && !irq_pending) {
            if (irq_sequence == 0x7fffffffffffffffull) { release_irq(); }
            else { irq_pending = true; ++irq_sequence; wake_irq_waiters(static_cast<i64>(irq_sequence)); }
        }
        return frame;
    }
    display::input_irq(frame->vector == platform::pc::pic_base + platform::pc::keyboard_irq
                       ? platform::pc::keyboard_irq : platform::pc::pointer_irq, clock::monotonic_ns());
    if(display::input_pending()){display_wake(0,0);}
    return frame;
}

#endif
void* timer_entry(interrupt_frame* frame) {
    platform::timer_interrupt();
#if XOS_PC_RUNTIME
    expire_pc_speaker_lease();
#endif
    // Boot diagnostics may enable IRQ0 before any process has been entered.
    // They advance the same clock without expiring/scheduling prepared tasks.
    if (active_process() == nullptr || active_thread() == nullptr) { return frame; }
    if (active_process() != nullptr && active_thread() != nullptr &&
        active_thread()->state == thread_state::running) { ++active_process()->ticks; }
    expire_waiters();
    (void)cancel_foreground();
    if (interrupted_user(*frame)) { return schedule(frame); }
    return frame;
}

void* dispatch_syscall(interrupt_frame* frame) {
    reap_dead();
    reap_threads();
    const u64 number = frame->result;
#if XOS_USER_CONSOLE
    if (active_process()->pid == console_pid &&
        number != sys_handle_read && number != sys_handle_write && number != sys_device &&
        number != sys_clock_monotonic && number != sys_sleep_until && number != sys_yield && number != sys_exit) {
        frame->result = static_cast<u64>(process_error_denied);
        return frame;
    }
#endif
    if (domains.target(active_process()->pid)) { finish_task(active_process(),process_outcome::killed,-9); return schedule(frame); }
#if XOS_FOREIGN_DOMAIN
    domain_expire();
#endif
    if (domains.actor(active_process()->pid) && (number==sys_process_exec_prepare || number==sys_process_exec_commit ||
        number==sys_process_fork_prepare || number==sys_process_fork_commit || number==sys_thread_prepare || number==sys_thread_profile)) {
        frame->result=static_cast<u64>(execution_domain::result::state); return frame;
    }
    if (number==sys_execution_domain) {
#if XOS_FOREIGN_DOMAIN
        frame->result=static_cast<u64>(domain_call(frame));
        return active_thread()->state == thread_state::blocked ? schedule(frame) : frame;
#else
        frame->result = static_cast<u64>(execution_domain::result::unsupported); return frame;
#endif
    }
#if XOS_PC_RUNTIME
    if(active_process()->pid==display_service_pid &&
       (number==sys_process_create || number==sys_process_exec_prepare || number==sys_process_fork_prepare ||
        number==sys_process_delegate || number==sys_process_grant ||
        number==sys_ipc_endpoint || number==sys_ipc_wait || number==sys_ipc_name)) {
        frame->result=static_cast<u64>(display_denied);return frame;
    }
#endif
    if (number >= sys_thread_prepare && number <= sys_thread_profile) { return thread_syscall(frame); }
    if (active_thread()->leaving && number != sys_exit) {
        frame->result = static_cast<u64>(process_error_state); return frame;
    }
    if (number == sys_display || number == sys_display_present) {
#if XOS_PC_RUNTIME
        return display_syscall(frame);
#else
        frame->result = static_cast<u64>(display_unavailable); return frame;
#endif
    }
    if(number==sys_device){return device_authorize_syscall(frame);}
    i64 result = sys_error_invalid_argument;
    switch (number) {
    case sys_observe: {
        observe_native::request request{};
        observe_native::snapshot output{};
        result = static_cast<i64>(observe_native::result::invalid);
        if (frame->third || (frame->first & 7) || (frame->second & 7) ||
            !user_range_ok(frame->first, sizeof(request), false)) break;
        copy_from_user(&request, frame->first, sizeof(request));
        result = static_cast<i64>(observe_snapshot(request, output));
        if (result) break;
        if (!user_range_ok(frame->second, sizeof(output), true)) {
            result = static_cast<i64>(observe_native::result::invalid); break;
        }
        output.completed_at_ns = clock::monotonic_ns();
        if (output.completed_at_ns >= request.deadline_ns) {
            result = static_cast<i64>(observe_native::result::deadline); break;
        }
        copy_to_user(frame->second, &output, sizeof(output));
        break;
    }
    case sys_process_cpu_time: {
        process_cpu_time output{};
        if (frame->second != 0 || frame->third != 0 || (frame->first & 7) ||
            !user_range_ok(frame->first, sizeof(output), false)) { result = process_error_invalid; break; }
        copy_from_user(&output, frame->first, sizeof(output));
        if (output.version != 1 || output.size != sizeof(output)) { result = process_error_invalid; break; }
        if (!local_accounting().valid) { result = process_cpu_time_unavailable; break; }
        if (!user_range_ok(frame->first, sizeof(output), true)) { result = process_error_invalid; break; }
        local_accounting().charge(execution_counter());
        if (!local_accounting().valid) { result = process_cpu_time_unavailable; break; }
        output.user_ns = execution_time_ns(active_process()->cpu.user);
        output.system_ns = execution_time_ns(active_process()->cpu.system);
        output.child_user_ns = execution_time_ns(active_process()->child_cpu.user);
        output.child_system_ns = execution_time_ns(active_process()->child_cpu.system);
        output.thread_user_ns = execution_time_ns(active_thread()->cpu.user);
        output.thread_system_ns = execution_time_ns(active_thread()->cpu.system);
        output.elapsed_ns = clock::monotonic_ns();
        output.resolution_ns = execution_resolution_ns();
        copy_to_user(frame->first, &output, sizeof(output));
        result = 0; break;
    }
    case sys_write: {
        const u64 address = frame->first;
        const u64 length = frame->second;
        result = stdio_write(active_process(), 1, address, length);
        break;
    }
    case sys_exit:
        if (active_process() != nullptr) {
            finish_task(active_process(), process_outcome::exited, static_cast<i32>(frame->first));
        }
        return schedule(frame);
    case sys_yield:
        return schedule(frame);
    case sys_send:
        result = ipc_send(frame->first, frame->second, frame->third);
        break;
    case sys_recv:
        result = ipc_recv(frame->first, frame->second, frame->third);
        break;
    case sys_getpid:
        result = active_process() != nullptr ? static_cast<i64>(active_process()->pid) : -1;
        break;
    case sys_ticks:
        result = static_cast<i64>(clock::ticks());
        break;
    case sys_read: {
        result = stdio_read(active_process(), 0, frame->first, frame->second, false);
        break;
    }
    case sys_tasklist: {
        const u64 address = frame->first;
        const u64 length = frame->second;
        if (length == 0) {
            result = sys_error_invalid_argument;
            break;
        }
        char line[128];
        u64 used = 0;
        for (const auto& task : tasks) {
            if (task.state == task_state::free || task.state == task_state::dead) { continue; }
            used += tasklist_line(line, task);
        }
        if (used > length || !user_range_ok(address, used, true)) {
            result = sys_error_invalid_argument;
        } else {
            // Syscalls serialize task state. Prepare and publish the complete
            // destination before writing the first row, including COW pages.
            commit_user_output();
            u64 offset = 0;
            for (const auto& task : tasks) {
                if (task.state == task_state::free || task.state == task_state::dead) { continue; }
                const u32 count = tasklist_line(line, task);
                copy_to_user(address + offset, line, count);
                offset += count;
            }
            result = static_cast<i64>(used);
        }
        break;
    }
    case sys_vm: {
        // Public VM requests have a common versioned prefix.
        if ((frame->first & 7) || !user_range_ok(frame->first, sizeof(anonymous_vm::request), false)) {
            result = -2; break;
        }
        if (frame->second || frame->third) { result = anonymous_vm::invalid; break; }
        anonymous_vm::request request{};
        copy_from_user(&request, frame->first, sizeof(request));
        if (request.operation == static_cast<u32>(vm_operation::capacity)) {
            result = query_vm_capacity(request, vm1_probe_regions[slot_index(tasks, active_process())],
                                       active_process()->closing || active_process()->continuation.active(), active_process()->demand_zero_resident);
            break;
        }
        if (request.operation == static_cast<u32>(vm_operation::map_pager) ||
            request.operation == static_cast<u32>(vm_operation::map_pager_shared) ||
            request.operation == static_cast<u32>(vm_operation::map_pager_private)) {
            vm_pager_request pager_request{};
            static_assert(sizeof(pager_request) == sizeof(request));
            copy_bytes(&pager_request, &request, sizeof(pager_request));
            result = map_pager(pager_request);
            break;
        }
        if (request.operation == static_cast<u32>(vm_operation::unmap_pager)) {
            if (request.version != vm_abi_version || request.size != sizeof(request) || request.flags ||
                request.alignment || request.protection || request.reserved0 || request.reserved1 || request.reserved2 ||
                !vma::map::valid(request.address, request.length) || request.address < vm_arena_begin ||
                request.address >= vm_arena_end || request.length > vm_arena_end - request.address) {
                result = vm_error_invalid; break;
            }
            if (active_process()->closing || active_process()->continuation.active()) { result = vm_error_closing; break; }
            const auto area = process_areas(active_process()).find(request.address);
            if (area.type != vma::kind::pager || area.begin != request.address || area.end != request.address + request.length) {
                result = vm_error_unmapped; break;
            }
            if (pinned_range(active_process(), area.begin, area.end)) { result = vm_error_busy; break; }
            active_process()->vm_release = {area.begin, area.end, area.begin, request.operation, 0, false, area.owner};
            if (!begin_vm_continuation(*active_process(), *active_thread(), active_process(), unmap_pager_step)) {
                result = vm_error_resources; break;
            }
            frame->result = 0; return schedule(frame);
        }
        if (request.operation == static_cast<u32>(vm_operation::demand_zero)) {
            if (request.version != vm_abi_version || request.size != sizeof(request) || request.flags ||
                request.alignment || request.reserved0 || request.reserved1 || request.reserved2 ||
                !vma::map::valid(request.address, request.length) || request.address < anonymous_vm::arena_begin ||
                request.address >= anonymous_vm::arena_end || request.length > anonymous_vm::arena_end - request.address) {
                result = vm_error_invalid; break;
            }
            if (request.protection == 5 || (request.protection & 6) == 6) { result = vm_error_denied; break; }
            if (request.protection != 1 && request.protection != 3) { result = vm_error_invalid; break; }
            if (active_process()->closing || active_process()->continuation.active()) { result = vm_error_closing; break; }
            result = vm1_probe_regions[slot_index(tasks, active_process())].enable_demand_zero(
                request.address, request.length, request.protection);
            break;
        }
#if XOS_VM1_PROBE
#if XOS_COW1_PROBE
        // Private opt-in: never available in ordinary or VM-only images.
        if (request.operation==0xfff9 && request.version==1 && request.size==sizeof(request) &&
            !request.flags && !request.address && !request.length && !request.alignment &&
            !request.protection && !request.reserved0 && !request.reserved1 && !request.reserved2) {
            if (active_process()->threads_enabled || active_process()->closing || active_process()->continuation.active()) {
                result=process_error_state; break;
            }
            active_process()->cow1_probe_enabled=true; result=0; break;
        }
        if (request.operation==0xfff8 && request.version==1 && request.size==sizeof(request) &&
            !request.flags && !request.address && !request.length && !request.alignment &&
            !request.protection && !request.reserved0 && !request.reserved1 && !request.reserved2) {
            result=active_process()->cow1_probe_enabled ? active_process()->cow1_probe_faults : process_error_denied;
            break;
        }
        if (request.operation==0xfff7 && request.version==1 && request.size==sizeof(request) &&
            !request.flags && !request.address && !request.length && !request.alignment &&
            !request.protection && !request.reserved0 && !request.reserved1 && !request.reserved2) {
            result=active_process()->cow1_probe_enabled ? user_pages_status().unique_pages : process_error_denied;
            break;
        }
        if (request.operation==0xfff6 && request.version==1 && request.size==sizeof(request) &&
            !request.flags && !request.address && !request.length && !request.alignment &&
            !request.protection && !request.reserved0 && !request.reserved1 && !request.reserved2) {
            if (!active_process()->cow1_probe_enabled) { result=process_error_denied; break; }
            active_process()->cow1_probe_fail_fault=true; result=0; break;
        }
        if (request.operation==0xfff5 && request.version==1 && request.size==sizeof(request) &&
            !request.flags && !request.address && !request.length && !request.alignment &&
            !request.protection && !request.reserved0 && !request.reserved1 && !request.reserved2) {
            if (!active_process()->cow1_probe_enabled) { result=process_error_denied; break; }
            active_process()->cow1_probe_fail_files_ack=true; result=0; break;
        }
        if (request.operation==0xfff4 && request.version==1 && request.size==sizeof(request) &&
            !request.flags && request.address<=65536 && !request.length && !request.alignment &&
            !request.protection && !request.reserved0 && !request.reserved1 && !request.reserved2) {
            if (!active_process()->cow1_probe_enabled) { result=process_error_denied; break; }
            active_process()->cow1_probe_inject_retain=true;
            active_process()->cow1_probe_retain_after=static_cast<u32>(request.address); result=0; break;
        }
#endif
        // Exercise a genuine ready-but-not-yet-delivered process wait pin.
        if (request.operation == 0xfffd && request.version == 1 && request.size == sizeof(request) &&
            !request.flags && request.address && request.length && !request.alignment &&
            !request.protection && !request.reserved0 && !request.reserved1 && !request.reserved2) {
            auto* child = owned_process(request.address);
            const u64 address = request.length;
            if (!child || child->state == task_state::building || child->state == task_state::dead ||
                child->continuation.active() ||
                !user_range_ok(address, sizeof(process_status), true)) { result=process_error_invalid; break; }
            const u64 first_page = address & ~(page_size-1);
            const u64 last_page = (address+sizeof(process_status)-1) & ~(page_size-1);
            const bool before = pinned_range(active_process(), first_page, first_page+page_size) &&
                                pinned_range(active_process(), last_page, last_page+page_size);
            finish_task(child, process_outcome::killed, -9);
            destroy_task(child);
            bool waiter_ready = false;
            for (const auto& thread : threads) {
                if (thread.process == active_process() && thread.state == thread_state::ready &&
                    thread.wait_kind == thread_wait_kind::process && thread.wait_target == request.address) waiter_ready=true;
            }
            const bool after = pinned_range(active_process(), first_page, first_page+page_size) &&
                               pinned_range(active_process(), last_page, last_page+page_size);
            result = before && waiter_ready && after ? 0 : process_error_state; break;
        }
        if (request.operation==0xfffb && request.version==1 && request.size==sizeof(request) &&
            !request.flags && !request.address && !request.length && !request.alignment &&
            !request.protection && !request.reserved0 && !request.reserved1 && !request.reserved2) {
            vm2_failures[slot_index(tasks, active_process())].trace=true; result=0; break;
        }
        // Probe-only scoped allocation failure. The global allocator hook is
        // active only inside one non-yielding page-table preparation call.
        if (request.operation==0xfffc && request.version==1 && request.size==sizeof(request) &&
            request.flags<=1 && request.address<=4096 && !request.length && !request.alignment &&
            !request.protection && !request.reserved0 && !request.reserved1 && !request.reserved2) {
            auto& injection=vm2_failures[slot_index(tasks, active_process())];
            injection.page=request.flags==0 ? static_cast<i64>(request.address) : -1;
            injection.table=request.flags==1 ? static_cast<i64>(request.address) : -1;
            result=0; break;
        }
        // Private test diagnostic, deliberately absent from the public wire.
        if (request.operation == 0xffff && request.version == 1 && request.size == sizeof(request) &&
            !request.flags && !request.address && !request.length && !request.alignment &&
            !request.protection && !request.reserved0 && !request.reserved1 && !request.reserved2) {
            result = memory_status().free_pages; break;
        }
        if (request.operation == 0xfffe && request.version == 1 && request.size == sizeof(request) &&
            request.flags <= 1 && request.address > 0 && request.address <= 4096 &&
            ((!request.flags && !request.length) || (request.flags == 1 && request.length > 0 && request.length < request.address)) &&
            !request.alignment && !request.protection && !request.reserved0 && !request.reserved1 && !request.reserved2) {
            if (active_process()->closing || active_process()->continuation.active()) { result=process_error_state; break; }
            const u32 probe_slot = slot_index(tasks, active_process());
            if (!vm2_probe_states.ensure(probe_slot)) { result = thread_error_memory; break; }
            auto& state=vm2_probe_states[probe_slot];
            state.target=static_cast<u32>(request.address); state.count=0; state.error=0;
            state.fail_after=static_cast<u32>(request.length);
            state.process_ticks=&active_process()->ticks; state.initial_ticks=active_process()->ticks;
            state.prepare_reported=false; state.publish_reported=false; state.rollback_reported=false;
            if (!begin_vm_continuation(*active_process(), *active_thread(), &state, vm2_probe_step)) {
                result=process_error_resources; break;
            }
            frame->result=0; return schedule(frame);
        }
        if (request.operation==0xfffa && request.version==1 && request.size==sizeof(request) &&
            !request.flags && request.address<=65536 && !request.length && !request.alignment &&
            !request.protection && !request.reserved0 && !request.reserved1 && !request.reserved2) {
            vm2_failures[slot_index(tasks, active_process())].fork=static_cast<i64>(request.address); result=0; break;
        }
#endif
        if (request.operation>=2 && request.operation<=5) {
            if (request.version!=1 || request.size!=sizeof(request) || request.flags || request.alignment ||
                request.reserved0 || request.reserved1 || request.reserved2 || !request.length ||
                (request.address % page_size) || (request.length % page_size) ||
                request.address<anonymous_vm::arena_begin || request.address>=anonymous_vm::arena_end ||
                request.length>anonymous_vm::arena_end-request.address) { result=anonymous_vm::invalid; break; }
            if ((request.protection & 6)==6) { result=-3; break; }
            if ((request.protection!=0 && request.protection!=1 && request.protection!=3 && request.protection!=5) ||
                (request.operation==2 && !request.protection) ||
                (request.operation>=4 && request.protection)) { result=anonymous_vm::invalid; break; }
            if (active_process()->closing || active_process()->continuation.active()) { result=anonymous_vm::closing; break; }
            const u32 slot=slot_index(tasks, active_process());
            auto& regions=vm1_probe_regions[slot];
            if (regions.areas().overlaps_kind(request.address, request.address + request.length, vma::kind::pager) ||
                regions.areas().overlaps_kind(request.address, request.address + request.length, vma::kind::domain_backing)) {
                result = vm_error_denied; break; // These owners have their own release operations.
            }
            if (ipc_v1_grant_overlap(active_process()->pid, request.address, request.address + request.length)) {
                result = static_cast<i64>(ipc_v1_error::busy); break;
            }
            if (request.operation!=5 && !regions.contains(request.address,request.length)) { result=-6; break; }
            if (request.operation==5 && pinned_range(active_process(),request.address,request.address+request.length)) { result=-5; break; }
            if (request.operation!=5 && request.length/page_size>anonymous_vm::max_page_batch) {
                result=vm2_pressure(*active_process(),request.operation,"transaction_limit",memory_status().free_pages); break;
            }
            if (request.operation >= static_cast<u32>(vm_operation::decommit)) {
                active_process()->vm_release = {request.address, request.address + request.length, request.address,
                                       request.operation, 0, vm2_failures[slot].trace};
                vm2_failures[slot] = vm2_failure_injection{};
                if (request.operation == static_cast<u32>(vm_operation::unmap) &&
                    !regions.can_unmap(request.address, request.length)) {
                    result = vm2_pressure(*active_process(), request.operation, "regions", memory_status().free_pages);
                    break;
                }
                if (!begin_vm_continuation(*active_process(), *active_thread(), active_process(), vm2_release_step)) {
                    result = anonymous_vm::resources;
                    break;
                }
                frame->result = 0;
                return schedule(frame);
            }
            if (!vm2_page_transactions.ensure(slot)) {
                result=vm2_pressure(*active_process(),request.operation,"workspace",memory_status().free_pages); break;
            }
            auto& tx=vm2_page_transactions[slot];
            tx.owner=active_process(); tx.address=request.address; tx.end=request.address+request.length;
            tx.operation=request.operation; tx.protection=request.protection;
            tx.pages=static_cast<u32>(request.length/page_size);
            tx.cursor=0; tx.prepared=0; tx.staged_count=0; tx.allocation_pass=false; tx.rollback_started=false;
            tx.fail_page=vm2_failures[slot].page; tx.fail_table=vm2_failures[slot].table;
            tx.trace=vm2_failures[slot].trace; tx.staging_reported=false; tx.publish_reported=false;
            vm2_failures[slot]=vm2_failure_injection{};
            if (!begin_vm_continuation(*active_process(),*active_thread(),&tx,vm2_page_step)) { result=anonymous_vm::resources; break; }
            frame->result=0; return schedule(frame);
        }
        result = vm1_probe_regions[slot_index(tasks, active_process())].apply(request, active_process()->closing);
        break;
    }
    case sys_random_bytes:
        result = frame->third == 0 ? random_bytes(frame->first, frame->second)
                                 : random_error_invalid;
        break;
    case sys_clock_realtime:
        result = frame->first == 0 ? platform::realtime_clock_ns(clock::monotonic_ns())
                                 : process_error_invalid;
        break;
    case sys_kill: {
        if (active_process() == nullptr || !active_process()->supervisor) {
            result = sys_error_invalid_handle;
            break;
        }
        const u64 pid = frame->first;
        process_record* target = nullptr;
        for (u32 i = 0; i < process_capacity; ++i) {
            if (!tasks.get(i)) continue;
            if (tasks[i].state != task_state::free && tasks[i].pid == pid) {
                target = &tasks[i];
                break;
            }
        }
        if (target == nullptr || target == active_process() || target->supervisor || target->block_access ||
#if XOS_USER_CONSOLE
            target->pid == console_pid ||
#if XOS_HOST_AGENT
            target->pid == host_agent_pid ||
#endif
#endif
            target->state == task_state::dead || target->state == task_state::free) {
            result = sys_error_invalid_handle;
            break;
        }
        finish_task(target, process_outcome::killed, -9);
        if (process_trace_enabled) {
            format::text("[task] event=killed_by_supervisor pid=");
            format::decimal(pid);
            format::text("\r\n");
        }
        destroy_task(target);
        result = 0;
        break;
    }
    default:
        return process_syscall(frame);
    }
    frame->result = static_cast<u64>(result);
    return frame;
}

void* syscall_entry(interrupt_frame* frame) {
    thread_record* caller = active_thread();
    const u64 number = frame->result;
    caller->output.reset();
    void* returned = dispatch_syscall(frame);
    if (returned == frame && caller->output.failure == memory_result::out_of_memory) {
        i64 error = process_error_resources;
        if (number == sys_execution_domain) error = static_cast<i64>(execution_domain::result::resources);
        else if (number == sys_random_bytes) error = random_error_io;
        else if (number == sys_block_read || number == sys_block_info) error = block_error_io;
        else if (number == sys_recv || number == sys_tasklist) error = sys_error_full;
        else if (number >= sys_thread_prepare && number <= sys_thread_profile) error = thread_error_memory;
        else if (number == sys_display || number == sys_display_present) error = display_resources;
        else if (number == sys_ipc_v1) error = static_cast<i64>(ipc_v1_error::resources);
        else if (number == sys_device) error = device_resources;
        else if (number == sys_vm) error = vm_error_resources;
        frame->result = static_cast<u64>(error);
    }
    caller->output.reset();
    return returned;
}

#if XOS_FOREIGN_DOMAIN
void* execution_domain_entry(interrupt_frame* frame) { return domain_trap(frame); }

#endif
void* user_fault(interrupt_frame* frame) {
    const u64 fault_address = frame->vector == 14 ? fault_location(*frame) : 0;
    if (active_process() && !active_process()->closing && frame->vector == 14 &&
        (frame->error & 4) && !(frame->error & ~u64{0x17})) {
        // A remote CPU may fault while a grant transaction has detached a
        // leaf, then wait at the kernel gate until that transaction rolls
        // back. Recheck effective hardware rights before interpreting its
        // earlier fault as a fatal access; no user operation is replayed here.
        u64 physical = 0;
        page_permissions permissions{};
        const u64 page = fault_address & ~(page_size - 1);
        if (query_page_in(active_process()->cr3, page, &physical, &permissions) == memory_result::none &&
            permissions.user && (!(frame->error & 2) || permissions.writable) &&
            (!(frame->error & 16) || permissions.executable)) {
            invalidate_user_page(page);
            return frame;
        }
    }
    if (active_process() && !active_process()->closing && frame->vector == 14 && (frame->error == 4 || frame->error == 6)) {
        const bool write = frame->error == 6;
        const auto result = materialize_demand_zero_page(*active_process(), fault_address & ~(page_size - 1), write);
        if (result == memory_result::none) return frame;
        if (result == memory_result::out_of_memory) format::text("[vm] fault=demand_zero_resources\r\n");
        else if (queue_pager_fault(fault_address, write)) return schedule(frame);
    }
    if (active_process() && frame->vector==14 &&
        (frame->error & 0x1f)==0x07) {
#if XOS_COW1_PROBE
        const bool inject=active_process()->cow1_probe_fail_fault;
        active_process()->cow1_probe_fail_fault=false;
        if (inject) memory_self_test_fail_after(0);
#endif
        const auto resolved=arch::cow1_resolve_page(active_process()->cr3,fault_address & ~(page_size-1));
#if XOS_COW1_PROBE
        if (inject) memory_self_test_fail_after(-1);
        if (resolved==memory_result::none) ++active_process()->cow1_probe_faults;
#endif
        if (resolved==memory_result::none) return frame;
        if (resolved==memory_result::out_of_memory) {
#if XOS_COW1_PROBE
            format::text("[cow1-probe] fault=cow_oom\r\n");
#else
            format::text("[cow] fault=cow_oom\r\n");
#endif
        }
    }
    terminate_user_fault(*frame, fault_address);
    return schedule(frame);
}

namespace {
bool create_interactive_tasks() {
    using namespace xos::user_blobs;
    if (create_task("heartbeat", heartbeat, heartbeat_size) == nullptr) { return false; }
    if (create_task("spinner", spinner, spinner_size) == nullptr) { return false; }
    process_record* receiver_task = create_task("receiver", receiver, receiver_size);
    if (receiver_task == nullptr) { return false; }
    const u32 handle = endpoint_attach(receiver_task->pid, 0, receiver_task->pid,
        default_message_bytes);
    if (handle != 1) { return false; }
    receiver_task->recv_handle = handle;
    process_record* sender_task = create_task("sender", sender, sender_size);
    if (sender_task == nullptr) { return false; }
    sender_task->send_handle = handle;
    endpoint_record* channel = endpoint_for(handle);
    if (channel == nullptr) { return false; }
    channel->sender_pid = sender_task->pid;
    if (create_task("probe", probe, probe_size) == nullptr) { return false; }
    if (create_task("quitter", quitter, quitter_size) == nullptr) { return false; }
    process_record* supervisor_task = create_supervisor();
    if (supervisor_task == nullptr) { return false; }
    supervisor_task->supervisor = true;
    process_record* files_task = create_files_service();
    if (files_task == nullptr) { return false; }
    files_pid = files_task->pid;
    const u32 request_handle = endpoint_attach(files_task->pid, supervisor_task->pid,
        supervisor_task->pid, file_message_bytes);
    const u32 response_handle = endpoint_attach(supervisor_task->pid, files_task->pid,
        supervisor_task->pid, file_message_bytes, true);
    if (request_handle != 2 || response_handle != 3) { return false; }
    supervisor_task->send_handle = request_handle;
    supervisor_task->recv_handle = response_handle;
    supervisor_task->session_request_handle = request_handle;
    supervisor_task->session_response_handle = response_handle;
    files_task->recv_handle = request_handle;
    files_task->send_handle = response_handle;
    return true;
}

#if XOS_HOST_AGENT
// The agent has an ordinary Files session and one level of child authority.
// A separate bootstrap supervisor sleeps until a terminal is requested.
bool create_host_session() {
    auto* files = create_files_service();
    if (!files) return false;
    files_pid = files->pid;
    auto* agent = create_bootstrap("xew_agent", user_images::xew_agent,
        user_images::bootstrap_segments_xew_agent, user_images::bootstrap_entry_xew_agent);
    if (!agent) return false;
    host_agent_pid = agent->pid;
    agent->spawn_depth = 1;
    agent->send_handle = agent->session_request_handle =
        endpoint_attach(files_pid, agent->pid, agent->pid, file_message_bytes);
    agent->recv_handle = agent->session_response_handle =
        endpoint_attach(agent->pid, files_pid, agent->pid, file_message_bytes, true);
    if (!agent->send_handle || !agent->recv_handle) return false;
    agent->state = task_state::fresh;
    format::text("[task] event=created pid="); format::decimal(host_agent_pid);
    format::text(" name=xew_agent bootstrap=trusted_segments\r\n");
    auto* shell = create_supervisor();
    if (!shell) return false;
    shell->send_handle = shell->session_request_handle = files->recv_handle =
        endpoint_attach(files_pid, shell->pid, shell->pid, file_message_bytes);
    shell->recv_handle = shell->session_response_handle = files->send_handle =
        endpoint_attach(shell->pid, files_pid, shell->pid, file_message_bytes, true);
    if (!shell->send_handle || !shell->recv_handle) return false;
    // Two private sys81 channels. Terminal bytes stay on the console device.
    const u32 request = endpoint_attach(shell->pid, agent->pid, agent->pid, default_message_bytes);
    const u32 response = endpoint_attach(agent->pid, shell->pid, agent->pid, default_message_bytes);
    if (!request || !response) return false;
    endpoint_for(request)->generic_channel = true;
    endpoint_for(response)->generic_channel = true;
    return true;
}
#endif
}

bool tasks_create_default() {
    fpu_init(fpu_template);
#if XOS_HOST_AGENT
    const bool created = platform::host_channel_instance() ? create_host_session() : create_interactive_tasks();
#else
    const bool created = create_interactive_tasks();
#endif
    if (!created) return false;
#if XOS_USER_CONSOLE
    auto* console = create_bootstrap("console", user_images::console,
        user_images::bootstrap_segments_console, user_images::bootstrap_entry_console);
    if (!console) return false;
    console_pid = console->pid;
    console->state = task_state::fresh;
    format::text("[task] event=created pid="); format::decimal(console_pid);
    format::text(" name=console bootstrap=trusted_segments\r\n");
#endif
    format::text("[task] event=ready count=");
    format::decimal(task_total);
    format::text("\r\n");
    return true;
}

[[noreturn]] void tasks_enter() {
    local_accounting().valid = execution_clock_init();
    if (local_accounting().valid) { local_accounting().last = execution_counter(); }
    else { format::text("[clock] event=cpu_time unavailable=calibration_failed\r\n"); }
#if XOS_PC_RUNTIME
    display::input_init();
#endif
    if (!platform::realtime_clock_init(clock::monotonic_ns())) {
        format::text("[clock] event=realtime unavailable=rtc_invalid\r\n");
    }
#if XOS_PC_RUNTIME
    (void)start_application_processors();
#endif
    u32 placement = 0;
    const u32 mask = online_cpu_mask();
    for (auto& task : tasks) {
        if (task.state == task_state::free || task.state == task_state::dead) continue;
        while (!(mask & (1u << placement))) placement = (placement + 1) % cpu_capacity;
        task.scheduler_cpu = placement;
        for (auto& thread : threads)
            if (thread.process == &task) thread.scheduler_wait.owner_cpu = placement;
        placement = (placement + 1) % cpu_capacity;
    }
    release_application_processors(); // returns holding the shared kernel gate
    thread_record* first = pick_ready();
    if (first == nullptr) {
        format::text("[sched] event=no_ready_tasks result=halt\r\n");
        halt();
    }
    interrupt_frame* frame = make_initial_frame(first);
    if (!valid_user_return(first->process, *frame)) halt();
    switch_to(first);
    format::text("[sched] event=start tasks=");
    format::decimal(task_total);
    format::text("\r\n");
    if (local_accounting().valid) { local_accounting().select(&first->process->cpu, &first->cpu, false, execution_counter()); }
    format::text("[smp] event=runtime online="); format::decimal(online_cpu_count());
#if XOS_PC_RUNTIME
    format::text(" placement=process kernel_gate=serialized\r\n");
#else
    format::text(" placement=thread kernel_gate=serialized\r\n");
#endif
#if XOS_USER_CONSOLE
    platform::start_console_transport();
#endif
    kernel_gate_leave();
    enter_frame(frame);
}

[[noreturn]] void tasks_enter_cpu() {
    kernel_gate_enter();
    local_accounting().valid = execution_clock_ready();
    auto* frame = schedule(nullptr);
    cpu_interrupt_leave(frame);
#if !XOS_USER_CONSOLE
    // A secondary can receive its first thread long after Xsh has taken
    // ownership of the user console. Keep late traces on debug serial only.
    format::text("[smp] event=user_enter cpu="); format::decimal(current_cpu_id());
    format::text(" pid="); format::decimal(active_process()->pid); format::text("\r\n");
#endif
    kernel_gate_leave();
    enter_frame(frame);
}

u32 snapshot_count() {
    return task_total;
}

task_snapshot snapshot_at(u32 index) {
    task_snapshot snapshot{};
    for (const auto& task : tasks) {
        if (task.state == task_state::free) continue;
        if (index-- != 0) continue;
        snapshot.pid = static_cast<u32>(task.pid);
        snapshot.ticks = task.ticks;
        copy_name(snapshot.name, task.name);
        break;
    }
    return snapshot;
}
}

namespace xos {
bool tasks_init() {
    return arch::tasks_create_default();
}

[[noreturn]] void tasks_start() {
    arch::tasks_enter();
}

u32 task_count() {
    return arch::snapshot_count();
}

task_snapshot task_at(u32 index) {
    return arch::snapshot_at(index);
}
}
