// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <xos/ipc_v1_abi.hpp>
#include <xos/sdk.hpp>

namespace xos::ipc_v1 {
template<class T>
inline i64 invoke(ipc_v1_action action, T& request) {
    request.header.version = ipc_v1_version;
    request.header.size = sizeof(request);
    request.header.reserved = 0;
    return sdk::syscall(sys_ipc_v1, static_cast<u64>(action),
                       reinterpret_cast<u64>(&request), 0);
}

inline i64 query_features(ipc_v1_feature_query& output, bool include_direct_switch_count = false,
                          bool include_grant_release = false, bool include_delegation_consent = false) {
    output = {};
    output.header.version = ipc_v1_version;
    output.header.size = sizeof(output);
    const i64 result = sdk::syscall(sys_ipc_v1,
        static_cast<u64>(ipc_v1_action::query_features),
        reinterpret_cast<u64>(&output),
        (include_direct_switch_count ? ipc_v1_query_flag_direct_switch_count : 0) |
        (include_grant_release ? ipc_v1_query_flag_grant_release : 0) |
        (include_delegation_consent ? ipc_v1_query_flag_delegation_consent : 0));
    if (result != 0) return result;
    const u64 expected = include_delegation_consent ? ipc_v1_feature_known_mask :
        (include_grant_release ? ipc_v1_feature_grant_release_mask : ipc_v1_feature_legacy_mask);
    if (output.known_features != expected ||
        (output.supported_features & ~output.known_features) != 0 ||
        output.max_message_bytes != ipc_v1_max_message_bytes ||
        (output.max_handles_per_process != ipc_v1_max_handles_per_process &&
         output.max_handles_per_process != ipc_v1_extended_handles_per_process) ||
        output.max_endpoints_system != ipc_v1_max_endpoints_system ||
        output.max_pending_calls != ipc_v1_max_pending_calls ||
        output.max_queue_per_endpoint != ipc_v1_max_queue_per_endpoint ||
        output.max_reply_tokens_per_process != ipc_v1_max_reply_tokens_per_process ||
        output.reserved != 0) {
        output = {};
        return static_cast<i64>(ipc_v1_error::state);
    }
    return 0;
}

// Explicitly increase only this process image's shared IPC handle quota.
// Older kernels return unsupported; callers may continue at the default limit.
inline i64 configure_handle_profile(u32 limit) {
    ipc_v1_handle_profile request{};
    request.limit = limit;
    return invoke(ipc_v1_action::handle_profile, request);
}

// Failure preserves the caller's output, including on an older kernel.
inline i64 query_resource_snapshot(ipc_v1_resource_snapshot& output) {
    ipc_v1_resource_snapshot sample{};
    const auto result = invoke(ipc_v1_action::resource_snapshot, sample);
    if (result != 0) return result;
    const auto valid = [](ipc_v1_resource_snapshot::occupancy pool, u32 expected) {
        return pool.capacity == expected && pool.used <= pool.capacity;
    };
    if (sample.header.version != ipc_v1_version || sample.header.size != sizeof(sample) ||
        sample.header.reserved || sample.reserved ||
        !valid(sample.endpoints, ipc_v1_max_endpoints_system) ||
        !valid(sample.notifications, ipc_v1_max_notifications_system) ||
        !valid(sample.wait_sets, ipc_v1_max_wait_sets_system) ||
        !valid(sample.grants, ipc_v1_max_grants_system) ||
        !valid(sample.grant_mappings, ipc_v1_max_grant_mappings_system) ||
        !valid(sample.pending_calls, ipc_v1_max_pending_calls) ||
        u64{sample.queued_calls} + sample.delivered_calls > sample.pending_calls.used ||
        sample.grant_backing_pages > sample.grants.used * ipc_v1_max_grant_pages ||
        sample.mapped_pages > sample.grant_mappings.used * ipc_v1_max_grant_pages)
        return static_cast<i64>(ipc_v1_error::state);
    output = sample;
    return 0;
}

// At most one outstanding permission per process. A busy result preserves the
// other thread's permission; cancellation is conditional on this returned id.
inline i64 delegation_authorize(u64 source_pid, ipc_v1_object_kind kind, u32 rights,
                                 u64& authorization_id, u64 source_handle = 0, u64 badge = 0) {
    ipc_v1_delegation_authorize request{};
    request.source_pid = source_pid; request.source_handle = source_handle;
    request.badge = badge; request.object_kind = static_cast<u32>(kind); request.rights = rights;
    const i64 result = invoke(ipc_v1_action::delegation_authorize, request);
    authorization_id = result == 0 ? request.authorization_id : 0;
    return result;
}
// Finish revokes an unused permission, or returns the accepted handle receipt.
// On protocol failure the receiver can release that handle without a reply.
inline i64 delegation_finish(u64 authorization_id, u64& received_handle) {
    ipc_v1_delegation_authorize request{};
    request.mode = static_cast<u32>(ipc_v1_delegation_mode::finish);
    request.authorization_id = authorization_id;
    const i64 result = invoke(ipc_v1_action::delegation_authorize, request);
    received_handle = result == 0 ? request.handle_out : 0;
    return result;
}
// Explicit process-level recovery if the initiating thread exits or is
// cancelled before publishing its id. Observation never replaces a permission.
inline i64 delegation_query(ipc_v1_delegation_authorize& output) {
    output = {};
    output.mode = static_cast<u32>(ipc_v1_delegation_mode::query);
    return invoke(ipc_v1_action::delegation_authorize, output);
}
inline i64 handle_release(u64 handle, ipc_v1_object_kind kind) {
    ipc_v1_handle_release request{};
    request.handle = handle; request.object_kind = static_cast<u32>(kind);
    return invoke(ipc_v1_action::handle_release, request);
}

namespace detail {
inline i64 endpoint_create(u32 rights, u32 flags, u64& handle) {
    ipc_v1_endpoint_create request{};
    request.rights = rights;
    request.flags = flags;
    const i64 result = invoke(ipc_v1_action::endpoint_create, request);
    handle = result == 0 ? request.handle_out : 0;
    return result;
}
}

inline i64 endpoint_create(u32 rights, u64& handle) {
    return detail::endpoint_create(rights, 0, handle);
}

inline i64 pager_endpoint_create(u64& handle) {
    return detail::endpoint_create(ipc_v1_right_all, ipc_v1_endpoint_flag_page_fault, handle);
}

inline i64 endpoint_delegate(u64 handle, u64 target_pid, u64 badge, u32 rights,
                             u64& delegated_handle) {
    ipc_v1_endpoint_delegate request{};
    request.handle = handle; request.target_pid = target_pid;
    request.badge = badge; request.rights = rights;
    const i64 result = invoke(ipc_v1_action::endpoint_delegate, request);
    delegated_handle = result == 0 ? request.handle_out : 0;
    return result;
}

inline i64 endpoint_close(u64 handle) {
    ipc_v1_endpoint_close request{};
    request.handle = handle;
    return invoke(ipc_v1_action::endpoint_close, request);
}

inline i64 grant_create(u64 source, u64 length, u32 rights, u64& handle, u64& actual_length) {
    ipc_v1_grant_create request{}; request.source=source; request.length=length; request.rights=rights;
    const i64 result=invoke(ipc_v1_action::grant_create, request);
    handle=result == 0 ? request.handle_out : 0; actual_length=result == 0 ? request.length_out : 0;
    return result;
}
inline i64 grant_delegate(u64 handle, u64 target_pid, u32 rights, u64& output) {
    ipc_v1_object_delegate request{}; request.handle=handle; request.target_pid=target_pid; request.rights=rights;
    const i64 result=invoke(ipc_v1_action::grant_delegate, request);
    output=result == 0 ? request.handle_out : 0; return result;
}
inline i64 grant_map(u64 handle, u64 address, ipc_v1_grant_access access, u64& map_id, u64& length) {
    ipc_v1_grant_map request{}; request.handle=handle; request.address=address;
    request.access=static_cast<u32>(access);
    const i64 result=invoke(ipc_v1_action::grant_map, request);
    map_id=result == 0 ? request.map_id_out : 0; length=result == 0 ? request.length_out : 0;
    return result;
}
inline i64 grant_unmap(u64 handle, u64 map_id) {
    ipc_v1_grant_unmap request{}; request.handle=handle; request.map_id=map_id;
    return invoke(ipc_v1_action::grant_unmap, request);
}
inline i64 grant_close(u64 handle) {
    ipc_v1_object_close request{}; request.handle=handle;
    return invoke(ipc_v1_action::grant_close, request);
}
inline i64 grant_release(u64 handle) {
    ipc_v1_object_close request{}; request.handle=handle;
    return invoke(ipc_v1_action::grant_release, request);
}
// Read-only observation through an existing holder reference. No manage right
// is needed, and failure (including an older kernel) preserves caller output.
inline i64 query_grant_references(u64 handle, ipc_v1_grant_reference_snapshot& output) {
    ipc_v1_grant_reference_snapshot sample{}; sample.handle = handle;
    const i64 result = invoke(ipc_v1_action::grant_reference_snapshot, sample);
    if (result) return result;
    if (sample.header.version != ipc_v1_version || sample.header.size != sizeof(sample) ||
        sample.header.reserved || sample.reserved || sample.handle != handle || !sample.holders ||
        sample.holders > ipc_v1_max_grants_system * ipc_v1_max_handles_per_process ||
        sample.mappings > ipc_v1_max_grant_mappings_system)
        return static_cast<i64>(ipc_v1_error::state);
    output = sample;
    return 0;
}

// One serialized receive operation. Keep this object alive until finish and
// discard succeed, or transfer its received handle to an explicit owner. The
// same writable request buffer is reused; an output failure keeps our exact id.
// No operation queries or cancels another thread's process-wide permission.
class grant_receive_state {
    ipc_v1_delegation_authorize request_{};
    u64 grant_ = 0;
public:
    grant_receive_state() = default;
    grant_receive_state(const grant_receive_state&) = delete;
    grant_receive_state& operator=(const grant_receive_state&) = delete;
    bool pending() const { return request_.authorization_id || grant_; }
    u64 authorization_id() const { return request_.authorization_id; }
    u64 received_handle() const { return grant_; }
    i64 authorize(u64 source_pid, u32 rights, u64 source_handle = 0) {
        if (pending()) return static_cast<i64>(ipc_v1_error::busy);
        request_ = {};
        request_.source_pid = source_pid; request_.source_handle = source_handle;
        request_.object_kind = static_cast<u32>(ipc_v1_object_kind::grant); request_.rights = rights;
        const auto result = invoke(ipc_v1_action::delegation_authorize, request_);
        if (result) request_ = {};
        return result;
    }
    i64 finish() {
        const u64 id = request_.authorization_id;
        if (!id) return 0;
        request_ = {};
        request_.mode = static_cast<u32>(ipc_v1_delegation_mode::finish);
        request_.authorization_id = id;
        const auto result = invoke(ipc_v1_action::delegation_authorize, request_);
        if (!result) {
            grant_ = request_.handle_out;
            request_ = {};
        } else if (result == static_cast<i64>(ipc_v1_error::stale_token)) request_ = {};
        return result;
    }
    u64 take_handle() {
        if (request_.authorization_id) return 0;
        const auto value = grant_; grant_ = 0; return value;
    }
    i64 discard() {
        const auto completed = finish();
        if (completed && completed != static_cast<i64>(ipc_v1_error::stale_token)) return completed;
        if (grant_) {
            const auto released = grant_release(grant_);
            if (released && released != static_cast<i64>(ipc_v1_error::invalid_handle)) return released;
            grant_ = 0;
        }
        return 0;
    }
};

inline i64 notification_create(u32 rights, u64& handle) {
    ipc_v1_object_create request{}; request.rights = rights;
    const i64 result = invoke(ipc_v1_action::notification_create, request);
    handle = result == 0 ? request.handle_out : 0; return result;
}
inline i64 notification_delegate(u64 handle, u64 target_pid, u64 badge, u32 rights, u64& output) {
    ipc_v1_object_delegate request{}; request.handle=handle; request.target_pid=target_pid;
    request.badge=badge; request.rights=rights;
    const i64 result=invoke(ipc_v1_action::notification_delegate, request);
    output=result == 0 ? request.handle_out : 0; return result;
}
inline i64 notification_signal(u64 handle) {
    ipc_v1_notification_signal request{}; request.handle=handle;
    return invoke(ipc_v1_action::notification_signal, request);
}
inline i64 notification_close(u64 handle) {
    ipc_v1_object_close request{}; request.handle = handle;
    return invoke(ipc_v1_action::notification_close, request);
}
inline i64 notification_wait(u64 handle, u64 deadline_ns, u64& bits) {
    ipc_v1_notification_wait request{}; request.handle=handle; request.deadline_ns=deadline_ns;
    const i64 result=invoke(ipc_v1_action::notification_wait, request);
    bits=result == 0 ? request.bits_out : 0; return result;
}
inline i64 wait_set_create(u32 rights, u64& handle) {
    ipc_v1_object_create request{}; request.rights=rights;
    const i64 result=invoke(ipc_v1_action::wait_set_create, request);
    handle=result == 0 ? request.handle_out : 0; return result;
}
inline i64 wait_set_delegate(u64 handle, u64 target_pid, u64 badge, u32 rights, u64& output) {
    ipc_v1_object_delegate request{}; request.handle=handle; request.target_pid=target_pid;
    request.badge=badge; request.rights=rights;
    const i64 result=invoke(ipc_v1_action::wait_set_delegate, request);
    output=result == 0 ? request.handle_out : 0; return result;
}
inline i64 wait_set_close(u64 handle) {
    ipc_v1_object_close request{}; request.handle=handle;
    return invoke(ipc_v1_action::wait_set_close, request);
}
inline i64 wait_set_add(ipc_v1_wait_set_add& request) {
    request.source_id_out=0; return invoke(ipc_v1_action::wait_set_add, request);
}
inline i64 wait_set_remove(ipc_v1_wait_set_remove& request) {
    return invoke(ipc_v1_action::wait_set_remove, request);
}
inline i64 wait_set_wait(ipc_v1_wait_set_wait& request) {
    request.count_out=0; return invoke(ipc_v1_action::wait_set_wait, request);
}

inline i64 call(ipc_v1_call& request) {
    request.reply_length_out = request.phase_out = 0;
    request.reply_label_out = 0;
    return invoke(ipc_v1_action::call, request);
}
inline i64 receive(ipc_v1_receive& request) {
    request.message_length_out = 0;
    request.label_out = request.badge_out = request.reply_token_out = 0;
    return invoke(ipc_v1_action::receive, request);
}
inline i64 reply(ipc_v1_reply& request) { return invoke(ipc_v1_action::reply, request); }
inline i64 reply_receive(ipc_v1_reply_receive& request) {
    request.reply_consumed_out = request.receive_length_out = 0;
    request.label_out = request.badge_out = request.next_reply_token_out = 0;
    return invoke(ipc_v1_action::reply_receive, request);
}

// Use the provider's dedicated endpoint. Publish outputs only after a complete
// page fault delivery with a reply token.
inline i64 pager_receive(u64 endpoint, ipc_v1_page_fault_message& fault, u64& token, u64& badge,
                         u64 deadline_ns = ipc_v1_deadline_infinite) {
    ipc_v1_page_fault_message message{};
    ipc_v1_receive request{};
    request.handle = endpoint;
    request.deadline_ns = deadline_ns;
    request.buffer = reinterpret_cast<u64>(&message);
    request.capacity = sizeof(message);
    const i64 result = receive(request);
    if (result != 0) return result;
    if (request.label_out != ipc_v1_page_fault_label || request.message_length_out != sizeof(message) ||
        !request.reply_token_out || message.version != ipc_v1_version || message.size != sizeof(message) ||
        !message.backing_cookie || !message.deadline_ns) {
        return static_cast<i64>(ipc_v1_error::state);
    }
    fault = message;
    token = request.reply_token_out;
    badge = request.badge_out;
    return 0;
}

// The source is a page-aligned address in the provider's resident private RAM.
inline i64 pager_supply(u64 token, u64 source) {
    ipc_v1_pager_supply request{};
    request.token = token;
    request.source = source;
    return invoke(ipc_v1_action::pager_supply, request);
}

inline i64 pager_supply_grant(u64 token, u64 grant_handle, u32 page_index) {
    ipc_v1_pager_supply_grant request{};
    request.token = token;
    request.grant_handle = grant_handle;
    request.page_index = page_index;
    return invoke(ipc_v1_action::pager_supply_grant, request);
}

inline i64 pager_fail(u64 token) {
    ipc_v1_pager_supply request{};
    request.token = token;
    request.disposition = 1;
    return invoke(ipc_v1_action::pager_supply, request);
}

inline bool supports(ipc_v1_feature feature, const ipc_v1_feature_query& query) {
    return (query.supported_features & static_cast<u64>(feature)) != 0;
}
}
