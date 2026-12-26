// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "file_page_cache_control.hpp"

namespace xos::file_page_cache {
namespace {
using namespace detail;

struct preparation {
    file::client& files;
    const u64 deadline;
    u32 count;
    u32 send = 0, receive = 0;
    u32 source_handles[max_ranges]{};
    message start{};

    ~preparation() {
        close_channel(send);
        close_channel(receive);
    }
};

i64 prepare_child(u64 child, void* context) {
    auto& setup = *static_cast<preparation*>(context);
    const i64 clock_status = check_deadline(setup.deadline);
    if (clock_status) return clock_status;
    const u64 owner = sdk::pid();
    const channel_create request{channel_version, sizeof(channel_create), owner, child, sizeof(message), 0};
    const i64 send = sdk::channel_open(request);
    if (send < 0) return send;
    setup.send = static_cast<u32>(send);
    const channel_create response{channel_version, sizeof(channel_create), child, owner, sizeof(message), 0};
    const i64 receive = sdk::channel_open(response);
    if (receive < 0) return receive;
    setup.receive = static_cast<u32>(receive);
    for (u32 index = 0; index < setup.count; ++index) {
        auto& imported = setup.start.ranges[index];
        // Identical explicitly owned handles share the same frozen lease.
        for (u32 prior = 0; prior < index; ++prior) {
            if (setup.source_handles[prior] == setup.source_handles[index]) {
                imported.source_handle = setup.start.ranges[prior].source_handle;
                break;
            }
        }
        if (!imported.source_handle) {
            const i64 result = setup.files.transfer(setup.source_handles[index], child, imported.source_handle);
            if (result) return result;
        }
    }
    return 0;
}

i64 receive_alias(const preparation& setup, u64 child, u32 index, u64& alias) {
    message offer{};
    i64 result = receive_message(setup.receive, offer, setup.deadline);
    if (result) return result;
    if (offer.action != step::offer || offer.index != index) return process_error_state;
    if (offer.error) return offer.error;
    if (!offer.endpoint) return process_error_state;
    u64 authorization = 0;
    result = ipc_v1::delegation_authorize(child, ipc_v1_object_kind::endpoint, call_right,
        authorization, offer.endpoint, index == stats_index ? stats_badge : pager_badge);
    if (result) return result;
    message accepted{};
    accepted.action = step::accept;
    accepted.index = index;
    result = send_message(setup.send, accepted, setup.deadline);
    message transferred{};
    if (!result) result = receive_message(setup.receive, transferred, setup.deadline);
    if (!result && (transferred.action != step::transferred || transferred.index != index))
        result = process_error_state;
    if (!result) result = transferred.error;
    const i64 finished = ipc_v1::delegation_finish(authorization, alias);
    if (!result) result = finished;
    if (!result && (!alias || alias != transferred.endpoint)) result = process_error_state;
    if (result) {
        release_alias(alias);
        alias = 0;
    }
    return result;
}
}

mapping::~mapping() { (void)close(); }

i64 mapping::start(file::client& files, const execution::image_receipt& helper,
                  const range* requested, u32 count, u64 deadline) {
    if (child_) return process_error_busy;
    if (!requested || !count || count > max_ranges || !helper.size) return process_error_invalid;
    i64 result = check_deadline(deadline);
    if (result) return result;
    for (u32 i = 0; i < count; ++i) {
        const auto& value = requested[i];
        if (!value.source_handle || value.address % vm_page_size ||
            !valid_region(value.file_offset, value.bytes)) return process_error_invalid;
    }

    preparation setup{files, deadline, count};
    // Transfer a reference to each original open description. The child
    // acquires the immutable lease before offering the first endpoint.
    const u64 previous_deadline = files.deadline();
    (void)files.set_deadline(deadline);
    for (u32 i = 0; i < count; ++i) {
        const auto& value = requested[i];
        setup.source_handles[i] = value.source_handle;
        setup.start.ranges[i] = {value.file_offset, value.bytes, 0, 0};
    }
    sdk::spawn_options options{};
    options.prepare_child = prepare_child;
    options.prepare_context = &setup;
    const char* const arguments[] = {"file_page_cache"};
    const i64 child = execution::spawn_verified_file(helper_path, 1, arguments, options, helper);
    (void)files.set_deadline(previous_deadline);
    if (child <= 0) return child < 0 ? child : process_error_state;
    child_ = static_cast<u64>(child);
    setup.start.action = step::start;
    setup.start.deadline = deadline;
    setup.start.count = count;
    result = send_message(setup.send, setup.start, deadline);
    for (u32 i = 0; !result && i < count; ++i) {
        u64 alias = 0;
        result = receive_alias(setup, child_, i, alias);
        if (result) break;
        const u64 length = rounded(requested[i].bytes);
        const i64 address = sdk::vm_map_pager(requested[i].address, length, alias, i + 1, fault_timeout_ns);
        if (address < 0) {
            release_alias(alias);
            result = address;
        } else {
            ranges_[i] = {static_cast<u64>(address), length};
        }
    }
    if (!result) result = receive_alias(setup, child_, stats_index, control_);
    if (!result) {
        message commit{};
        commit.action = step::commit;
        result = send_message(setup.send, commit, deadline);
        message confirmed{};
        if (!result) result = receive_message(setup.receive, confirmed, deadline);
        if (!result && confirmed.action != step::committed) result = process_error_state;
    }
    if (!result) return 0;
    close_channel(setup.send);
    setup.send = 0;
    if (child_) (void)sdk::syscall(sys_process_cancel, child_);
    (void)close();
    return result;
}

i64 mapping::unmap(u32 index) {
    if (index >= max_ranges || !ranges_[index].address) return process_error_invalid;
    const auto& value = ranges_[index];
    const i64 result = sdk::vm_unmap_pager(value.address, value.length);
    if (!result) ranges_[index] = {};
    return result;
}

i64 mapping::sample(stats& output, u64 deadline) const {
    if (!control_) return process_error_state;
    const i64 clock_status = check_deadline(deadline);
    if (clock_status) return clock_status;
    stats_reply snapshot{};
    ipc_v1_call call{};
    call.handle = control_;
    call.deadline_ns = deadline;
    call.label = stats_label;
    call.reply_buffer = reinterpret_cast<u64>(&snapshot);
    call.reply_capacity = sizeof(snapshot);
    const i64 result = ipc_v1::call(call);
    if (result) return result;
    if (call.reply_length_out != sizeof(snapshot) || call.reply_label_out != stats_label ||
        snapshot.version != protocol_version || snapshot.resident_pages > max_pages) return process_error_state;
    output = {snapshot.hits, snapshot.misses, snapshot.fills, snapshot.evictions, snapshot.resident_pages};
    return 0;
}

i64 mapping::close() {
    i64 result = 0;
    for (u32 index = 0; index < max_ranges; ++index) {
        if (!ranges_[index].address) continue;
        const i64 unmapped = unmap(index);
        if (!result) result = unmapped;
    }
    if (result) return result;
    release_alias(control_);
    control_ = 0;
    if (child_) {
        process_status status{};
        result = sdk::wait(child_, status);
        if (!result || result == process_error_denied) child_ = 0;
        if (!result && (status.outcome != process_outcome::exited || status.code))
            result = status.outcome == process_outcome::exited && status.code < 0
                ? status.code : process_error_state;
    }
    return result;
}
}
