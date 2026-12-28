// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include <xos/execution_domain_abi.hpp>
#include <xos/sdk.hpp>
namespace xos::execution_domain {
inline request make_request(operation action, u64 binding = 0, u64 token = 0) {
    request value{}; value.version=version; value.size=sizeof(value); value.action=action;
    value.binding=binding; value.token=token; return value;
}
inline i64 invoke(const request& input, void* output = nullptr) {
    return sdk::syscall(sys_execution_domain,reinterpret_cast<u64>(&input),reinterpret_cast<u64>(output));
}
inline bool available(information& output) {
    information candidate{};
    if (invoke(make_request(operation::query),&candidate) || candidate.version!=version ||
        candidate.size!=sizeof(candidate) || candidate.profile!=profile_x86_64 ||
        candidate.features!=1 || candidate.reserved || candidate.reserved_tail) return false;
    output=candidate; return true;
}
inline bool available_extended(information& output) {
    auto query = make_request(operation::query);
    query.flags = query_extended;
    information candidate{};
    if (invoke(query,&candidate) || candidate.version!=version ||
        candidate.size!=sizeof(candidate) || candidate.profile!=profile_x86_64 ||
        candidate.features!=(1u | feature_controlled_memory) ||
        candidate.reserved || candidate.reserved_tail) return false;
    output=candidate; return true;
}
inline bool available_contexts(information_contexts& output) {
    information_contexts candidate{};
    if (invoke(make_request(operation::query_contexts),&candidate) || candidate.base.version!=2 ||
        candidate.base.size!=sizeof(candidate) || candidate.base.profile!=profile_x86_64 ||
        candidate.base.features!=(1u | feature_controlled_memory | feature_contexts) ||
        candidate.base.reserved || candidate.base.reserved_tail || candidate.reserved[0] || candidate.reserved[1] ||
        !candidate.contexts_system || candidate.contexts_per_target!=context_limit ||
        candidate.requests_per_context!=1 || candidate.context_seed_bytes!=sizeof(context_seed)) return false;
    output=candidate; return true;
}
inline bool available_waits(information_waits& output) {
    information_waits candidate{};
    const auto& base = candidate.base.base;
    if (invoke(make_request(operation::query_waits),&candidate) || base.version!=3 ||
        base.size!=sizeof(candidate) || base.profile!=profile_x86_64 ||
        base.features!=(1u | feature_controlled_memory | feature_contexts | feature_waits) ||
        base.reserved || base.reserved_tail || candidate.base.reserved[0] || candidate.base.reserved[1] ||
        candidate.reserved || !candidate.base.contexts_system ||
        candidate.base.contexts_per_target!=context_limit || candidate.base.requests_per_context!=1 ||
        candidate.base.context_seed_bytes!=sizeof(context_seed) || candidate.wait_seed_bytes!=sizeof(wait_seed) ||
        candidate.waits_per_context!=1) return false;
    output=candidate; return true;
}
inline bool available_frames(information_frames& output) {
    information_frames candidate{};
    const auto& base = candidate.base.base.base;
    if (invoke(make_request(operation::query_frames), &candidate) || base.version != 4 ||
        base.size != sizeof(candidate) || base.profile != profile_x86_64 || base.features != 31 ||
        base.reserved || base.reserved_tail || candidate.base.base.reserved[0] || candidate.base.base.reserved[1] ||
        candidate.base.reserved || candidate.reserved || !candidate.base.base.contexts_system ||
        candidate.base.base.contexts_per_target != context_limit || candidate.base.base.requests_per_context != 1 ||
        candidate.base.base.context_seed_bytes != sizeof(context_seed) || candidate.base.wait_seed_bytes != sizeof(wait_seed) ||
        candidate.base.waits_per_context != 1 || candidate.frame_state_bytes != sizeof(frame_state) ||
        candidate.fxsave_bytes != 512 || candidate.mxcsr_mask != frame_mxcsr_mask) return false;
    output = candidate; return true;
}

inline bool valid_extended_profile(const information_interrupts& candidate, u32 revision, u32 bytes, u32 extra) {
    const auto& frames = candidate.base;
    const auto& waits = frames.base;
    const auto& contexts = waits.base;
    const auto& base = contexts.base;
    constexpr u32 features = 1 | feature_controlled_memory | feature_contexts |
                             feature_waits | feature_frames | feature_interrupts;
    if (base.version != revision || base.size != bytes ||
        base.profile != profile_x86_64 || base.features != (features | extra) ||
        base.reserved || base.reserved_tail || contexts.reserved[0] || contexts.reserved[1] ||
        waits.reserved || frames.reserved || candidate.reserved ||
        !contexts.contexts_system || contexts.contexts_per_target != context_limit ||
        contexts.requests_per_context != 1 || contexts.context_seed_bytes != sizeof(context_seed) ||
        waits.wait_seed_bytes != sizeof(wait_seed) || waits.waits_per_context != 1 ||
        frames.frame_state_bytes != sizeof(frame_state) || frames.fxsave_bytes != 512 ||
        frames.mxcsr_mask != frame_mxcsr_mask || candidate.event_bytes != sizeof(interrupt_event) ||
        candidate.interrupts_per_context != 1) return false;
    return true;
}
inline bool valid_interrupt_profile(const information_interrupts& candidate, bool deadlines) {
    return deadlines ? valid_extended_profile(candidate, 6, sizeof(information_deadlines), feature_deadlines)
                     : valid_extended_profile(candidate, 5, sizeof(candidate), 0);
}
inline bool available_interrupts(information_interrupts& output) {
    information_interrupts candidate{};
    if (invoke(make_request(operation::query_interrupts), &candidate) ||
        !valid_interrupt_profile(candidate, false)) return false;
    output = candidate;
    return true;
}
inline bool available_deadlines(information_deadlines& output) {
    information_deadlines candidate{};
    if (invoke(make_request(operation::query_deadlines), &candidate) ||
        !valid_interrupt_profile(candidate.base, true) || candidate.infinite != deadline_infinite ||
        candidate.deadline_event != event_kind::deadline_wait || candidate.reserved) return false;
    output = candidate;
    return true;
}
inline bool valid_update_profile(const information_updates& candidate, u32 revision, u32 bytes, u32 extra) {
    const auto& deadlines = candidate.base;
    return valid_extended_profile(deadlines.base, revision, bytes, feature_deadlines | feature_updates | extra) &&
           deadlines.infinite == deadline_infinite && deadlines.deadline_event == event_kind::deadline_wait &&
           !deadlines.reserved && candidate.update_seed_bytes == sizeof(update_seed) &&
           candidate.queues_per_update == 2 && !candidate.reserved;
}
inline bool available_updates(information_updates& output) {
    information_updates candidate{};
    if (invoke(make_request(operation::query_updates), &candidate) ||
        !valid_update_profile(candidate, 7, sizeof(candidate), 0)) return false;
    output = candidate;
    return true;
}
inline bool available_shared_pages(information_shared_pages& output) {
    information_shared_pages candidate{};
    if (invoke(make_request(operation::query_shared_pages), &candidate) ||
        !valid_update_profile(candidate.base, 8, sizeof(candidate), feature_shared_pages | feature_initial_none) ||
        candidate.page_bytes != 4096 || candidate.view_flags != share_writable || candidate.reserved)
        return false;
    output = candidate;
    return true;
}
inline bool valid_process_profile(const information_processes& candidate, u32 revision, u32 bytes, u32 extra) {
    const auto& pages = candidate.base;
    const auto& info = pages.base.base.base.base.base.base.base;
    return valid_update_profile(pages.base, revision, bytes,
                                feature_shared_pages | feature_initial_none | feature_processes | extra) &&
           info.bindings_system == bindings_system && info.bindings_per_broker == bindings_per_broker &&
           info.copy_limit == copy_limit && info.request_copy_limit == request_copy_limit &&
           info.timeout_limit_ns == timeout_limit_ns && pages.page_bytes == 4096 &&
           pages.view_flags == share_writable && !pages.reserved && candidate.clone_batch_pages == clone_batch_pages &&
           candidate.status_bytes == sizeof(process_status) && !candidate.reserved;
}
inline bool available_processes(information_processes& output) {
    information_processes candidate{};
    if (invoke(make_request(operation::query_processes), &candidate) ||
        !valid_process_profile(candidate, 9, sizeof(candidate), 0)) return false;
    output = candidate;
    return true;
}
inline bool valid_image_profile(const information_images& candidate, u32 revision, u32 bytes, u32 extra) {
    return valid_process_profile(candidate.base, revision, bytes, feature_images | extra) &&
           candidate.entry_bytes == sizeof(process_entry) && candidate.stage_flags == bind_image &&
           !candidate.reserved;
}
inline bool available_images(information_images& output) {
    information_images candidate{};
    if (invoke(make_request(operation::query_images), &candidate) ||
        !valid_image_profile(candidate, 10, sizeof(candidate), 0)) return false;
    output = candidate;
    return true;
}
inline bool available_process_views(information_process_views& output) {
    information_process_views candidate{};
    if (invoke(make_request(operation::query_process_views), &candidate) ||
        !valid_image_profile(candidate.base, 11, sizeof(candidate), feature_process_views) ||
        candidate.view_batch_pages != view_batch_pages || candidate.stack_alignment != view_stack_alignment ||
        candidate.reserved) return false;
    output = candidate;
    return true;
}

}
