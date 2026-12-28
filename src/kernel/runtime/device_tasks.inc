// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// The interrupt gate serializes object publication with IRQ delivery and exit.
void granted_memory_release(void*, u64 physical) {
    if (release_user_page(physical) != memory_result::none) halt();
}
bool granted_memory_map(void*, u64 pid, u64 address, u64 physical, bool writable) {
    auto* process = task_by_pid(pid);
    // device_grants holds the full operation reservation until mapped or
    // retained state is published, so only already-published pages grow here.
    if (!process || !process->budget_reserved_pages || process->user_pages >= process_max_pages ||
        !reserve_device_vma(process, address, writable, true))
        return false;
    if (retain_user_page(physical) != memory_result::none) {
        release_device_vma(process, address); return false;
    }
    if (map_page_in(process->cr3, address, physical, {writable, false, true}) != memory_result::none) {
        (void)release_user_page(physical);
        vm_prune_empty_page_tables_in(process->cr3, address);
        release_device_vma(process, address);
        return false;
    }
    ++process->user_pages;
    return true;
}
bool granted_memory_unmap(void*, u64 pid, u64 address) {
    auto* process = task_by_pid(pid);
    u64 physical = 0;
    if (!process) return false;
    const auto result = unmap_page_in(process->cr3, address, &physical);
    if (result == memory_result::not_mapped) return true; // already retired prefix of a failed rollback
    if (result != memory_result::none) return false;
    if (release_user_page(physical) != memory_result::none) halt();
    --process->user_pages;
    vm_prune_empty_page_tables_in(process->cr3, address);
    release_device_vma(process, address);
    return true;
}
bool granted_memory_pinned(void*, u64 pid, u64 begin, u64 end) {
    return pinned_range(task_by_pid(pid), begin, end);
}

void cancel_granted_memory_pins(void*, u64 pid, u64 begin, u64 end) {
    for (auto& thread : threads) {
        if (!thread.process || thread.process->pid != pid ||
            thread.state == thread_state::free || thread.state == thread_state::dead) continue;
        bool overlap = thread.user_pin.overlaps(begin, end);
        for (const auto& pin : thread.ipc_v1_pins) overlap = overlap || pin.overlaps(begin, end);
        if (!overlap) continue;
        if (thread.state == thread_state::running) {
            ipc_v1_unpin(thread); thread.user_pin.clear();
            continue;
        }
        const bool device = thread.wait_kind == thread_wait_kind::device_irq;
        const bool ipc = thread.wait_kind == thread_wait_kind::ipc_v1_call ||
            thread.wait_kind == thread_wait_kind::ipc_v1_receive ||
            thread.wait_kind == thread_wait_kind::ipc_v1_notification ||
            thread.wait_kind == thread_wait_kind::ipc_v1_wait_set;
        if (thread.wait_kind == thread_wait_kind::ipc_v1_call && thread.ipc_v1_call_slot < ipc_v1_max_pending_calls) {
            auto& call = ipc_v1_calls[thread.ipc_v1_call_slot];
            if (call.caller_thread_slot == slot_index(threads, &thread)) call = {};
        }
        if (thread.wait_kind == thread_wait_kind::ipc_v1_receive && thread.ipc_v1_token) {
            for (u32 i = 0; i < ipc_v1_max_pending_calls; ++i) {
                auto& call = ipc_v1_calls[i];
                if (call.state == ipc_v1_call_state::delivered && call.reply_token == thread.ipc_v1_token) {
                    ipc_v1_wake_call(i, static_cast<i64>(ipc_v1_error::closed)); call = {};
                }
            }
        }
        if (thread.wait_kind == thread_wait_kind::join) {
            for (auto& target : threads)
                if (target.process == thread.process && target.tid == thread.wait_target && target.joiner == thread.tid)
                    target.joiner = 0;
        }
        ipc_v1_unpin(thread);
        thread.user_pin.clear();
        // The revoked output is no longer writable: do not run deferred copyout.
        thread.wait_kind = thread_wait_kind::none;
        ready_with(thread, ipc ? static_cast<i64>(ipc_v1_error::address) :
                   (device ? device_fault : thread_error_address));
    }
}

bool device_grant_authorized(void*, u64 issuer, u64 target) {
    if (!active_process() || issuer != active_process()->pid || !active_process()->supervisor || active_process()->closing) return false;
    const auto* child = owned_process(target);
    return child && child->state == task_state::building && !child->closing && !child->replacement_pending &&
           !domains.process_child(child->pid);
}
bool device_bootstrap_authorized(void*, u64 issuer, u64 target) {
#if XOS_USER_CONSOLE
    bool stream = console_pid && issuer == console_pid;
#if XOS_HOST_AGENT
    stream = stream || (host_agent_pid && issuer == host_agent_pid);
#endif
    if (active_process() && stream && active_process()->pid == issuer &&
        target == issuer && active_process()->image_generation == 1 && !active_process()->closing &&
        !active_process()->replacement_pending) return true;
#endif
    return active_process() && files_pid && active_process()->pid == files_pid && issuer == files_pid && target == files_pid &&
        active_process()->block_access && !active_process()->supervisor && !active_process()->closing && !active_process()->replacement_pending;
}
i64 device_inspect_backend(void*, u64 instance, u64 rights, device_grants::description& out) {
    return platform::device_inspect(instance, rights, out);
}
#if XOS_BLOCK_VIRTIO_INSTANCE || XOS_BLOCK_NVME_INSTANCE || XOS_USER_CONSOLE
i64 device_bootstrap_inspect_backend(void*, u64 instance, u64 rights, device_grants::description& out) {
    return platform::device_bootstrap_inspect(instance, rights, out);
}
#endif
bool device_memory_enable_backend(void*, u64 instance) { return platform::device_memory_enable(instance); }
bool device_dma_start_backend(void*, u64 instance) { return platform::device_dma_start(instance); }
bool device_dma_stop_backend(void*, u64 instance) { return platform::device_dma_stop(instance); }
i64 device_dma_allow_backend(void*, u64 instance, u64 physical, u64 bytes, device_dma_direction direction) {
    return platform::device_dma_allow(instance, physical, bytes, direction);
}
bool device_dma_forbid_backend(void*, u64 instance, u64 physical, u64 bytes) {
    return platform::device_dma_forbid(instance, physical, bytes);
}
bool device_dma_revoke_backend(void*, u64 instance) { return platform::device_dma_revoke(instance); }
void device_disable_backend(void*, u64 instance) { platform::device_disable(instance); }
bool device_dma_allocate_backend(void*, u32 pages, u64 alignment, u64& physical) {
    return allocate_contiguous_user_pages(pages, alignment, &physical) == memory_result::none;
}
bool device_page_reserve_backend(void*, u64 pid, u32 pages) {
    auto* process = task_by_pid(pid);
    if (!process || !pages) return false;
    const u64 charged = u64{process->user_pages} + process->budget_reserved_pages;
    if (charged > process_max_pages || pages > process_max_pages - charged ||
        !budget_admit(*process, {0, pages, 0, 0, 0, 0})) return false;
    process->budget_reserved_pages += pages;
    return true;
}
void device_page_release_backend(void*, u64 pid, u32 pages) {
    auto* process = task_by_pid(pid);
    if (!process || pages > process->budget_reserved_pages) halt();
    process->budget_reserved_pages -= pages;
}
bool device_map_backend(void* context, u64 pid, u64 address, u64 physical, bool write, bool dma) {
    if (dma) return granted_memory_map(context, pid, address, physical, write);
    auto* process = task_by_pid(pid);
    if (!process || !process->budget_reserved_pages || process->user_pages >= process_max_pages ||
        !reserve_device_vma(process, address, write, false)) return false;
    if (map_device_page_in(process->cr3, address, physical, write) != memory_result::none) {
        vm_prune_empty_page_tables_in(process->cr3, address);
        release_device_vma(process, address); return false;
    }
    ++process->user_pages; return true;
}
bool device_unmap_backend(void* context, u64 pid, u64 address, bool dma) {
    if (dma) return granted_memory_unmap(context, pid, address);
    auto* process = task_by_pid(pid);
    if (!process) return false;
    const auto result = unmap_page_in(process->cr3, address, nullptr);
    if (result == memory_result::not_mapped) return true;
    if (result != memory_result::none) return false;
    --process->user_pages;
    vm_prune_empty_page_tables_in(process->cr3, address);
    release_device_vma(process, address);
    return true;
}
void device_mask_backend(void*, u8 irq) { platform::irq_mask(irq); }
bool device_unmask_backend(void*, u64 instance, u8 irq) { return platform::device_irq_enable(instance, irq); }
void device_wake_backend(void*, u64 event, i64 result, const device_output& out) {
    for (auto& thread : threads) {
        if ((thread.state == thread_state::blocked || thread.state == thread_state::ready) &&
            thread.wait_kind == thread_wait_kind::device_irq && thread.device_event_token == event) {
            thread.device_result = out;
            ready_with(thread, result);
        }
    }
}
device_grants::backend device_backend{nullptr, device_grant_authorized, device_inspect_backend,
    device_memory_enable_backend, device_dma_start_backend, device_dma_stop_backend, device_disable_backend,
    device_dma_allocate_backend, granted_memory_release, device_map_backend, device_unmap_backend,
    granted_memory_pinned, cancel_granted_memory_pins, device_mask_backend, device_unmask_backend, device_wake_backend,
    device_dma_allow_backend, device_dma_forbid_backend, device_dma_revoke_backend,
    device_page_reserve_backend, device_page_release_backend};
void device_revoke_process(u64 pid) { device_store.revoke_process(device_backend, pid); }

#if XOS_HOST_AGENT
// A sealed service may only return its own last loan. A failed transport
// leaves outstanding frames quarantined until this VM is destroyed.
u32 loan_count, loans[49152];
u64 memory_grant;
i64 device_extent(u64 token, bool lend, device_output& out) {
    if (!host_agent_pid || active_process()->pid != host_agent_pid || !token ||
        token != memory_grant || !device_bootstrap_authorized(nullptr, host_agent_pid, host_agent_pid))
        return device_denied;
    device_output config{};
    if (device_store.query(host_agent_pid, token, device_configuration_index, config)) return device_stale;
    if (lend) {
        if (loan_count == 49152) return device_resources;
        u64 base;
        if (lend_free_extent(&base) != memory_result::none) return device_resources;
        loans[loan_count++] = static_cast<u32>(base >> 20);
        out.offset = base;
        out.length = 1ull << 20;
    } else {
        if (!loan_count) return device_invalid;
        if (release_kernel_pages(u64{loans[loan_count - 1]} << 20, 256) != memory_result::none) return device_io;
        --loan_count;
    }
    return 0;
}
#endif

i64 device_bootstrap_claim(device_output& out, bool memory = false) {
    if (memory) {
#if XOS_HOST_AGENT
        if (!host_agent_pid || !active_process() || active_process()->pid != host_agent_pid) return device_denied;
#else
        return device_denied;
#endif
    }
    if (!active_process() || !device_bootstrap_authorized(nullptr, active_process()->pid, active_process()->pid)) return device_denied;
#if XOS_BLOCK_VIRTIO_INSTANCE || XOS_BLOCK_NVME_INSTANCE || XOS_USER_CONSOLE
    // This configuration comes from the system build, never from the request,
    // executable name, environment, or an untrusted self-reported role.
    auto bootstrap_backend = device_backend;
    bootstrap_backend.authorized = device_bootstrap_authorized;
    // store.grant checks the sealed caller and existing owner before inspect
    // may pause firmware DMA. Repeated claims cannot reset an active grant.
    bootstrap_backend.inspect = device_bootstrap_inspect_backend;
#if XOS_USER_CONSOLE
    if (active_process()->pid == console_pid) {
        const u64 console = platform::console_device_instance();
        if (!console) return device_no_device;
        const device_grant_input serial{console_pid, console, platform::console_device_rights(), 0};
        return device_store.grant(bootstrap_backend, console_pid, serial, out);
    }
#if XOS_HOST_AGENT
    if (active_process()->pid == host_agent_pid) {
        const u64 channel = memory ? platform::memory_device_instance() : platform::host_channel_instance();
        if (!channel) return device_no_device;
        const device_grant_input grant{host_agent_pid, channel,
            device_right_query | device_right_mmio | device_right_dma, 0};
        const auto result = device_store.grant(bootstrap_backend, host_agent_pid, grant, out);
        if (!result && memory) memory_grant = out.token;
        return result;
    }
#endif
    const u64 instance = platform::work_device_instance();
#elif XOS_BLOCK_NVME_INSTANCE
    constexpr u64 instance = XOS_BLOCK_NVME_INSTANCE;
#else
    constexpr u64 instance = XOS_BLOCK_VIRTIO_INSTANCE;
#endif
    if (!instance) return device_no_device;
    const device_grant_input grant{files_pid, instance,
        device_right_query | device_right_mmio | device_right_dma, 0};
    return device_store.grant(bootstrap_backend, files_pid, grant, out);
#else
    (void)out;
    return device_no_device;
#endif
}

union device_input_snapshot {
    device_grant_input grant;
    device_resource_input resource;
    device_map_input map;
    device_dma_input dma;
    device_irq_input irq;
};
i64 read_device_request(interrupt_frame* frame, device_request& request, device_input_snapshot& input) {
    if (frame->second || frame->third || (frame->first & 7)) return device_invalid;
    if (!user_range_ok(frame->first, sizeof(request), false)) return device_fault;
    copy_from_user(&request, frame->first, sizeof(request));
    const auto operation = static_cast<u32>(request.operation);
    if (request.version != 1 || request.size != sizeof(request) || request.flags || request.reserved ||
        operation < 1 || operation > static_cast<u32>(device_operation::pci_boot_entry) || (request.deadline_ns && request.operation != device_operation::irq_wait))
        return device_invalid;
    u32 input_length = 0;
    bool output = false;
    switch (request.operation) {
    case device_operation::grant: input_length = sizeof(device_grant_input); output = true; break;
    case device_operation::memory_claim: case device_operation::lend_extent:
    case device_operation::bootstrap_claim: output = true; break;
    case device_operation::pci_boot_entry:
    case device_operation::query: case device_operation::irq_bind:
        input_length = sizeof(device_resource_input); output = true; break;
    case device_operation::map: input_length = sizeof(device_map_input); output = true; break;
    case device_operation::dma_alloc: input_length = sizeof(device_dma_input); output = true; break;
    case device_operation::irq_wait: input_length = sizeof(device_irq_input); output = true; break;
    case device_operation::irq_ack: input_length = sizeof(device_irq_input); break;
    default: break;
    }
    const bool inventory = request.operation == device_operation::pci_boot_entry;
    const u32 output_length = inventory ? sizeof(device_pci_entry) : output ? sizeof(device_output) : 0;
    if (request.input_length != input_length || request.output_length != output_length ||
        (!input_length && request.input_address) || (!output && request.output_address) ||
        (request.input_address & 7) || (request.output_address & 7) ||
        ((inventory || request.operation == device_operation::grant ||
          request.operation == device_operation::bootstrap_claim || request.operation == device_operation::memory_claim) !=
         (request.object_token == 0))) return device_invalid;
    if (input_length) {
        if (!user_range_ok(request.input_address, input_length, false)) return device_fault;
        copy_from_user(&input, request.input_address, input_length);
    }
    if ((inventory || request.operation == device_operation::query || request.operation == device_operation::irq_bind) &&
        input.resource.reserved) return device_invalid;
    if ((request.operation == device_operation::irq_wait || request.operation == device_operation::irq_ack) &&
        input.irq.reserved) return device_invalid;
    if (output && (!user_range_ok(request.output_address, output_length, true) ||
        !active_thread()->ipc_v1_pins[0].set(request.output_address, output_length))) return device_fault;
    return 0;
}

void* device_authorize_syscall(interrupt_frame* frame) {
    device_request request{};
    device_input_snapshot input{};
    device_output out{};
    i64 result = read_device_request(frame, request, input);
    if (result) { frame->result = static_cast<u64>(result); return frame; }
    const u64 pid = active_process()->pid, token = request.object_token;
    switch (request.operation) {
    case device_operation::pci_boot_entry: {
        const auto* caller = active_process();
        device_pci_entry entry{};
        if (!caller->supervisor || caller->closing || caller->replacement_pending || caller->image_generation != 1)
            result = device_denied;
#if XOS_PC_RUNTIME
        else result = platform::device_pci_boot_entry(input.resource.index, entry);
#else
        else result = device_io;
#endif
        auto& pin = active_thread()->ipc_v1_pins[0];
        if (!pin.active()) result = device_fault;
        if (!result) copy_to_user(request.output_address, &entry, sizeof(entry));
        pin.clear();
        frame->result = static_cast<u64>(result);
        return frame;
    }
    case device_operation::grant: result = device_store.grant(device_backend, pid, input.grant, out); break;
    case device_operation::memory_claim: result = device_bootstrap_claim(out, true); break;
    case device_operation::lend_extent: case device_operation::return_extent:
#if XOS_HOST_AGENT
        result = device_extent(token, request.operation == device_operation::lend_extent, out);
#else
        result = device_denied;
#endif
        break;
    case device_operation::bootstrap_claim: result = device_bootstrap_claim(out); break;
    case device_operation::query: result = device_store.query(pid, token, input.resource.index, out); break;
    case device_operation::map: result = device_store.map(device_backend, pid, token, input.map, out); break;
    case device_operation::unmap: result = device_store.unmap(device_backend, pid, token); break;
    case device_operation::dma_alloc: result = device_store.dma_allocate(device_backend, pid, token, input.dma, out); break;
    case device_operation::dma_release: result = device_store.dma_release(device_backend, pid, token); break;
    case device_operation::irq_bind: result = device_store.irq_bind(device_backend, pid, token, input.resource.index, out); break;
    case device_operation::irq_wait:
        result = device_store.irq_wait(pid, token, input.irq.sequence, out);
        if (result == device_busy) {
            if (!request.deadline_ns || thread_deadline_reached(clock::monotonic_ns(), request.deadline_ns)) result = device_timeout;
            else {
                active_thread()->device_result = {};
                active_thread()->device_event_token = token;
                active_thread()->wait_buffer = request.output_address;
                active_thread()->deadline_ns = request.deadline_ns;
                active_thread()->wait_kind = thread_wait_kind::device_irq;
                arm_thread_wait(*active_thread());
                return schedule(frame);
            }
        }
        break;
    case device_operation::irq_ack: result = device_store.irq_ack(device_backend, pid, token, input.irq.sequence); break;
    case device_operation::revoke: result = device_store.close(device_backend, pid, token, true); break;
    case device_operation::close: result = device_store.close(device_backend, pid, token, false); break;
    }
    if (request.output_length) {
        if (!active_thread()->ipc_v1_pins[0].active()) result = device_fault;
        else { if (result) out = {}; copy_to_user(request.output_address, &out, sizeof(out)); }
        active_thread()->ipc_v1_pins[0].clear();
    }
    frame->result = static_cast<u64>(result); return frame;
}
