// SPDX-License-Identifier: Apache-2.0
#include "startup.hpp"
#include "authority.hpp"
#include <xos/execution.hpp>
#include <xos/fork_control_abi.h>
#include <xos/sdk.hpp>
#include <xos/thread_abi.hpp>

namespace xos::dynamic {
error install(const launch_policy& policy, u64 absolute_deadline) {
    return configure(policy, absolute_deadline);
}
error install_anchored(const catalog::authority& authority, u64 absolute_deadline) {
    if (configured()) { return error::state; }
    launch_policy policy{};
    const auto selected = read_authority(authority, absolute_deadline, policy);
    if (selected != error::none) { return selected; }
    const auto installed = install(policy, absolute_deadline);
    return installed == error::none ? restore_authority(authority) : installed;
}
namespace {
closure selected;
alignas(4096) startup_capsule capsule;
alignas(4096) u8 capsule_page[4096];
u64 operation_owner;
launch::descriptor active_control{};
launch::artifact active_artifact{};
bool active_ready;
u64 fork_parent_pid, fork_registered_child;
xos_fork_control_offer fork_offer{};
bool replacing, registered, exec_pins_moved, extended_controls;
u64 prepared_child;

struct guard {
    bool acquired;
    guard() : acquired(false) {
        u64 expected = 0;
        acquired = __atomic_compare_exchange_n(&operation_owner, &expected, sdk::pid(), false,
                                               __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
    }
    ~guard() { if (acquired) __atomic_store_n(&operation_owner, 0, __ATOMIC_RELEASE); }
};
i64 status(error value, const closure& source) {
    if (source.native_error < 0) return source.native_error;
    if (value == error::budget || value == error::bounds) return process_error_resources;
    if (value == error::state || value == error::stale) return process_error_state;
    return process_error_denied;
}
u64 deadline() {
    const auto now = sdk::syscall(sys_clock_monotonic);
    return now < 0 || static_cast<u64>(now) > 0x7fffffffffffffffULL - startup_deadline_limit_ns
        ? 0 : static_cast<u64>(now) + startup_deadline_limit_ns;
}
launch::artifact artifact(const activation_ticket& ticket) {
    launch::artifact result{};
    result.id = ticket.root.id;
    for (u32 i = 0; i < 32; ++i) result.sha256[i] = ticket.root.sha256[i];
    return result;
}
void fill_capsule(const launch::descriptor& control) {
    capsule = {};
    capsule.prefix = {XOS_DYNAMIC_STARTUP_MAGIC, XOS_DYNAMIC_STARTUP_VERSION, sizeof(capsule),
                      control, artifact(selected.ticket), {}};
    (void)export_policy(capsule.policy);
    (void)export_authority(capsule.authority);
    capsule.selected = selected.value;
    for (u32 i = 1; i < selected.value.header.object_count; ++i) {
        const auto& source = selected.images[i];
        auto& destination = capsule.images[i];
        destination.entry = source.entry;
        destination.phoff = source.phoff;
        destination.phaddr = source.phaddr;
        destination.phnum = source.phnum;
        destination.load_count = source.load_count;
        for (u32 j = 0; j < source.load_count; ++j) destination.loads[j] = source.loads[j];
    }
}
i64 prepare(u64 child, void*) {
    prepared_child = child;
    launch::descriptor control = capsule.prefix.control;
    if (!replacing) {
        const i64 recorded = launch::record_child(child, selected.deadline, control,
                                                  artifact(selected.ticket), admission,
                                                  nullptr, extended_controls);
        if (recorded != 0) return recorded;
        registered = true;
        capsule.prefix.control = control;
    }
    for (u32 i = 1; i < selected.value.header.object_count; ++i) {
        auto& pin = selected.pins[i];
        u32 handle = pin.handle;
        if (!replacing) {
            const i64 transferred = pin.client->transfer(pin.handle, child, handle);
            if (transferred != 0) return transferred;
        }
        capsule.pins[i] = {handle, pin.inode};
    }
    if (!validate_capsule(capsule)) return process_error_denied;
    const auto* bytes = reinterpret_cast<const u8*>(&capsule);
    for (u32 page = 0; page < capsule_pages; ++page) {
        for (u32 i = 0; i < sizeof(capsule_page); ++i) {
            const u32 at = page * 4096 + i;
            capsule_page[i] = at < sizeof(capsule) ? bytes[at] : 0;
        }
        const process_page mapping{XOS_DYNAMIC_STARTUP_ADDRESS + u64{page} * 4096,
                                   reinterpret_cast<u64>(capsule_page), 4096, map_read};
        const i64 mapped = sdk::syscall(sys_process_map, child, reinterpret_cast<u64>(&mapping));
        if (mapped != 0) return mapped;
    }
    if (replacing) {
        // Exec preserves the process's Files owner. These exact open
        // descriptions pass to the new bootstrap, never a reopened path.
        for (u32 i = 1; i < selected.value.header.object_count; ++i) selected.pins[i].handle = 0;
        exec_pins_moved = true;
    }
    return release(selected);
}
bool match_receipt(const execution::image_receipt* expected) {
    if (expected == nullptr) return true;
    const auto& main = selected.value.objects[2];
    if (expected->size != main.file_bytes) return false;
    for (u32 i = 0; i < 32; ++i) if (expected->digest[i] != main.sha256[i]) return false;
    return true;
}
}
}

extern "C" bool xos_dynamic_spawn_hook(const char* path, xos::u32 argc, const char* const* argv,
    const xos::sdk::spawn_options* input, xos::execution::launch_diagnostic* reported,
    xos::execution::image_receipt* receipt, const xos::execution::image_receipt* expected, xos::i64* output) {
    using namespace xos;
    using namespace xos::dynamic;
    if (!configured()) return false;
    guard held;
    execution::launch_diagnostic local{};
    auto& diagnostic = reported ? *reported : local;
    diagnostic = {execution::launch_stage::inspect, process_error_denied, elf::error::header};
    if (!held.acquired || !path || !argc || argc > process_max_args || !argv) {
        *output = held.acquired ? process_error_invalid : process_error_busy;
        diagnostic.code = *output;
        return true;
    }
    const auto admitted = acquire(path, deadline(), selected);
    if (admitted == error::not_selected) return false;
    if (admitted != error::none) { *output = status(admitted, selected); diagnostic.code = *output; return true; }
    if (!match_receipt(expected)) {
        (void)release(selected);
        *output = process_error_denied;
        return true;
    }
    if (receipt) {
        receipt->size = static_cast<u32>(selected.value.objects[2].file_bytes);
        for (u32 i = 0; i < 32; ++i) receipt->digest[i] = selected.value.objects[2].sha256[i];
    }
    sdk::spawn_options options = input ? *input : sdk::spawn_options{};
    replacing = options.replace_image;
    extended_controls = options.terminal_send_handle != nullptr || options.extended_control_channels;
    registered = exec_pins_moved = false;
    prepared_child = 0;
    launch::descriptor pending{};
    u32 channels[exec_preserve_channels_max]{};
    i64 result = 0;
    if (replacing) {
        if (!active_control.magic || options.exec_channel_count > exec_preserve_channels_max - 2
            || (options.exec_channel_count && !options.exec_channels)) result = process_error_denied;
        else result = launch::prepare_exec(active_control, selected.deadline, artifact(selected.ticket), pending);
        if (result != 0)
            diagnostic = {execution::launch_stage::start, result, elf::error::none};
        if (result == 0) {
            for (u32 i = 0; i < options.exec_channel_count; ++i) channels[i] = options.exec_channels[i];
            channels[options.exec_channel_count++] = pending.ready_handle;
            channels[options.exec_channel_count++] = pending.ack_handle;
            options.exec_channels = channels;
        }
    }
    if (result == 0) {
        fill_capsule(pending);
        result = execution::spawn_pinned_image(path, selected.value.objects[0].file_bytes,
            pin_read, &selected.pins[0], argc, argv, options, diagnostic,
            selected.deadline, prepare, nullptr);
    }
    if (result < 0 && exec_pins_moved) {
        // Commit failed: the old image still owns the moved handles.
        selected.live = true;
        for (u32 i = 1; i < capsule.selected.header.object_count; ++i)
            selected.pins[i].handle = capsule.pins[i].handle;
    }
    if (result < 0) {
        (void)release(selected);
        if (pending.magic) (void)launch::cancel_exec(pending, capsule.prefix.artifact);
        if (registered) (void)launch::close_control(prepared_child);
    } else {
        // prepare() releases the parent pins before the child is started.
        // Report a started child only after it acknowledges startup.
        launch::diagnostic readiness{};
        const i64 ready = launch::await_ready(static_cast<u64>(result), readiness);
        if (ready != 0) {
            (void)sdk::syscall(sys_process_cancel, static_cast<u64>(result));
            process_status ended{};
            (void)launch::wait(static_cast<u64>(result), ended);
            result = ready;
            diagnostic = {execution::launch_stage::start, ready, elf::error::none};
        }
    }
    if (result < 0 && receipt) *receipt = {};
    *output = result;
    return true;
}

extern "C" bool xos_dynamic_inspect_hook(const char* path, xos::execution::candidate* output) {
    using namespace xos;
    using namespace xos::dynamic;
    if (!configured()) return false;
    guard held;
    if (!held.acquired) { output->error = process_error_busy; return true; }
    const auto admitted = acquire(path, deadline(), selected);
    if (admitted == error::not_selected) return false;
    const i64 closed = release(selected);
    output->kind = admitted == error::none && !closed
        ? execution::candidate_kind::executable : execution::candidate_kind::not_executable;
    output->error = closed ? closed : admitted == error::none ? 0 : status(admitted, selected);
    return true;
}

extern "C" long xos_dynamic_adopt_startup(xos::u64 deadline) {
    using namespace xos;
    using namespace xos::dynamic;
    const auto& startup = *reinterpret_cast<const startup_capsule*>(XOS_DYNAMIC_STARTUP_ADDRESS);
    if (!validate_capsule(startup) || startup.prefix.control.child_pid != sdk::pid()
        || startup.prefix.control.deadline != deadline) return -22;
    if (configure(startup.policy, deadline) != error::none) return -8;
    if (restore_authority(startup.authority, startup.prefix.artifact) != error::none) return -8;
    active_control = startup.prefix.control;
    active_artifact = startup.prefix.artifact;
    active_ready = false;
    return 0;
}

extern "C" __attribute__((visibility("hidden"))) long xos_dynamic_startup_ready() {
    using namespace xos;
    using namespace xos::dynamic;
    if (!active_control.magic || active_control.child_pid != sdk::pid())
        return process_error_denied;
    const i64 result = launch::notify_ready(active_control, active_artifact);
    if (result == 0) active_ready = true;
    return result;
}

extern "C" long xos_dynamic_fork_begin() {
    using namespace xos;
    using namespace xos::dynamic;
    const u64 self = sdk::pid();
    u64 expected = 0;
    if (!__atomic_compare_exchange_n(&operation_owner, &expected, self, false,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return process_error_busy;
    i64 result = process_error_state;
    controller_snapshot state{};
    if (active_ready && active_control.child_pid == self && !fork_parent_pid &&
        inspect_controller(state) == error::none && (state.flags & controller_configured) &&
        !(state.flags & (controller_quarantined | controller_uncertain)) && !selected.live && !selected.quarantined) {
        bool ready = false, ack = false;
        result = process_error_denied;
        for (u32 index = 0; index < 128; ++index) {
            channel_info info{};
            const i64 found = sdk::channel_get(index, info);
            if (found == thread_error_not_found) break;
            if (found != 0) { result = found; break; }
            if (info.handle != active_control.ready_handle && info.handle != active_control.ack_handle) continue;
            if (info.version != channel_version || info.size != sizeof(info) ||
                info.peer_pid != active_control.controller_pid || info.controller_pid != active_control.controller_pid)
                break;
            if (info.handle == active_control.ready_handle && info.rights == channel_send && !ready) ready = true;
            else if (info.handle == active_control.ack_handle && info.rights == channel_receive && !ack) ack = true;
            else break;
            if (ready && ack) { result = 0; break; }
        }
    }
    if (result == 0) {
        fork_parent_pid = self;
        fork_registered_child = 0;
        fork_offer = {};
    } else __atomic_store_n(&operation_owner, 0, __ATOMIC_RELEASE);
    return result;
}

extern "C" long xos_dynamic_fork_prepare(xos::u64 child, xos::u64 deadline) {
    using namespace xos;
    using namespace xos::dynamic;
    if (!child || child == fork_parent_pid || fork_parent_pid != sdk::pid() ||
        __atomic_load_n(&operation_owner, __ATOMIC_ACQUIRE) != fork_parent_pid || fork_registered_child)
        return process_error_state;
    launch::descriptor control{};
    const i64 recorded = launch::record_child(child, deadline, control, active_artifact, admission);
    if (recorded != 0) return recorded;
    fork_registered_child = child;
    fork_offer = {XOS_FORK_CONTROL_MAGIC, XOS_FORK_CONTROL_VERSION, sizeof(fork_offer),
        control.controller_pid, control.child_pid, control.generation, control.nonce, control.deadline,
        control.ready_handle, control.ack_handle, active_artifact, {0, 0, 0}};
    // Native IPC rejects every building receiver. Publish only after native
    // commit; the child will authenticate this pair and wait for its offer.
    return 0;
}

extern "C" long xos_dynamic_fork_child(xos::u64 deadline) {
    using namespace xos;
    using namespace xos::dynamic;
    const u64 self = sdk::pid();
    if (!fork_parent_pid || fork_parent_pid == self ||
        __atomic_load_n(&operation_owner, __ATOMIC_ACQUIRE) != fork_parent_pid ||
        active_control.child_pid != fork_parent_pid || !active_ready) return process_error_state;
    u32 ready = 0, ack = 0;
    for (u32 index = 0; index < 128; ++index) {
        channel_info info{};
        const i64 found = sdk::channel_get(index, info);
        if (found == thread_error_not_found) break;
        if (found != 0) return found;
        if (info.peer_pid != fork_parent_pid || info.controller_pid != fork_parent_pid) continue;
        if (info.version != channel_version || info.size != sizeof(info)) return process_error_denied;
        if (info.rights == channel_send && !ready) ready = info.handle;
        else if (info.rights == channel_receive && !ack) ack = info.handle;
        else return process_error_denied; // Never consume an ambiguous pair.
    }
    if (!ready || !ack || ready == ack) return process_error_denied;
    xos_fork_control_offer offer{};
    for (;;) {
        const i64 now = sdk::syscall(sys_clock_monotonic);
        if (now < 0) return now;
        if (static_cast<u64>(now) >= deadline) return thread_error_timeout;
        const i64 received = sdk::ipc_recv(ack, &offer, sizeof(offer));
        if (received == sizeof(offer)) break;
        if (received != process_error_would_block) return received < 0 ? received : process_error_invalid;
        const i64 waited = sdk::channel_wait(ack, deadline);
        if (waited != 0) return waited;
    }
    if (offer.magic != XOS_FORK_CONTROL_MAGIC || offer.version != XOS_FORK_CONTROL_VERSION ||
        offer.size != sizeof(offer) || offer.controller_pid != fork_parent_pid || offer.child_pid != self ||
        offer.generation != 1 || !offer.nonce || offer.deadline != deadline ||
        offer.ready_handle != ready || offer.ack_handle != ack || offer.reserved[0] || offer.reserved[1] ||
        offer.reserved[2] || offer.artifact.id != active_artifact.id) return process_error_denied;
    for (u32 i = 0; i < 32; ++i)
        if (offer.artifact.sha256[i] != active_artifact.sha256[i]) return process_error_denied;
    active_control = {XOS_LAUNCH_CONTROL_MAGIC, XOS_LAUNCH_CONTROL_VERSION, sizeof(active_control),
        offer.controller_pid, self, offer.generation, offer.nonce, deadline, ready, ack, {0, 0}};
    active_ready = false;
    selected = {}; capsule = {};
    replacing = registered = exec_pins_moved = false;
    prepared_child = fork_registered_child = fork_parent_pid = 0;
    fork_offer = {};
    const i64 result = launch::notify_ready(active_control, active_artifact);
    if (result == 0) active_ready = true;
    __atomic_store_n(&operation_owner, 0, __ATOMIC_RELEASE);
    return result;
}

extern "C" long xos_dynamic_fork_finish(xos::u64 child, int committed) {
    using namespace xos;
    using namespace xos::dynamic;
    if (fork_parent_pid != sdk::pid() ||
        __atomic_load_n(&operation_owner, __ATOMIC_ACQUIRE) != fork_parent_pid) return process_error_state;
    i64 result = 0;
    if (committed) {
        launch::diagnostic diagnostic{};
        result = process_error_state;
        if (child && fork_registered_child == child && fork_offer.child_pid == child) {
            const i64 now = sdk::syscall(sys_clock_monotonic);
            result = now < 0 ? now : static_cast<u64>(now) >= fork_offer.deadline
                ? thread_error_timeout : sdk::ipc_send(fork_offer.ack_handle, &fork_offer, sizeof(fork_offer));
            // The fresh ACK channel has one sender and no previous message.
            // Never replay a failed send, including after a peer disappears.
            if (result == 0) result = launch::await_ready(child, diagnostic);
        }
        if (result != 0) {
            (void)sdk::syscall(sys_process_cancel, child);
            process_status ended{};
            (void)launch::wait(child, ended);
            (void)launch::close_control(child);
        }
    } else if (fork_registered_child) (void)launch::close_control(fork_registered_child);
    fork_parent_pid = fork_registered_child = 0;
    fork_offer = {};
    __atomic_store_n(&operation_owner, 0, __ATOMIC_RELEASE);
    return result;
}
