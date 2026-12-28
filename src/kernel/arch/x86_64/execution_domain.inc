// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Included in the existing task implementation; identities/lifecycle are common.
namespace domain = execution_domain;
static u8 domain_buffer[domain::copy_limit];
static domain::frame_state domain_frame;
static user_copyout domain_output;
static u32 domain_traced_cpus, domain_traced_wake_pairs;
static u32 domain_activity_traced_cpus;
static u32 domain_frames_traced_pairs;

void domain_notify_activity(u64 binding, i64 result) {
    for (auto& thread : threads) {
        if (thread.state == thread_state::blocked &&
            thread.wait_kind == thread_wait_kind::execution_activity && thread.wait_target == binding)
            ready_with(thread, result);
    }
}
void domain_finish(process_record* target, process_outcome outcome, i64 code);
void domain_retire(execution_binding& item) {
    const u64 binding = item.id;
    domains.detach_view(item);
    item = {};
    domain_notify_activity(binding, static_cast<i64>(domain::result::stale));
    // A snapshot is still owned by the controller until publication. Retire
    // it explicitly if the blocked source times out or loses its binding.
    if (auto* staging = domains.copying_from(binding)) {
        auto* child = task_by_pid(staging->target);
        if (child) domain_finish(child, process_outcome::killed, -9);
    }
}
void domain_finish_wait(thread_record& thread, i64 result) {
    if (thread.domain_request.wait.claim()) ready_with(thread, result);
}
void domain_invalidate_word_waits(process_record* target, u64 page) {
    for (auto& thread : threads) {
        const auto& wait = thread.domain_request.wait;
        if (thread.process == target && wait.waiting_on_word() && (wait.address & ~(page_size - 1)) == page)
            domain_finish_wait(thread, wait.invalid_value);
    }
}

void domain_finish(process_record* target, process_outcome outcome, i64 code) {
    // An unstarted child has no published wait result, exactly like abort.
    if (target->state == task_state::building && target->completion_slot) {
        completions[target->completion_slot-1] = {};
        target->completion_slot = 0;
    }
    finish_task(target,outcome,code);
}
void domain_release(process_record* process) {
    for (auto& item : domains.slots) {
        if (!item.id || (item.target != process->pid && item.controller != process->pid && item.broker != process->pid)) continue;
        const u64 target_pid = item.target;
        domain_retire(item);
        if (target_pid != process->pid) {
            auto* target = task_by_pid(target_pid);
            if (target) domain_finish(target, process_outcome::killed, -9);
        }
    }
}
void domain_expire() {
    const u64 now = clock::monotonic_ns();
    for (auto& thread : threads) {
        const auto& wait = thread.domain_request.wait;
        if (wait.parked && wait.deadline_ns != domain::deadline_infinite && now >= wait.deadline_ns)
            domain_finish_wait(thread, wait.timeout_value);
        if (thread.state == thread_state::blocked && thread.wait_kind == thread_wait_kind::execution_activity &&
            thread.deadline_ns != domain::deadline_infinite && now >= thread.deadline_ns)
            ready_with(thread, static_cast<i64>(domain::result::timeout));
        const auto& request = thread.domain_request;
        if (!request.binding || !request.trapped || now < request.deadline_ns) continue;
        auto* item = domains.find(request.binding);
        if (!item) continue;
        const u64 pid = item->target;
        domain_retire(*item);
        auto* target = task_by_pid(pid);
        if (target) domain_finish(target, process_outcome::killed, -9);
    }
}
bool domain_return_valid(process_record* target, const interrupt_frame& frame) {
    // The execution domain additionally requires resident low-window RX code
    // and writable stack space for the saved or broker-provided context.
    u64 physical = 0;
    page_permissions permissions{};
    return valid_user_return(target, frame) &&
        space_range_ok(target->cr3, frame.instruction, 1, false) &&
        query_page_in(target->cr3, frame.instruction & ~(page_size - 1), &physical, &permissions) == memory_result::none &&
        permissions.executable && !permissions.writable && frame.rsp >= process_user_begin + 8 &&
        space_range_ok(target->cr3, frame.rsp - 8, 8, true);
}
bool domain_shape(domain::request request) {
    if (request.version != 1 || request.size != sizeof(request) || request.reserved) return false;
    request.version = request.size = 0;
    switch (request.action) {
    case domain::operation::query:
        if (request.flags > domain::query_extended) return false;
        request.flags = 0;
        break;
    case domain::operation::bind:
        if ((request.flags > domain::bind_process_child && request.flags != domain::bind_image) ||
            (request.flags == domain::bind_contexts ? (!request.length || request.length > domain::context_limit)
                                                    : request.length != 0)) return false;
        request.flags = 0; request.length = request.target_pid = request.broker_pid = request.timeout_ns = 0; break;
    case domain::operation::query_contexts: case domain::operation::query_waits:
    case domain::operation::query_frames: case domain::operation::query_interrupts:
    case domain::operation::query_deadlines: case domain::operation::query_updates:
    case domain::operation::query_shared_pages: case domain::operation::query_processes:
    case domain::operation::query_images: case domain::operation::query_process_views: break;
    case domain::operation::process_view:
        if (!request.value || !request.address) return false;
        request.binding = request.token = request.value = request.address = 0; break;
    case domain::operation::process_replace:
        if (!request.value || request.length != sizeof(process_entry)) return false;
        request.binding = request.token = request.value = request.buffer = request.length = 0; break;
    case domain::operation::process_clone:
        if (!request.value) return false;
        request.binding = request.token = request.value = 0; break;
    case domain::operation::process_wait:
        if (!request.target_pid || request.length != sizeof(process_status)) return false;
        request.binding = request.token = request.target_pid = request.buffer = request.length = 0; break;
    case domain::operation::context_delay:
        request.binding = request.token = request.timeout_ns = request.value = 0; break;
    case domain::operation::wait_activity:
        request.binding = request.timeout_ns = 0; break;
    case domain::operation::context_prepare: case domain::operation::context_park:
    case domain::operation::word_update_wake:
    case domain::operation::context_snapshot: case domain::operation::context_restore:
        request.binding = request.token = request.buffer = request.length = 0; break;
    case domain::operation::context_wake:
        if (request.length > 0xffffffffull) return false;
        request.binding = request.token = request.address = request.length = 0; break;
    case domain::operation::word_atomic:
        if (request.flags > domain::word_compare_exchange || request.value > 0xffffffffull ||
            request.length > 0xffffffffull || (request.flags != domain::word_compare_exchange && request.length) ||
            (request.flags == domain::word_load && request.value)) return false;
        request.flags = 0; request.binding = request.token = request.address = request.length = request.value = 0; break;
    case domain::operation::context_start: case domain::operation::context_abort: case domain::operation::context_finish:
        request.binding = request.token = request.value = 0; break;
    case domain::operation::context_interrupt:
        if (!request.value) return false;
        request.binding = request.value = 0; break;
    case domain::operation::confirm: case domain::operation::receive: case domain::operation::revoke:
    case domain::operation::receive_interrupts:
        request.binding = 0; break;
    case domain::operation::copy:
        if (request.flags > 1) return false;
        request.flags = 0; request.binding = request.token = request.address = request.buffer = request.length = 0; break;
    case domain::operation::complete:
        if (request.flags > 1) return false;
        request.flags = 0; request.binding = request.token = request.value = 0; break;
    case domain::operation::page_map:
        if (request.flags && (request.flags != domain::map_initial_none || request.value)) return false;
        request.flags = 0; request.binding = request.token = request.address =
            request.buffer = request.length = request.value = 0; break;
    case domain::operation::page_protect:
        if (request.flags) return false;
        request.flags = 0; request.binding = request.token = request.address = request.value = 0; break;
    case domain::operation::page_share:
        if (request.flags & ~domain::share_writable) return false;
        request.flags = 0; request.binding = request.token = request.address = request.buffer = request.value = 0; break;
    case domain::operation::backing_release:
        if (!request.binding) return false;
        request.binding = request.address = 0; break;
    case domain::operation::backing_create:
    case domain::operation::page_remove: case domain::operation::thread_pointer:
        if (request.flags) return false;
        request.flags = 0; request.binding = request.token = request.address = 0; break;
    default: return false;
    }
    request.action = domain::operation::query;
    const auto* bytes = reinterpret_cast<const u8*>(&request);
    for (u32 i=0; i<sizeof(request); ++i) if (bytes[i]) return false;
    return true;
}
void domain_transfer(u64 space, u64 address, u8* buffer, u64 length, bool write) {
    while (length) {
        u64 physical = 0; page_permissions permissions{};
        (void)query_page_in(space, address & ~(page_size-1), &physical, &permissions);
        const u64 offset = address & (page_size-1);
        const u64 amount = length < page_size-offset ? length : page_size-offset;
        auto* bytes = static_cast<u8*>(physical_pointer(physical + offset));
        if (write) copy_bytes(bytes, buffer, amount); else copy_bytes(buffer, bytes, amount);
        address += amount; buffer += amount; length -= amount;
    }
}
bool domain_pointer_valid(process_record* target,u64 address) {
    constexpr u64 low_begin=0x40000000ull,low_end=0x80000000ull;
    return !(address&15) && address>=low_begin && address<=low_end-16 &&
        space_range_ok(target->cr3,address,16,true);
}
u32* domain_word_pointer(process_record* target, u64 address, bool write, u64& physical_page) {
    if ((address & 3) || address < 0x40000000ull || address > 0x80000000ull - sizeof(u32) ||
        !space_range_ok(target->cr3, address, sizeof(u32), write)) return nullptr;
    const auto area = process_areas(target).find(address);
    if (!area.end || !area.committed ||
        (area.type != vma::kind::image && area.type != vma::kind::stack)) return nullptr;
    page_permissions permissions{};
    if (query_page_in(target->cr3, address & ~(page_size - 1), &physical_page, &permissions) != memory_result::none ||
        !permissions.user || (write && !permissions.writable)) return nullptr;
    return static_cast<u32*>(physical_pointer(physical_page + (address & (page_size - 1))));
}
u32 domain_wake_word(process_record* target, u64 binding, u64 address, u64 physical, u32 limit) {
    u32 count = 0;
    while (count < limit) {
        thread_record* oldest = nullptr;
        for (auto& peer : threads) {
            const auto& wait = peer.domain_request.wait;
            if (peer.process == target && peer.domain_request.binding == binding && wait.waiting_on_word() &&
                wait.address == address && wait.physical_page == physical &&
                (!oldest || wait.order < oldest->domain_request.wait.order)) oldest = &peer;
        }
        if (!oldest) break;
        domain_finish_wait(*oldest, oldest->domain_request.wait.wake_value);
        ++count;
    }
    return count;
}
void domain_abort_context(thread_record& child) {
    if(child.state!=thread_state::reserved || thread_on_cpu(&child)) halt();
    if(child.kernel_stack_top && release_page(physical_address(reinterpret_cast<void*>(
        child.kernel_stack_top-kernel_stack_bytes)))!=memory_result::none) halt();
    child=thread_record{};
}
void domain_abort_prepared(process_record* target,u64 token) {
    for(auto& peer:threads) if(peer.process==target && peer.state==thread_state::reserved &&
        peer.domain_request.prepared_from==token) domain_abort_context(peer);
}

// Both kinds of park retire the trap token and its watchdog. Only word
// waits participate in address lookup, page invalidation and FIFO wake.
domain::result domain_park(thread_record& thread, interrupt_frame& saved, execution_wait wait) {
    auto& pending = thread.domain_request;
    if (thread.state != thread_state::blocked || thread.wait_kind != thread_wait_kind::execution_domain ||
        thread.wake_generation || pending.wait.parked)
        return domain::result::state;
    if (wait.deadline_ns != domain::deadline_infinite && clock::monotonic_ns() >= wait.deadline_ns)
        return domain::result::timeout;
    if (thread.scheduler_wait.generation == ~u64{0}) return domain::result::resources;
    if (wait.kind == domain::event_kind::word_wait) {
        if (!next_wait_order) return domain::result::resources;
        wait.order = next_wait_order++;
    }
    saved.rflags = (saved.rflags & domain::frame_rflags_allowed) | domain::frame_rflags_fixed;
    domain_abort_prepared(thread.process, pending.token);
    pending.resume();
    pending.wait = wait;
    thread.wait_kind = thread_wait_kind::execution_park;
    arm_thread_wait(thread);
    return domain::result::ok;
}

domain::result domain_capture_interrupt(execution_binding& item, thread_record& thread,
                                        interrupt_frame& saved, domain::event_kind kind) {
    auto& pending = thread.domain_request;
    const bool parked = kind == domain::event_kind::word_wait || kind == domain::event_kind::deadline_wait;
    if (pending.trapped || (parked && (!pending.wait.parked || pending.wait.kind != kind || thread.wake_generation)))
        return domain::result::state;
    if (!domain_return_valid(thread.process, saved)) return domain::result::address;
    if (thread.scheduler_wait.generation == ~u64{0}) return domain::result::resources;
    const u64 token = domains.issue_token();
    if (!pending.capture(token, clock::monotonic_ns(), item.timeout_ns, kind))
        return domain::result::resources;

    // Retire the old generation and remove the waiter before publishing
    // activity. A later wake/timeout can neither select the old waiter nor
    // complete the new capture.
    if (parked) pending.wait = {};
    thread.kernel_rsp = reinterpret_cast<u64>(&saved);
    thread.wait_kind = thread_wait_kind::execution_domain;
    arm_thread_wait(thread);
    domain_notify_activity(item.id, 0);
    if (process_trace_enabled) {
        format::text("[domain] event=interrupt_capture kind=");
        format::decimal(static_cast<u32>(kind));
        format::text(" cpu="); format::decimal(current_cpu_id());
        format::text(" owner="); format::decimal(thread.scheduler_wait.owner_cpu);
        format::text(" tid="); format::decimal(thread.tid); format::text("\r\n");
    }
    return domain::result::ok;
}

// kernel_gate protects the complete saved frame. For an outgoing context
// FPU save has already run. For an incoming context owner dispatch has not
// switched address spaces or loaded any of its live state yet.
bool domain_capture_scheduled(thread_record& thread, interrupt_frame& saved) {
    auto& pending = thread.domain_request;
    if (!pending.interrupt_requested || thread.process->closing) return false;
    auto* item = domains.find(pending.binding);
    if (!item || !item->confirmed || item->target != thread.process->pid ||
        item->target_generation != thread.process->image_generation) {
        pending.interrupt_requested = false;
        return false;
    }
    if (domain_capture_interrupt(*item, thread, saved, domain::event_kind::running) != domain::result::ok) {
        // The accepted capture cannot produce a restorable frame.
        domain_retire(*item);
        domain_finish(thread.process, process_outcome::killed, -9);
    }
    return true;
}

domain::result domain_request_interrupt(execution_binding& item, process_record& target, u64 tid) {
    using result = domain::result;
    if (!item.confirmed || target.state == task_state::building || target.closing ||
        target.continuation.active()) return result::state;
    for (auto& thread : threads) {
        if (thread.process != &target || thread.tid != tid || thread.domain_request.binding != item.id)
            continue;
        auto& pending = thread.domain_request;
        if (thread.state == thread_state::free || thread.state == thread_state::dead) return result::stale;
        if (thread.state == thread_state::reserved) return result::state;
        // An existing broker-owned event already provides a dispatch point.
        if (pending.trapped || pending.interrupt_requested) return result::ok;
        if (thread.state == thread_state::blocked) {
            const bool parked = thread.wait_kind == thread_wait_kind::execution_park;
            const bool broker_wait = thread.wait_kind == thread_wait_kind::execution_domain;
            if (parked && pending.wait.parked) {
                auto& saved = *reinterpret_cast<interrupt_frame*>(thread.kernel_rsp);
                return domain_capture_interrupt(item, thread, saved, pending.wait.kind);
            }
            // The owner still has to publish a claimed wait result or broker
            // completion. Capture only after it has made the frame runnable.
            if ((!parked && !broker_wait) || !thread.wake_generation ||
                thread.wake_generation != thread.scheduler_wait.generation)
                return result::state;
        }
        if (thread.scheduler_wait.generation == ~u64{0} || domains.next_token >= (u64{1} << 63))
            return result::resources;
        pending.interrupt_requested = true;
        if (thread.scheduler_wait.owner_cpu != current_cpu_id())
            (void)request_reschedule(thread.scheduler_wait.owner_cpu);
        return result::ok;
    }
    return result::stale;
}

bool domain_backing_address(u64 address) {
    return !(address & (page_size - 1)) &&
        address >= anonymous_vm::arena_begin && address < anonymous_vm::arena_end;
}

domain::result domain_find_backing(u64 binding, u64 address, vma::area& source) {
    if (!domain_backing_address(address)) return domain::result::address;
    source = process_areas(active_process()).find(address);
    if (source.type != vma::kind::domain_backing || !source.committed) return domain::result::address;
    return source.owner == binding ? domain::result::ok : domain::result::denied;
}

// The source and each view own one ordinary user-page reference. Only the
// source allocates a page. Publication of the fresh leaf is the last step
// that can fail, and teardown can release the PTEs in either order.
domain::result domain_install_shared(process_record* owner, u64 binding, u64 address,
                                     vma::kind type, u8 protection, u64 physical) {
    using result = domain::result;
    auto& areas = process_areas(owner);
    if (owner->closing || owner->continuation.active() || areas.find(address).end) return result::state;
    if (owner->user_pages + owner->budget_reserved_pages >= process_max_pages ||
        !budget_admit(*owner, {0, 1, 0, 0, 0, 0})) return result::resources;
    const auto inserted = areas.insert({address, address + page_size, binding, type, protection, true});
    if (inserted) return inserted == anonymous_vm::resources ? result::resources : result::state;
    const bool create = type == vma::kind::domain_backing;
    auto status = create ? allocate_user_page(&physical) : retain_user_page(physical);
    if (status == memory_result::none) {
        if (create) {
            auto* bytes = static_cast<u8*>(physical_pointer(physical));
            for (u32 i = 0; i < page_size; ++i) bytes[i] = 0;
        }
        status = vm_prepare_page_in(owner->cr3, address);
        if (status == memory_result::none)
            status = vm_install_page_in(owner->cr3, address, physical, static_cast<vm_page_protection>(protection));
        if (status == memory_result::none) {
            ++owner->user_pages;
            return result::ok;
        }
        if (release_user_page(physical) != memory_result::none) halt();
        vm_prune_empty_page_tables_in(owner->cr3, address);
    }
    if (areas.erase(address, page_size, type, binding)) halt();
    return status == memory_result::already_mapped ? result::state : result::resources;
}

domain::result domain_remove_page(process_record* owner, u64 address, const vma::area& area) {
    using result = domain::result;
    auto& areas = process_areas(owner);
    if (owner->closing || owner->continuation.active() || pinned_range(owner, address, address + page_size))
        return result::state;
    // Preflight the possible split. A failed shootdown leaves the VMA,
    // physical reference and charge untouched under the kernel gate.
    if (!areas.can_erase(address, page_size, area.type, area.owner)) return result::resources;
    u64 physical = 0;
    const auto removed = vm_remove_page_in(owner->cr3, address, &physical);
    if (removed != memory_result::none)
        return removed == memory_result::out_of_memory ? result::resources : result::address;
    if (area.type != vma::kind::domain_backing) domain_invalidate_word_waits(owner, address);
    if (areas.erase(address, page_size, area.type, area.owner) ||
        release_user_page(physical) != memory_result::none || !owner->user_pages) halt();
    --owner->user_pages;
    return result::ok;
}

#include "execution_processes.inc"
#include "execution_images.inc"

i64 domain_call(interrupt_frame* frame) {
    using result = domain::result;
    domain::request request{};
    if (frame->third || (frame->first & 7)) return static_cast<i64>(result::shape);
    if (!user_range_ok(frame->first, sizeof(request), false)) return static_cast<i64>(result::address);
    copy_from_user(&request, frame->first, sizeof(request));
    const u32 query_flags = request.flags;
    if (!domain_shape(request)) return static_cast<i64>(result::shape);
    const bool receiving = request.action == domain::operation::receive ||
                           request.action == domain::operation::receive_interrupts;
    if (request.action != domain::operation::query && !receiving &&
        request.action != domain::operation::query_contexts && request.action != domain::operation::query_waits &&
        request.action != domain::operation::query_frames && request.action != domain::operation::query_interrupts &&
        request.action != domain::operation::query_deadlines && request.action != domain::operation::query_updates &&
        request.action != domain::operation::query_shared_pages &&
        request.action != domain::operation::query_processes && request.action != domain::operation::query_images &&
        request.action != domain::operation::query_process_views &&
        frame->second)
        return static_cast<i64>(result::shape);
    if (request.action == domain::operation::query) {
        domain::information output{1,sizeof(output),0,1,
            static_cast<u32>(1u | (query_flags ? domain::feature_controlled_memory : 0)),
            domain::bindings_system,domain::bindings_per_broker,
            domain::copy_limit,domain::request_copy_limit,domain::timeout_limit_ns,0};
        if ((frame->second & 7) || !user_range_ok(frame->second,sizeof(output),true)) return static_cast<i64>(result::address);
        copy_to_user(frame->second,&output,sizeof(output)); return 0;
    }
    if (request.action == domain::operation::query_contexts) {
        domain::information_contexts output{{2,sizeof(output),0,1,
            1u | domain::feature_controlled_memory | domain::feature_contexts,
            domain::bindings_system,domain::bindings_per_broker,domain::copy_limit,
            domain::request_copy_limit,domain::timeout_limit_ns,0},
            system_thread_capacity,domain::context_limit,1,sizeof(domain::context_seed),{0,0}};
        if ((frame->second & 7) || !user_range_ok(frame->second,sizeof(output),true)) return static_cast<i64>(result::address);
        copy_to_user(frame->second,&output,sizeof(output)); return 0;
    }
    if (request.action == domain::operation::query_waits) {
        domain::information_waits output{{{3,sizeof(output),0,1,
            1u | domain::feature_controlled_memory | domain::feature_contexts | domain::feature_waits,
            domain::bindings_system,domain::bindings_per_broker,domain::copy_limit,
            domain::request_copy_limit,domain::timeout_limit_ns,0},
            system_thread_capacity,domain::context_limit,1,sizeof(domain::context_seed),{0,0}},
            sizeof(domain::wait_seed),1,0};
        if ((frame->second & 7) || !user_range_ok(frame->second,sizeof(output),true)) return static_cast<i64>(result::address);
        copy_to_user(frame->second,&output,sizeof(output)); return 0;
    }
    const bool process_views = request.action == domain::operation::query_process_views;
    const bool images = process_views || request.action == domain::operation::query_images;
    const bool processes = images || request.action == domain::operation::query_processes;
    const bool shared_pages = processes || request.action == domain::operation::query_shared_pages;
    const bool updates = shared_pages || request.action == domain::operation::query_updates;
    const bool deadlines = updates || request.action == domain::operation::query_deadlines;
    if (request.action == domain::operation::query_frames ||
        request.action == domain::operation::query_interrupts || deadlines) {
        domain::information_frames output{{{{4,sizeof(output),0,1,31,
            domain::bindings_system,domain::bindings_per_broker,domain::copy_limit,
            domain::request_copy_limit,domain::timeout_limit_ns,0},
            system_thread_capacity,domain::context_limit,1,sizeof(domain::context_seed),{0,0}},
            sizeof(domain::wait_seed),1,0}, sizeof(domain::frame_state),512,domain::frame_mxcsr_mask,0};
        if (request.action == domain::operation::query_interrupts || deadlines) {
            auto& base = output.base.base.base;
            base.version = process_views ? 11 : images ? 10 : processes ? 9 : shared_pages ? 8 : updates ? 7 : deadlines ? 6 : 5;
            base.size = process_views ? sizeof(domain::information_process_views) :
                        images ? sizeof(domain::information_images) :
                        processes ? sizeof(domain::information_processes) :
                        shared_pages ? sizeof(domain::information_shared_pages) :
                        updates ? sizeof(domain::information_updates) :
                        deadlines ? sizeof(domain::information_deadlines) : sizeof(domain::information_interrupts);
            base.features |= domain::feature_interrupts;
            if (deadlines) base.features |= domain::feature_deadlines;
            if (updates) base.features |= domain::feature_updates;
            if (shared_pages) base.features |= domain::feature_shared_pages | domain::feature_initial_none;
            if (processes) base.features |= domain::feature_processes;
            if (images) base.features |= domain::feature_images;
            if (process_views) base.features |= domain::feature_process_views;
            const domain::information_interrupts expanded{output, sizeof(domain::interrupt_event), 1, 0};
            if ((frame->second & 15) || !user_range_ok(frame->second, base.size, true))
                return static_cast<i64>(result::address);
            const domain::information_shared_pages pages{
                {{expanded, domain::deadline_infinite, domain::event_kind::deadline_wait, 0},
                 sizeof(domain::update_seed), 2, 0},
                page_size, domain::share_writable, 0};
            const domain::information_images image_profile{
                {pages, domain::clone_batch_pages, sizeof(process_status), 0},
                sizeof(process_entry), domain::bind_image, 0};
            const domain::information_process_views profile{image_profile, domain::view_batch_pages,
                                                            domain::view_stack_alignment, 0};
            copy_to_user(frame->second, &profile, base.size);
            return 0;
        }
        if ((frame->second & 15) || !user_range_ok(frame->second,sizeof(output),true)) return static_cast<i64>(result::address);
        copy_to_user(frame->second,&output,sizeof(output)); return 0;
    }
    if (request.action == domain::operation::bind) {
        auto* target = owned_process(request.target_pid);
        auto* broker = owned_process(request.broker_pid);
        if (!target || !broker || target == broker || broker == active_process() || target == active_process())
            return static_cast<i64>(result::denied);
        if (active_process()->threads_enabled || broker->threads_enabled || target->threads_enabled ||
            active_process()->threads_prepared || broker->threads_prepared || target->threads_prepared ||
            active_process()->closing || broker->closing || target->state != task_state::building ||
            broker->state == task_state::building || broker->state == task_state::dead ||
            target->fork_pending || target->replacement_pending || target->can_create || target->spawn_depth ||
            target->block_access || target->supervisor || target->io_window_length || target->pc_speaker_io || target->pc_speaker_controller ||
            domains.target(target->pid) || domains.target(broker->pid) || domains.actor(target->pid))
            return static_cast<i64>(result::state);
        const bool image = request.flags == domain::bind_image;
        const bool staged = image || request.flags == domain::bind_process_child;
        if (staged && !domain_staging_child(*target, image))
            return static_cast<i64>(result::state);
        if (!request.timeout_ns || request.timeout_ns > domain::timeout_limit_ns) return static_cast<i64>(result::shape);
        auto* item = domains.reserve(broker->pid);
        if (!item) return static_cast<i64>(result::resources);
        item->controller=active_process()->pid; item->controller_generation=active_process()->image_generation;
        item->broker=broker->pid; item->broker_generation=broker->image_generation;
        item->target=target->pid; item->target_generation=target->image_generation;
        item->timeout_ns=request.timeout_ns;
        item->process_child=staged;
        item->image_stage=image;
        item->multiple_contexts=request.flags == domain::bind_contexts;
        item->contexts=item->multiple_contexts ? static_cast<u32>(request.length) : 1;
        if (item->multiple_contexts) {
            target->threads_enabled = true;
            target->thread_limit = item->contexts;
        }
        main_thread(target).domain_request = execution_request{};
        main_thread(target).domain_request.binding = item->id;
        main_thread(target).domain_request.borrowed_memory = item->multiple_contexts;
        return static_cast<i64>(item->id);
    }
    if (request.action == domain::operation::backing_release) {
        // The source can outlive the binding. Its local VMA records the
        // original binding identity and cannot be inherited through fork.
        vma::area source{};
        const auto found = domain_find_backing(request.binding, request.address, source);
        if (found != result::ok) return static_cast<i64>(found);
        return static_cast<i64>(domain_remove_page(active_process(), request.address, source));
    }
    auto* item = domains.find(request.binding);
    if (!item) return static_cast<i64>(result::stale);
    const bool broker = item->broker == active_process()->pid && item->broker_generation == active_process()->image_generation;
    const bool controller = item->controller == active_process()->pid && item->controller_generation == active_process()->image_generation;
    if (!broker && !(request.action == domain::operation::revoke && controller)) return static_cast<i64>(result::denied);
    auto* target = task_by_pid(item->target);
    if (!target || target->image_generation != item->target_generation) return static_cast<i64>(result::stale);
    if (request.action == domain::operation::revoke) {
        domain_retire(*item); domain_finish(target,process_outcome::killed,-9); return 0;
    }
    if (request.action == domain::operation::confirm) {
        if (item->confirmed || target->state != task_state::building) return static_cast<i64>(result::state);
        item->confirmed=true; return 0;
    }
    // No broker operation may change the snapshot between copy batches.
    // Revoking either binding remains possible even when the child is blocked.
    if (domains.copying_from(item->id) && request.action != domain::operation::process_clone &&
        request.action != domain::operation::process_view)
        return static_cast<i64>(result::state);
    if (request.action == domain::operation::context_interrupt)
        return static_cast<i64>(domain_request_interrupt(*item, *target, request.value));
    if (request.action == domain::operation::wait_activity) {
        if (!item->confirmed) return static_cast<i64>(result::state);
        for (const auto& peer : threads) {
            const auto& pending = peer.domain_request;
            if (peer.process == target && pending.binding == item->id && pending.trapped && !pending.delivered) return 0;
        }
        if (request.timeout_ns != domain::deadline_infinite && clock::monotonic_ns() >= request.timeout_ns)
            return static_cast<i64>(result::timeout);
        if (active_thread()->scheduler_wait.generation == ~u64{0}) return static_cast<i64>(result::resources);
        active_thread()->wait_target = item->id;
        active_thread()->deadline_ns = request.timeout_ns;
        active_thread()->wait_kind = thread_wait_kind::execution_activity;
        arm_thread_wait(*active_thread());
        const u32 cpu=current_cpu_id();
        if (process_trace_enabled && !(domain_activity_traced_cpus & (u32{1} << cpu))) {
            domain_activity_traced_cpus |= u32{1} << cpu;
            format::text("[domain] event=activity_wait cpu="); format::decimal(cpu);
            format::text(" generation="); format::decimal(active_thread()->scheduler_wait.generation);
            format::text("\r\n");
        }
        return 0;
    }
    thread_record* selected = nullptr;
    bool outstanding = false;
    const bool receive_interrupts = request.action == domain::operation::receive_interrupts;
    for (auto& peer : threads) {
        auto& pending = peer.domain_request;
        if (peer.process != target || pending.binding != item->id || !pending.trapped) continue;
        if (receiving) {
            if (!receive_interrupts && pending.kind != domain::event_kind::syscall) continue;
            outstanding = true;
            if (!pending.delivered && (!selected || pending.token < selected->domain_request.token)) selected = &peer;
        } else if (pending.delivered && pending.token == request.token && request.token) {
            selected = &peer;
        }
    }
    if (!selected) return static_cast<i64>(receiving ?
        (outstanding && !item->multiple_contexts ? result::state : result::again) : result::stale);
    auto& thread = *selected;
    auto& pending = thread.domain_request;
    auto* saved = reinterpret_cast<interrupt_frame*>(thread.kernel_rsp);
    if (receiving) {
        const u32 size = receive_interrupts ? sizeof(domain::interrupt_event) : sizeof(domain::event);
        if ((frame->second & 7) || !user_range_ok(frame->second, size, true))
            return static_cast<i64>(result::address);
        domain::interrupt_event output{{receive_interrupts ? 2u : 1u, size, 0, 1, 0,
            item->id, pending.token, target->pid, thread.tid, target->image_generation,
            0, {}, pending.deadline_ns}, pending.kind, 0, 0};
        if (pending.kind == domain::event_kind::syscall) {
            output.base.number = saved->result;
            output.base.arguments[0] = saved->first; output.base.arguments[1] = saved->second;
            output.base.arguments[2] = saved->third; output.base.arguments[3] = saved->r10;
            output.base.arguments[4] = saved->r8; output.base.arguments[5] = saved->r9;
        }
        copy_to_user(frame->second, &output, size);
        pending.delivered = true;
        return 0;
    }
    if (request.action == domain::operation::process_clone || request.action == domain::operation::process_view ||
        request.action == domain::operation::process_wait ||
        request.action == domain::operation::process_replace) {
        if (pending.kind != domain::event_kind::syscall || thread.state != thread_state::blocked ||
            thread.wait_kind != thread_wait_kind::execution_domain ||
            thread.wake_generation == thread.scheduler_wait.generation || target->closing)
            return static_cast<i64>(result::state);
        if (request.action == domain::operation::process_wait)
            return static_cast<i64>(domain_process_wait(*target, request));
        if (request.action == domain::operation::process_replace)
            return static_cast<i64>(domain_process_replace(*item, *target, thread, request));
        return domain_process_clone(*item, *target, thread, *saved, request);
    }
    if (request.action == domain::operation::context_snapshot || request.action == domain::operation::context_restore) {
        // kernel_gate and domain_trap -> schedule guarantee that the blocked
        // context's GPR/FPU save completed before another CPU can enter here.
        const bool restore = request.action == domain::operation::context_restore;
        if (request.length != sizeof(domain_frame)) return static_cast<i64>(result::shape);
        if ((request.buffer & 15) || !user_range_ok(request.buffer,sizeof(domain_frame),!restore))
            return static_cast<i64>(result::address);
        if (thread.state != thread_state::blocked || thread.wait_kind != thread_wait_kind::execution_domain ||
            thread.wake_generation == thread.scheduler_wait.generation) return static_cast<i64>(result::state);
        if (!restore) {
            domain_frame = {};
            domain_frame.version = 1; domain_frame.size = sizeof(domain_frame);
            domain_frame.profile = domain::profile_x86_64;
            domain_frame.binding = item->id; domain_frame.token = pending.token;
            domain_frame.target_pid = target->pid; domain_frame.target_tid = thread.tid;
            domain_frame.image_generation = target->image_generation;
            execution_frame::export_registers(*saved,domain_frame);
            domain_frame.thread_pointer = thread.thread_pointer;
            if (!execution_frame::export_fxsave(thread.fpu_state,domain_frame.fxsave))
                return static_cast<i64>(result::unsupported);
            copy_to_user(request.buffer,&domain_frame,sizeof(domain_frame));
            return 0;
        }
        copy_from_user(&domain_frame,request.buffer,sizeof(domain_frame));
        if (!execution_frame::valid_shape(domain_frame)) return static_cast<i64>(result::shape);
        if (domain_frame.binding != item->id || domain_frame.token != pending.token ||
            domain_frame.target_pid != target->pid || domain_frame.target_tid != thread.tid ||
            domain_frame.image_generation != target->image_generation) return static_cast<i64>(result::stale);
        interrupt_frame candidate = *saved;
        execution_frame::import_registers(domain_frame,candidate);
        if (!domain_return_valid(target,candidate) ||
            (domain_frame.thread_pointer && !domain_pointer_valid(target,domain_frame.thread_pointer)))
            return static_cast<i64>(result::address);
        domain_abort_prepared(target,pending.token);
        *saved = candidate;
        thread.thread_pointer = domain_frame.thread_pointer;
        copy_bytes(thread.fpu_state,domain_frame.fxsave,sizeof(thread.fpu_state));
        pending.resume();
        const u32 cpu = current_cpu_id(), owner = thread.scheduler_wait.owner_cpu;
        const u32 pair = u32{1} << (cpu * cpu_capacity + owner);
        if (process_trace_enabled && !(domain_frames_traced_pairs & pair)) {
            domain_frames_traced_pairs |= pair;
            format::text("[domain] event=frame_restore cpu="); format::decimal(cpu);
            format::text(" owner="); format::decimal(owner);
            format::text(" generation="); format::decimal(thread.scheduler_wait.generation);
            format::text("\r\n");
        }
        ready_with(thread,static_cast<i64>(domain_frame.rax));
        return 0;
    }
    if (request.action == domain::operation::context_delay) {
        if (!item->supports_waits()) return static_cast<i64>(result::state);
        if (!domain_return_valid(target, *saved)) return static_cast<i64>(result::address);
        const execution_wait wait{0, 0, request.timeout_ns, 0, 0, static_cast<i64>(request.value), 0,
                                  true, domain::event_kind::deadline_wait};
        return static_cast<i64>(domain_park(thread, *saved, wait));
    }
    if (request.action == domain::operation::word_update_wake) {
        if (!item->supports_waits()) return static_cast<i64>(result::state);
        domain::update_seed seed{};
        if (request.length != sizeof(seed)) return static_cast<i64>(result::shape);
        if ((request.buffer & 7) || !user_range_ok(request.buffer, sizeof(seed), false))
            return static_cast<i64>(result::address);
        copy_from_user(&seed, request.buffer, sizeof(seed));
        if (seed.version != 1 || seed.size != sizeof(seed) || seed.reserved)
            return static_cast<i64>(result::shape);
        // Resolve both keys before the CAS. The kernel gate excludes mapping
        // changes and wait claims through the final dequeue. User stores can
        // race the CAS, so a mismatch leaves both queues intact.
        u64 first_page = 0, second_page = 0;
        if (!domain_word_pointer(target, seed.first, false, first_page)) return static_cast<i64>(result::address);
        auto* word = domain_word_pointer(target, seed.second, true, second_page);
        if (!word) return static_cast<i64>(result::address);
        if (!__atomic_compare_exchange_n(word, &seed.expected, seed.desired, false,
                                         __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
            return static_cast<i64>(result::again);
        const u32 first = domain_wake_word(target, item->id, seed.first, first_page, seed.first_count);
        return first + domain_wake_word(target, item->id, seed.second, second_page, seed.second_count);
    }
    if (request.action == domain::operation::word_atomic || request.action == domain::operation::context_wake ||
        request.action == domain::operation::context_park) {
        const bool park = request.action == domain::operation::context_park;
        if ((park || request.action == domain::operation::context_wake) && !item->supports_waits())
            return static_cast<i64>(result::state);
        domain::wait_seed seed{};
        if (park) {
            if (request.length != sizeof(seed)) return static_cast<i64>(result::shape);
            if ((request.buffer & 7) || !user_range_ok(request.buffer,sizeof(seed),false)) return static_cast<i64>(result::address);
            copy_from_user(&seed,request.buffer,sizeof(seed));
            if (seed.version != 1 || seed.size != sizeof(seed) || seed.reserved || seed.flags)
                return static_cast<i64>(result::shape);
        }
        // The kernel gate serializes page-table retirement with this complete
        // lookup/atomic/queue transaction. These operations do not mutate a
        // mapping and must allow peers to execute on another CPU. A local-only
        // VM mutation lease would reject precisely those live remote peers.
        u64 physical = 0;
        auto* word = domain_word_pointer(target, park ? seed.address : request.address,
            request.action == domain::operation::word_atomic && request.flags != domain::word_load, physical);
        if (!word) return static_cast<i64>(result::address);
        if (request.action == domain::operation::word_atomic) {
            if (request.flags == domain::word_load) return __atomic_load_n(word, __ATOMIC_SEQ_CST);
            if (request.flags == domain::word_exchange)
                return __atomic_exchange_n(word,static_cast<u32>(request.value),__ATOMIC_SEQ_CST);
            u32 expected = static_cast<u32>(request.length);
            (void)__atomic_compare_exchange_n(word,&expected,static_cast<u32>(request.value),false,
                __ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST);
            return expected;
        }
        if (park) {
            if (!domain_return_valid(target,*saved)) return static_cast<i64>(result::address);
            if (__atomic_load_n(word,__ATOMIC_SEQ_CST) != seed.expected) return static_cast<i64>(result::again);
            const execution_wait wait{seed.address, physical, seed.deadline_ns, 0,
                                      seed.wake_value, seed.timeout_value, seed.invalid_value,
                                      true, domain::event_kind::word_wait};
            return static_cast<i64>(domain_park(thread, *saved, wait));
        }
        return domain_wake_word(target, item->id, request.address, physical, static_cast<u32>(request.length));
    }
    if (request.action == domain::operation::context_prepare || request.action == domain::operation::context_start ||
        request.action == domain::operation::context_abort || request.action == domain::operation::context_finish) {
        if (!item->multiple_contexts) return static_cast<i64>(result::state);
        if (request.action == domain::operation::context_prepare) {
            if (request.length != sizeof(domain::context_seed)) return static_cast<i64>(result::shape);
            if ((request.buffer & 7) || !user_range_ok(request.buffer,request.length,false)) return static_cast<i64>(result::address);
            domain::context_seed seed{}; copy_from_user(&seed,request.buffer,sizeof(seed));
            if (seed.version!=1 || seed.size!=sizeof(seed) || seed.reserved) return static_cast<i64>(result::shape);
            interrupt_frame initial=*saved;
            initial.rsp=seed.stack; initial.result=seed.return_value;
            initial.rflags=(initial.rflags & 0x200cd5ull) | 0x202ull;
            if ((seed.stack & 15) || !domain_return_valid(target,initial) || !domain_pointer_valid(target,seed.thread_pointer))
                return static_cast<i64>(result::address);
            u32 count=0;
            for (const auto& peer:threads) if (peer.process==target && peer.state!=thread_state::free) ++count;
            if (count>=item->contexts || !next_tid || next_tid>0x7fffffffffffffff ||
                !budget_admit(*target,{0,0,1,0,0,0})) return static_cast<i64>(result::resources);
            auto* child=free_thread(target);
            if (!child) return static_cast<i64>(result::resources);
            u64 physical=0;
            if (allocate_page(&physical)!=memory_result::none) return static_cast<i64>(result::resources);
            *child=thread_record{};
            child->process=target; child->tid=next_tid++; child->state=thread_state::reserved;
            child->detached=true; child->scheduler_wait.owner_cpu=target->scheduler_cpu;
            child->thread_pointer=seed.thread_pointer;
            child->kernel_stack_top=reinterpret_cast<u64>(physical_pointer(physical))+kernel_stack_bytes;
            auto* child_frame=reinterpret_cast<interrupt_frame*>(child->kernel_stack_top-sizeof(interrupt_frame));
            *child_frame=initial; child->kernel_rsp=reinterpret_cast<u64>(child_frame);
            copy_bytes(child->fpu_state,thread.fpu_state,sizeof(child->fpu_state));
            child->domain_request.binding=item->id;
            child->domain_request.prepared_from=pending.token;
            child->domain_request.borrowed_memory=true;
            return static_cast<i64>(child->tid);
        }
        if (request.action == domain::operation::context_start || request.action == domain::operation::context_abort) {
            thread_record* child=nullptr;
            for(auto& peer:threads) if(peer.process==target && peer.tid==request.value) child=&peer;
            if(!child || child->domain_request.binding!=item->id) return static_cast<i64>(result::stale);
            if(child->state!=thread_state::reserved || child->domain_request.prepared_from!=pending.token)
                return static_cast<i64>(result::state);
            if(request.action==domain::operation::context_abort) { domain_abort_context(*child); return 0; }
            const auto& initial=*reinterpret_cast<interrupt_frame*>(child->kernel_rsp);
            if(!domain_return_valid(target,initial) || !domain_pointer_valid(target,child->thread_pointer))
                return static_cast<i64>(result::address);
            child->domain_request.prepared_from=0;
            child->state=thread_state::ready;
            (void)request_reschedule(child->scheduler_wait.owner_cpu);
            return 0;
        }
        if(static_cast<u64>(static_cast<i64>(static_cast<i32>(request.value)))!=request.value)
            return static_cast<i64>(result::shape);
        domain_abort_prepared(target,pending.token);
        pending.resume();
        thread.result=request.value;
        thread.wait_kind=thread_wait_kind::none;
        thread.state=thread_state::dead;
        // The primary record remains reserved as the process identity anchor.
        // Its user pages belong to the broker, just like the workers' pages.
        thread.detached=!thread.main;
        bool last=true;
        for(const auto& peer:threads) if(peer.process==target && peer.state!=thread_state::free &&
            peer.state!=thread_state::dead && peer.state!=thread_state::reserved) last=false;
        if(last) { domain_retire(*item); domain_finish(target,process_outcome::exited,static_cast<i64>(request.value)); }
        return 0;
    }
    if (request.action == domain::operation::backing_create) {
        if (!domain_backing_address(request.address)) return static_cast<i64>(result::address);
        return static_cast<i64>(domain_install_shared(active_process(), item->id, request.address,
                                                      vma::kind::domain_backing, 3, 0));
    }
    if (request.action == domain::operation::page_share ||
        request.action == domain::operation::page_map ||
        request.action == domain::operation::page_protect ||
        request.action == domain::operation::page_remove) {
        const u32 cpu = current_cpu_id();
        u32 owner = cpu_capacity;
        // The gate protects scheduler ownership through this transaction. A
        // saved wait owner alone does not prove a live remote address space.
        for (u32 index = 0; index < cpu_capacity; ++index)
            if (scheduler_cores[index].current_process == target) owner = index;
        const i64 outcome = [&]() -> i64 {
            constexpr u64 page_begin = 0x40000000ull, page_end = 0x5fe00000ull;
            if ((request.address & (page_size - 1)) || request.address < page_begin ||
                request.address >= page_end) return static_cast<i64>(result::address);
            auto& areas = process_areas(target);
            const auto area = areas.find(request.address);
            if (request.action == domain::operation::page_share) {
                const bool writable = request.flags & domain::share_writable;
                if (request.value == 5 || (request.value == 3 && !writable)) return static_cast<i64>(result::denied);
                if (request.value != 0 && request.value != 1 && request.value != 3) return static_cast<i64>(result::shape);
                vma::area source{};
                const auto found = domain_find_backing(item->id, request.buffer, source);
                if (found != result::ok) return static_cast<i64>(found);
                u64 physical = 0;
                page_permissions rights{};
                if (query_page_in(active_process()->cr3, request.buffer, &physical, &rights) != memory_result::none ||
                    !rights.user || !rights.writable || rights.executable) return static_cast<i64>(result::address);
                return static_cast<i64>(domain_install_shared(target, item->id, request.address,
                    writable ? vma::kind::domain_write : vma::kind::domain_read,
                    static_cast<u8>(request.value), physical));
            }
            if (request.action == domain::operation::page_map) {
                if (request.length > page_size || (request.length && !request.buffer) ||
                    (!request.length && request.buffer) ||
                    (!request.flags && request.value != 1 && request.value != 3 && request.value != 5))
                    return static_cast<i64>(result::shape);
                if (area.end && (area.type != vma::kind::image || area.owner != 0 || area.committed))
                    return static_cast<i64>(result::state);
                if (!area.end && area.begin && area.begin != request.address) return static_cast<i64>(result::state);
                if (target->user_pages + target->budget_reserved_pages >= process_max_pages ||
                    !budget_admit(*target, {0, 1, 0, 0, 0, 0}))
                    return static_cast<i64>(result::resources);
                if (request.length && !user_range_ok(request.buffer, request.length, false))
                    return static_cast<i64>(result::address);
                if (request.length) copy_from_user(domain_buffer, request.buffer, request.length);
                vma::area previous{};
                if (!claim_area_page(target, request.address, vma::kind::image, 0,
                                     static_cast<u8>(request.value), previous))
                    return static_cast<i64>(result::state);
                u64 physical = 0;
                auto mapped = allocate_user_page(&physical);
                if (mapped == memory_result::none) {
                    auto* bytes = static_cast<u8*>(physical_pointer(physical));
                    for (u32 i = 0; i < page_size; ++i) bytes[i] = 0;
                    if (request.length) copy_bytes(bytes, domain_buffer, request.length);
                    mapped = vm_prepare_page_in(target->cr3, request.address);
                }
                if (mapped == memory_result::none)
                    mapped = vm_install_page_in(target->cr3, request.address, physical,
                        static_cast<vm_page_protection>(request.value));
                if (mapped != memory_result::none) {
                    if (physical) (void)release_user_page(physical);
                    vm_prune_empty_page_tables_in(target->cr3, request.address);
                    restore_area_page(target, request.address, previous);
                    return static_cast<i64>(mapped == memory_result::out_of_memory ? result::resources : result::state);
                }
                ++target->user_pages;
                return 0;
            }
            const bool view = vma::domain_view(area.type);
            if (!area.committed || (!view && (area.type != vma::kind::image || area.owner)))
                return static_cast<i64>(result::address);
            if (view && area.owner != item->id) return static_cast<i64>(result::denied);
            if (request.action == domain::operation::page_remove)
                return static_cast<i64>(domain_remove_page(target, request.address, area));
            if (pinned_range(target, request.address, request.address + page_size))
                return static_cast<i64>(result::state);
            if (request.value != 0 && request.value != 1 && request.value != 3 && request.value != 5)
                return static_cast<i64>(result::shape);
            if (view && (request.value == 5 || (request.value == 3 && area.type == vma::kind::domain_read)))
                return static_cast<i64>(result::denied);
            if (!view && item->view_peer) {
                // A still-shared page cannot acquire a conflicting permission
                // through its other PTE. Unmapping either side is independent.
                u64 physical = 0;
                vm_page_protection current{};
                if (vm_lookup_page_in(target->cr3, request.address, &physical, &current) != memory_result::none)
                    return static_cast<i64>(result::address);
                if (user_page_references(physical) > 1)
                    return static_cast<u64>(current) == request.value ? 0 : static_cast<i64>(result::state);
            }
            if (areas.change(request.address, page_size, area.type, area.owner, static_cast<u8>(request.value), true))
                return static_cast<i64>(result::resources);
            const auto protection = static_cast<vm_page_protection>(request.value);
            const auto status = view ? vm_protect_shared_page_in(target->cr3, request.address, protection)
                                     : vm_protect_page_in(target->cr3, request.address, protection);
            if (status != memory_result::none) {
                restore_area_page(target, request.address, area);
                return static_cast<i64>(result::resources);
            }
            if (!request.value) domain_invalidate_word_waits(target,request.address);
            return 0;
        }();
        if (process_trace_enabled && owner < cpu_capacity && owner != cpu) {
            format::text("[domain] event=page_update cpu="); format::decimal(cpu);
            format::text(" owner="); format::decimal(owner);
            format::text(" action="); format::decimal(static_cast<u32>(request.action));
            format::text(" address="); format::decimal(request.address);
            format::text(" result=");
            if (outcome < 0) format::text("-");
            format::decimal(outcome < 0 ? u64{0} - static_cast<u64>(outcome) : static_cast<u64>(outcome));
            format::text("\r\n");
        }
        return outcome;
    }
    if (request.action == domain::operation::thread_pointer) {
        constexpr u64 low_begin = 0x40000000ull, low_end = 0x80000000ull;
        if ((request.address & 15) || request.address < low_begin ||
            request.address > low_end - 16 || !space_range_ok(target->cr3, request.address, 16, true))
            return static_cast<i64>(result::address);
        u64 physical = 0; page_permissions permissions{};
        if (query_page_in(target->cr3, request.address & ~(page_size - 1),
                          &physical, &permissions) != memory_result::none || !permissions.writable)
            return static_cast<i64>(result::address);
        thread.thread_pointer = request.address;
        return 0;
    }
    if (request.action == domain::operation::copy) {
        if (!request.length || request.length > domain::copy_limit) return static_cast<i64>(result::shape);
        if (request.length > domain::request_copy_limit-pending.copied) return static_cast<i64>(result::resources);
        const bool write = request.flags == domain::copy_write;
        if (!space_range_ok(target->cr3,request.address,request.length,false) ||
            !user_range_ok(request.buffer,request.length,!write)) return static_cast<i64>(result::address);
        if (write) {
            domain_output.reset();
            const auto ready = domain_output.prepare(target->cr3,request.address & ~(page_size-1),
                                                     (request.address+request.length-1) & ~(page_size-1));
            if (ready != memory_result::none) { domain_output.reset(); return static_cast<i64>(
                ready == memory_result::out_of_memory ? result::resources : result::address); }
            copy_from_user(domain_buffer,request.buffer,request.length);
            if (domain_output.commit() != memory_result::none) return static_cast<i64>(result::address);
            domain_transfer(target->cr3,request.address,domain_buffer,request.length,true);
        } else {
            domain_transfer(target->cr3,request.address,domain_buffer,request.length,false);
            copy_to_user(request.buffer,domain_buffer,request.length);
        }
        pending.copied += request.length; return static_cast<i64>(request.length);
    }
    if (request.flags == domain::complete_exit) {
        if (static_cast<u64>(static_cast<i64>(static_cast<i32>(request.value))) != request.value)
            return static_cast<i64>(result::shape);
        domain_retire(*item); domain_finish(target,process_outcome::exited,static_cast<i64>(request.value)); return 0;
    }
    if (!domain_return_valid(target,*saved)) { domain_retire(*item); domain_finish(target,process_outcome::killed,-9); return static_cast<i64>(result::address); }
    saved->rflags=(saved->rflags & 0x200cd5ull) | 0x202ull;
    domain_abort_prepared(target,pending.token);
    pending.resume();
    // The owner CPU publishes the return value and readiness for this wait
    // generation, including when a remote broker exhausts its wake inbox.
    const u32 cpu = current_cpu_id(), owner = thread.scheduler_wait.owner_cpu;
    const u32 pair = u32{1} << (cpu * cpu_capacity + owner);
    if (process_trace_enabled && cpu != owner && !(domain_traced_wake_pairs & pair)) {
        domain_traced_wake_pairs |= pair;
        format::text("[domain] event=remote_resume cpu="); format::decimal(cpu);
        format::text(" owner="); format::decimal(owner);
        format::text(" generation="); format::decimal(thread.scheduler_wait.generation);
        format::text("\r\n");
    }
    ready_with(thread, static_cast<i64>(request.value));
    return 0;
}
void* domain_trap(interrupt_frame* frame) {
    auto* item = domains.target(active_process()->pid);
    auto& pending = active_thread()->domain_request;
    if (!item || !item->confirmed || pending.binding != item->id || pending.trapped ||
        !domain_return_valid(active_process(),*frame)) {
        finish_task(active_process(),process_outcome::killed,-9); return schedule(frame);
    }
    const u64 token=domains.issue_token(), now=clock::monotonic_ns();
    if (!pending.capture(token,now,item->timeout_ns)) {
        finish_task(active_process(),process_outcome::killed,-9); return schedule(frame);
    }
    active_thread()->wait_kind=thread_wait_kind::execution_domain;
    arm_thread_wait(*active_thread());
    domain_notify_activity(item->id,0);
    const u32 cpu = current_cpu_id();
    if (process_trace_enabled && !(domain_traced_cpus & (u32{1} << cpu))) {
        domain_traced_cpus |= u32{1} << cpu;
        format::text("[domain] event=trap cpu="); format::decimal(cpu);
        format::text(" generation="); format::decimal(active_thread()->scheduler_wait.generation);
        format::text("\r\n");
    }
    return schedule(frame);
}
