// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Included by execution_domain.inc. The broker supplies identities, never a
// page table, register frame, authority mask, completion slot or parent PID.
bool domain_staging_child(process_record& child, bool image) {
    if ((child.user_pages != 0) != image || child.budget_reserved_pages || child.stdio_mask || child.pipe_reference_count ||
        main_thread(&child).thread_pointer || child.closing || !child.completion_slot ||
        device_store.retains_process(child.pid)) return false;
    if (image && (ipc_v1_handle_count(child.pid) || has_pager_role(child))) return false;
    for (const auto& endpoint : endpoints) {
        if (endpoint.used && endpoint.generic_channel &&
            (endpoint.sender_pid == child.pid || endpoint.receiver_pid == child.pid)) return false;
    }
    return true;
}

domain::result domain_process_wait(process_record& parent, const domain::request& request) {
    using result = domain::result;
    auto* completion = completion_for(parent.pid, request.target_pid);
    if (!completion || !completion->published) return result::denied;
    if (process_completion_claimed(parent.pid, request.target_pid)) return result::state;
    if (!completion->ready) return result::again;
    if ((request.buffer & 7) || !user_range_ok(request.buffer, sizeof(process_status), true))
        return result::address;
    // Identical accounting and claim point to a successful native exact wait.
    copy_to_user(request.buffer, &completion->status, sizeof(process_status));
    parent.child_cpu.include(completion->cpu);
    *completion = {};
    wake_process_waiters(parent.pid);
    return result::ok;
}

i64 domain_process_clone(execution_binding& source, process_record& parent, thread_record& thread,
                         const interrupt_frame& saved, const domain::request& request) {
    using result = domain::result;
    const bool view = request.action == domain::operation::process_view;
    auto* destination = domains.find(request.value);
    if (!destination) return static_cast<i64>(result::stale);
    if (destination->controller != source.controller || destination->controller_generation != source.controller_generation ||
        destination->broker != source.broker || destination->broker_generation != source.broker_generation)
        return static_cast<i64>(result::denied);
    auto* child = task_by_pid(destination->target);
    if (!child || child->image_generation != destination->target_generation) return static_cast<i64>(result::stale);
    if (!destination->process_child || destination->image_stage || !destination->confirmed || child->state != task_state::building ||
        child->closing || child->parent != source.controller || child->budget_mask != parent.budget_mask ||
        !child->completion_slot || source.published_token == request.token || source.view_peer)
        return static_cast<i64>(result::state);
    auto& completion = completions[child->completion_slot - 1];
    if (!completion.used || completion.published || completion.ready || completion.parent != source.controller ||
        completion.status.pid != child->pid) return static_cast<i64>(result::state);
    auto* staging = domains.copying_from(source.id);
    if (staging || destination->clone_source) {
        if (staging != destination || destination->clone_token != request.token ||
            destination->view_stack != request.address)
            return static_cast<i64>(result::state);
    } else {
        if (!thread.main || &thread != &main_thread(&parent) || parent.continuation.active() ||
            parent.remote_exit_pending || !domain_staging_child(*child, false) || device_store.retains_process(parent.pid))
            return static_cast<i64>(result::state);
        for (const auto& peer : threads)
            if (peer.process == &parent && &peer != &thread && peer.state != thread_state::free &&
                peer.state != thread_state::dead) return static_cast<i64>(result::state);
        const auto& areas = process_areas(&parent);
        for (u32 i = 0; i < areas.size(); ++i)
            if (vma::domain_page(areas.at(i).type)) return static_cast<i64>(result::state);
        for (const auto& mapping : ipc_v1_grant_mappings)
            if (mapping.used && mapping.holder_pid == parent.pid) return static_cast<i64>(result::state);
        if (!domain_return_valid(&parent, saved) ||
            (thread.thread_pointer && !domain_pointer_valid(&parent, thread.thread_pointer)))
            return static_cast<i64>(result::address);
        if (view && ((request.address & (domain::view_stack_alignment - 1)) ||
                     request.address < process_user_begin + domain::view_stack_alignment ||
                     !space_range_ok(parent.cr3, request.address - domain::view_stack_alignment,
                                     domain::view_stack_alignment, true)))
            return static_cast<i64>(result::address);
        if (parent.fork_depth >= process_fork_depth_max || !files_service_live() ||
            !budget_admit(parent, {0, parent.user_pages, 0, 0, 0, 0}))
            return static_cast<i64>(result::resources);
        destination->clone_source = source.id;
        destination->clone_token = request.token;
        destination->view_stack = request.address;
        destination->copy_cursor = 0x40000000ull;
        child->budget_reserved_pages = parent.user_pages;
    }
    auto rollback = [&](result error) {
        // The ordinary building-child reaper owns every installed page and
        // the unpublished completion. No VM lease crosses this boundary.
        domain_finish(child, process_outcome::killed, -9);
        return static_cast<i64>(error);
    };
    if (begin_local_vm_update(child->cr3, child->vm_update) != memory_result::none)
        return rollback(result::resources);
    const auto transfer = view ? view_user_pages_batch : copy_user_pages_batch;
    const auto copied = transfer(parent.cr3, child->cr3, parent.user_pages,
                                 &child->user_pages, &destination->copy_cursor,
                                 view ? domain::view_batch_pages : domain::clone_batch_pages);
    if (!end_local_vm_update(child->vm_update)) halt();
    child->budget_reserved_pages = parent.user_pages - child->user_pages;
    if (copied != memory_result::none)
        return rollback(copied == memory_result::out_of_memory ? result::resources : result::state);
    if (destination->copy_cursor != (u64{1} << 47)) return static_cast<i64>(result::again);
    if (child->user_pages != parent.user_pages || !files_service_live()) return rollback(result::state);

    auto& primary = main_thread(child);
    vm1_probe_regions[task_index(child)] = vm1_probe_regions[task_index(&parent)];
    child->demand_zero_resident = parent.demand_zero_resident;
    process_areas(child).rekey(vma::kind::stack, thread.tid, primary.tid);
    process_areas(child).rekey(vma::kind::tls, thread.tid, primary.tid);
    process_areas(child).rekey(vma::kind::guard, thread.tid, primary.tid);
    child->heap_break = parent.heap_break;
    child->entry = parent.entry;
    child->initial_stack = view ? request.address : parent.initial_stack;
    child->startup = parent.startup;
    primary.stack_bottom = thread.stack_bottom;
    primary.stack_top = thread.stack_top;
    primary.tls_begin = thread.tls_begin;
    primary.tls_end = thread.tls_end;
    primary.thread_pointer = thread.thread_pointer;
    copy_bytes(primary.fpu_state, thread.fpu_state, sizeof(primary.fpu_state));
    auto* initial = reinterpret_cast<interrupt_frame*>(primary.kernel_stack_top - sizeof(interrupt_frame));
    *initial = saved;
    if (view) initial->rsp = request.address;
    initial->result = 0;
    initial->rflags = (saved.rflags & domain::frame_rflags_allowed) | domain::frame_rflags_fixed;
    if (!domain_return_valid(child, *initial) ||
        (primary.thread_pointer && !domain_pointer_valid(child, primary.thread_pointer)))
        return rollback(result::address);

    // Publish only once, under the scheduler gate. The controller no longer
    // owns an exact or wait-any claim. The broker retains the parent's token.
    destination->clone_source = destination->clone_token = destination->copy_cursor = destination->view_stack = 0;
    if (view) {
        source.view_peer = destination->id;
        destination->view_peer = source.id;
    }
    source.published_token = request.token;
    child->parent = child->cancel_parent = completion.parent = parent.pid;
    child->fork_depth = parent.fork_depth + 1;
    completion.published = true;
    primary.kernel_rsp = reinterpret_cast<u64>(initial);
    primary.state = thread_state::ready;
    child->state = task_state::ready;
    (void)request_reschedule(primary.scheduler_wait.owner_cpu);
    return static_cast<i64>(child->pid);
}
