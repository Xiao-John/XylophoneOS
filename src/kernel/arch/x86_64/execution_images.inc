// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Included by execution_domain.inc. Only the target's blocked main context
// changes image. The controller's staging identity is never made runnable.
domain::result domain_process_replace(execution_binding& source, process_record& target,
                                      thread_record& thread, const domain::request& request) {
    using result = domain::result;
    auto* image = domains.find(request.value);
    if (!image) return result::stale;
    if (image->controller != source.controller || image->controller_generation != source.controller_generation ||
        image->broker != source.broker || image->broker_generation != source.broker_generation)
        return result::denied;
    auto* stage = task_by_pid(image->target);
    if (!stage || stage->image_generation != image->target_generation) return result::stale;
    if (!image->image_stage || !image->confirmed || stage->state != task_state::building ||
        stage->parent != source.controller || stage->budget_mask != target.budget_mask ||
        !domain_staging_child(*stage, true) || image->clone_source || stage->vm_update.root ||
        stage->continuation.active() || process_on_cpu(stage)) return result::state;
    const auto& completion = completions[stage->completion_slot - 1];
    if (!completion.used || completion.published || completion.ready ||
        completion.parent != source.controller || completion.status.pid != stage->pid) return result::state;

    // A trapped single leader has no running peer, pending VM continuation,
    // or active user CR3. Broker-owned backing pages outlive any old views.
    if (!thread.main || &thread != &main_thread(&target) || process_on_cpu(&target) ||
        target.remote_exit_pending || target.continuation.active() || target.vm_update.root ||
        target.budget_reserved_pages || target.stdio_mask || target.pipe_reference_count ||
        target.can_create || target.spawn_depth || target.io_window_length || target.pc_speaker_io ||
        target.pc_speaker_controller || device_store.retains_process(target.pid) || has_pager_role(target) ||
        ipc_v1_handle_count(target.pid) || source.published_token == request.token) return result::state;
    for (const auto& peer : threads)
        if (peer.process == &target && &peer != &thread && peer.state != thread_state::free &&
            peer.state != thread_state::dead) return result::state;
    for (const auto& mapping : ipc_v1_grant_mappings)
        if (mapping.used && mapping.holder_pid == target.pid) return result::state;
    for (const auto& endpoint : endpoints)
        if (endpoint.used && (endpoint.generic_channel || endpoint.generic) &&
            (endpoint.sender_pid == target.pid || endpoint.receiver_pid == target.pid)) return result::state;
    if (target.image_generation == ~u64{0}) return result::resources;
    if ((request.buffer & 7) || !user_range_ok(request.buffer, sizeof(process_entry), false)) return result::address;
    process_entry entry{};
    copy_from_user(&entry, request.buffer, sizeof(entry));
    if (!valid_process_entry(stage, entry)) return result::address;

    // The scheduler gate protects the whole exchange. All checks precede
    // publication. The stage retires the old address space and page charge
    // through the normal deferred reaper, with no wait result for its owner.
    const u64 previous_space = target.cr3;
    const u32 previous_pages = target.user_pages;
    const u32 previous_resident = target.demand_zero_resident;
    target.cr3 = stage->cr3;
    target.user_pages = stage->user_pages;
    target.demand_zero_resident = stage->demand_zero_resident;
    stage->cr3 = previous_space;
    stage->user_pages = previous_pages;
    stage->demand_zero_resident = previous_resident;
    vm1_probe_regions[task_index(stage)].swap(vm1_probe_regions[task_index(&target)]);
    target.entry = entry.entry;
    target.initial_stack = entry.stack;
    target.startup = entry.startup;
    target.heap_break = process_heap_begin;
    domains.detach_view(source);
    source.target_generation = ++target.image_generation;
    source.published_token = 0;
    thread.thread_pointer = thread.tls_begin = thread.tls_end = 0;
    thread.stack_bottom = process_stack_bottom;
    thread.stack_top = process_startup_begin;
    copy_bytes(thread.fpu_state, fpu_template, sizeof(fpu_template));
    thread.kernel_rsp = reinterpret_cast<u64>(make_initial_frame(&thread));
    thread.domain_request = {};
    thread.domain_request.binding = source.id;
    thread.domain_request.borrowed_memory = source.multiple_contexts;
    domain_retire(*image);
    domain_finish(stage, process_outcome::killed, -9);
    ready_with(thread, 0);
    return result::ok;
}
