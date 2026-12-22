void commit_user_output() {
    if (current_thread->output.commit() != memory_result::none) {
        format::text("[vm] copyout mapping changed before publication\r\n");
        halt();
    }
}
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
void copy_bytes(void* destination, const void* source, u64 length) {
    auto* to = static_cast<u8*>(destination);
    auto* from = static_cast<const u8*>(source);
    for (u64 i = 0; i < length; ++i) { to[i] = from[i]; }
}

void copy_from_user(void* destination, u64 source, u64 length) {
    copy_bytes(destination, reinterpret_cast<const void*>(source), length);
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
    const u64 worker_end = current->thread_arena_base + u64{current->thread_limit} * thread_slot_bytes;
    const bool worker = current->threads_enabled && address >= current->thread_arena_base &&
                        address < worker_end && length <= worker_end - address;
    if (!low && !arena && !device && !worker) { return false; }
    const u64 first = address & ~(page_size - 1);
    const u64 last = (address + length - 1) & ~(page_size - 1);
    if (write) {
        return current_thread->output.prepare(current->cr3, first, last) == memory_result::none;
    }
    for (u64 page = first; page <= last; page += page_size) {
        u64 physical = 0;
        page_permissions permissions{};
        if (query_page(page, &physical, &permissions) != memory_result::none) {
            return false;
        }
        if (!permissions.user) { return false; }
    }
    return true;
}

u32 task_index(process_record* task) {
    return slot_index(tasks, task);
}

void mark_reap(process_record* task) {
    if (task != nullptr) { reap_pending[task_index(task)] = true; }
}

completion_record* completion_for(u64 parent, u64 pid) {
    for (auto& item : completions) {
        if (item.used && item.parent == parent && item.status.pid == pid) { return &item; }
    }
    return nullptr;
}

void ready_with(thread_record& thread, i64 result) {
    auto* saved = reinterpret_cast<interrupt_frame*>(thread.kernel_rsp);
    saved->rax = static_cast<u64>(result);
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
    if (task->pid == files_pid) {
        for (const auto& endpoint : endpoints) {
            if (endpoint.used && endpoint.session_response && endpoint.sender_pid == task->pid) {
                wake_ipc_waiters(endpoint.handle, pipe_error_broken, thread_wait_kind::ipc_receive);
            }
        }
    }
    if (cpu_usage.process == &task->cpu) { cpu_usage.stop(execution_counter()); }
    device_revoke_process(task->pid);
    release_pc_speaker(task);
    revoke_pc_speaker_controller(task);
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
    quarantine_com1(task);
    release_channels(task->pid);
    (void)input_lease.remove(task->pid);
    display_release(task->pid);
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

void deliver_wait(thread_record* thread, interrupt_frame* frame) {
    if (thread->wait_kind == thread_wait_kind::device_irq) {
        if (thread->ipc_v1_pins[0].active() && user_range_ok(thread->wait_buffer, sizeof(device_output), true))
            copy_to_user(thread->wait_buffer, &thread->device_result, sizeof(device_output));
        else frame->rax = static_cast<u64>(device_fault);
        thread->ipc_v1_pins[0].clear();
        thread->device_result = {}; thread->device_event_token = 0;
        thread->wait_kind = thread_wait_kind::none;
        return;
    }
    if (thread->wait_kind == thread_wait_kind::ipc_v1_wait_set) {
        ipc_v1_wait_set_wait request{};
        const u32 count = frame->rax == 0 ? thread->ipc_v1_event_count :
            (frame->rax == static_cast<u64>(ipc_v1_error::buffer_too_small) ? thread->ipc_v1_event_count : 0);
        if (frame->rax == 0 && count == 0) { frame->rax = static_cast<u64>(ipc_v1_error::would_block); }
        if (user_range_ok(thread->ipc_v1_request_address, sizeof(request), true)) {
            copy_from_user(&request, thread->ipc_v1_request_address, sizeof(request));
            request.count_out = count;
            copy_to_user(thread->ipc_v1_request_address, &request, sizeof(request));
            if (frame->rax == 0 && count != 0) {
                copy_to_user(thread->ipc_v1_payload_address, thread->ipc_v1_events,
                             static_cast<u64>(count) * sizeof(ipc_v1_wait_event));
            }
        } else { frame->rax = static_cast<u64>(ipc_v1_error::address); }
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
            request.bits_out = frame->rax == 0 ? thread->ipc_v1_label : 0;
            copy_to_user(thread->ipc_v1_request_address, &request, sizeof(request));
        } else { frame->rax = static_cast<u64>(ipc_v1_error::address); }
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
            if (frame->rax == 0 && thread->ipc_v1_phase == static_cast<u32>(ipc_v1_call_phase::replied) &&
                thread->ipc_v1_length != 0) {
                copy_ipc_payload(reinterpret_cast<void*>(thread->ipc_v1_reply_address),
                                 thread->ipc_v1_payload, thread->ipc_v1_length);
            }
        } else { frame->rax = static_cast<u64>(ipc_v1_error::address); }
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
            (frame->rax != 0 || user_range_ok(thread->ipc_v1_payload_address, thread->ipc_v1_length, true));
        if (thread->ipc_v1_wait_action == static_cast<u32>(ipc_v1_action::reply_receive)) {
            ipc_v1_reply_receive request{};
            valid = user_range_ok(thread->ipc_v1_request_address, sizeof(request), true) &&
                (frame->rax != 0 || user_range_ok(thread->ipc_v1_payload_address, thread->ipc_v1_length, true));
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
        if (valid && frame->rax == 0 && thread->ipc_v1_length != 0) {
            copy_ipc_payload(reinterpret_cast<void*>(thread->ipc_v1_payload_address), thread->ipc_v1_payload, thread->ipc_v1_length);
        }
        if (!valid) { frame->rax = static_cast<u64>(ipc_v1_error::address); }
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
    if (item == nullptr) { frame->rax = static_cast<u64>(process_error_denied); }
    else if (!item->ready) { frame->rax = static_cast<u64>(process_error_state); }
    else if (user_range_ok(thread->wait_buffer, sizeof(process_status), true)) {
        copy_to_user(thread->wait_buffer, &item->status, sizeof(process_status));
        thread->process->child_cpu.include(item->cpu);
        *item = completion_record{};
        frame->rax = 0;
    } else { frame->rax = static_cast<u64>(process_error_invalid); }
    thread->user_pin.clear();
    thread->wait_kind = thread_wait_kind::none;
    thread->wait_target = 0;
    wake_process_waiters(thread->process->pid);
}

process_record* owned_process(u64 handle) {
    if (current == nullptr) { return nullptr; }
    for (auto& task : tasks) {
        if (task.state != task_state::free && task.pid == handle && task.parent == current->pid) {
            // SL1: a parent holding identity-carried create authority may operate
            // on its own building children even when legacy spawn_depth is 0.
            if (current->supervisor || current->spawn_depth != 0 || current->can_create ||
                (task.state == task_state::building && task.replacement_pending)) { return &task; }
            return nullptr;
        }
    }
    return nullptr;
}
endpoint_record* endpoint_for(u64 handle) {
    if (handle == 0 || handle > 0xffffffffull) { return nullptr; }
    for (auto& endpoint : endpoints) {
        if (endpoint.used && endpoint.handle == handle) { return &endpoint; }
    }
    return nullptr;
}
process_record* task_by_pid(u64 pid) {
    for (auto& task : tasks) {
        if (task.state != task_state::free && task.pid == pid) { return &task; }
    }
    return nullptr;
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

void* wait_syscall(interrupt_frame* frame) {
    i64 result = process_error_invalid;
    const u64 first = frame->rdi, second = frame->rsi, third = frame->rdx;
    switch (frame->rax) {
case sys_process_wait: {
        if ((third & ~(process_wait_nonblocking | process_wait_any)) != 0 ||
            ((third & process_wait_any) != 0 && first != 0)) { break; }
        if (!user_range_ok(second, sizeof(process_status), true)) { break; }
        const bool any = (third & process_wait_any) != 0;
        bool has_children = false;
        completion_record* item = any ? next_process_completion(current->pid, has_children)
            : completion_for(current->pid, first);
        if (item == nullptr && (!any || !has_children)) { result = process_error_denied; break; }
        if ((item == nullptr || !item->ready) && (third & process_wait_nonblocking) != 0) {
            result = process_error_would_block; break;
        }
        // A woken waiter still owns the completion until deliver_wait copies it.
        if (!any && process_completion_claimed(current->pid, first)) {
            result = thread_error_busy; break;
        }
        if (item != nullptr && item->ready) {
            copy_to_user(second, &item->status, sizeof(process_status));
            current->child_cpu.include(item->cpu);
            *item = completion_record{}; result = 0;
            wake_process_waiters(current->pid);
        } else {
            if (!any) {
                process_record* child = owned_process(first);
                if (child == nullptr || child->state == task_state::building) { result = process_error_state; break; }
            }
            if (!current_thread->user_pin.set(second, sizeof(process_status))) { result = thread_error_busy; break; }
            commit_user_output();
            current_thread->wait_target = any ? 0 : first; current_thread->wait_buffer = second;
            current_thread->wait_kind = thread_wait_kind::process;
            current_thread->state = thread_state::blocked; frame->rax = 0;
            if (process_trace_enabled) {
                format::text("[process] event=wait_blocked parent="); format::decimal(current->pid);
                format::text(" child="); format::decimal(first); format::text("\r\n");
            }
            return schedule(frame);
        }
        break;
    }

    }
    frame->rax = static_cast<u64>(result);
    return frame;
}

void* ipc_wait_syscall(interrupt_frame* frame) {
    i64 result = process_error_invalid;
    const u64 first = frame->rdi, second = frame->rsi, third = frame->rdx;
    switch (frame->rax) {
case sys_ipc_wait: {
        const auto mode = static_cast<ipc_wait_mode>(second);
        const bool file_reply = mode == ipc_wait_mode::file_reply_until;
        const bool generic_deadline = mode == ipc_wait_mode::receive_until || mode == ipc_wait_mode::send_until;
        if (file_reply ? third == 0 : (!generic_deadline && (third != 0 || mode > ipc_wait_mode::try_send))) { break; }
        auto* endpoint = endpoint_for(first);
        if (endpoint == nullptr ||
            (file_reply ? (!endpoint->session_response || endpoint->owner_pid != current->pid ||
                           current->session_response_handle != first || current->recv_handle != first ||
                           endpoint->sender_pid != files_pid)
                        : !endpoint->generic)) {
            result = process_error_denied; break;
        }
        const bool receiving = file_reply || mode == ipc_wait_mode::receive || mode == ipc_wait_mode::try_receive ||
                               mode == ipc_wait_mode::receive_until;
        const bool nonblocking = mode == ipc_wait_mode::try_receive || mode == ipc_wait_mode::try_send;
        if ((receiving && endpoint->receiver_pid != current->pid) ||
            (!receiving && endpoint->sender_pid != current->pid)) {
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
        current_thread->wait_kind = receiving ? thread_wait_kind::ipc_receive : thread_wait_kind::ipc_send;
        current_thread->wait_target = endpoint->handle;
        current_thread->deadline_ns = third;
        current_thread->state = thread_state::blocked;
        frame->rax = 0;
        return schedule(frame);
    }

    }
    frame->rax = static_cast<u64>(result);
    return frame;
}
