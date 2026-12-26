// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "../sdk/file_page_cache_control.hpp"

namespace {
using namespace xos;
using namespace file_page_cache;
using namespace file_page_cache::detail;

alignas(vm_page_size) u8 scratch[vm_page_size];

struct channels {
    u32 send = 0, receive = 0;
    u64 parent = 0;
};

i64 authenticate_parent(channels& output) {
    constexpr u32 enumeration_limit = 128;
    for (u32 index = 0; index < enumeration_limit; ++index) {
        channel_info info{};
        const i64 found = sdk::channel_get(index, info);
        if (found == thread_error_not_found) break;
        if (found) return found;
        if (info.peer_pid != info.controller_pid || info.peer_pid == sdk::pid()) continue;
        if (info.version != channel_version || info.size != sizeof(info) || !info.peer_pid ||
            (output.parent && output.parent != info.peer_pid)) return process_error_denied;
        u32& handle = info.rights == channel_send ? output.send : output.receive;
        if (handle || (info.rights != channel_send && info.rights != channel_receive))
            return process_error_denied;
        output.parent = info.peer_pid;
        handle = info.handle;
    }
    return output.send && output.receive && output.parent ? 0 : process_error_denied;
}

struct backing {
    u64 endpoint = 0;
    u64 file_offset = 0;
    u64 bytes = 0;
    u32 lease = 0;
    u32 source_id = 0;
};

struct cache_entry {
    u64 offset = 0, sequence = 0;
    u32 lease = 0, bytes = 0;
};

class resident_cache {
public:
    resident_cache() {
        const i64 reserved = sdk::vm_reserve(0, max_pages * vm_page_size);
        if (reserved > 0) base_ = static_cast<u64>(reserved);
    }
    ~resident_cache() {
        if (base_) (void)sdk::vm_change(vm_operation::unmap, base_, max_pages * vm_page_size);
    }
    u64 address(u32 index) const { return base_ + index * vm_page_size; }

    u32 find(u32 lease, u64 offset, u32 bytes, u32* longer = nullptr) const {
        if (longer) *longer = max_pages;
        for (u32 index = 0; index < max_pages; ++index) {
            const auto& page = entries_[index];
            if (!page.sequence || page.lease != lease || page.offset != offset) continue;
            if (page.bytes == bytes) return index;
            if (longer && page.bytes > bytes) *longer = index;
        }
        return max_pages;
    }

    void add(u32 lease, u64 offset, u32 bytes) {
        if (!base_) return;
        u32 slot = 0;
        for (; slot < max_pages && entries_[slot].sequence; ++slot) {}
        if (slot != max_pages) {
            const i64 committed = sdk::vm_change(vm_operation::commit, address(slot), vm_page_size,
                vm_protection::read_write);
            if (committed == vm_error_resources) {
                // Grow only when possible. A resident slot can still hold the
                // new fill when the current VM budget is below max_pages.
                slot = max_pages;
            } else if (committed) {
                return;
            } else {
                ++usage.resident_pages;
            }
        }
        if (slot == max_pages) {
            slot = oldest();
            if (slot == max_pages) return;
            ++usage.evictions;
        }
        __builtin_memcpy(reinterpret_cast<void*>(address(slot)), scratch, vm_page_size);
        entries_[slot] = {offset, ++sequence_, lease, bytes};
        ++usage.fills;
    }

    bool relieve_pressure() {
        const u32 slot = oldest();
        if (slot == max_pages || !drop(slot)) return false;
        ++usage.evictions;
        return true;
    }

    void retire(u32 lease) {
        for (u32 index = 0; index < max_pages; ++index) {
            auto& page = entries_[index];
            if (page.sequence && page.lease == lease && !drop(index)) {
                // The retired lease cannot match any fault even if its resident
                // frame must be reclaimed with the whole cache at process exit.
                page.lease = max_ranges;
                page.bytes = 0;
            }
        }
    }

    stats usage{};

private:
    u32 oldest() const {
        u32 slot = max_pages;
        for (u32 index = 0; index < max_pages; ++index) {
            if (entries_[index].sequence && (slot == max_pages ||
                entries_[index].sequence < entries_[slot].sequence)) slot = index;
        }
        return slot;
    }

    bool drop(u32 slot) {
        if (sdk::vm_change(vm_operation::decommit, address(slot), vm_page_size)) return false;
        entries_[slot] = {};
        --usage.resident_pages;
        return true;
    }

    u64 base_ = 0, sequence_ = 0;
    cache_entry entries_[max_pages]{};
};

class provider {
public:
    ~provider() {
        if (wait_set_) (void)ipc_v1::wait_set_close(wait_set_);
    }

    i64 serve() {
        i64 result = authenticate_parent(control_);
        if (result) return result;
        const i64 current = now();
        if (current < 0) return current;

        message start{};
        result = receive_message(control_.receive, start, static_cast<u64>(current) + fault_timeout_ns);
        if (result) return result;
        if (start.action != step::start || !start.count || start.count > max_ranges)
            return process_error_invalid;
        deadline_ = start.deadline;
        result = check_deadline(deadline_);
        if (result) return result;
        result = import(start);
        if (result) return reject_start(result);
        result = ipc_v1::wait_set_create(ipc_v1_wait_set_right_all, wait_set_);
        if (result) return reject_start(result);
        for (u32 index = 0; index < start.count; ++index) {
            auto& item = regions_[index];
            result = ipc_v1::pager_endpoint_create(item.endpoint);
            if (!result) result = track(item);
            if (result) return reject_start(result, index);
            result = share(index, item.endpoint);
            if (result) return result;
        }
        result = ipc_v1::endpoint_create(ipc_v1_right_all, observations_.endpoint);
        if (!result) result = track(observations_);
        if (result) return reject_start(result, stats_index);
        result = share(stats_index, observations_.endpoint);
        if (result) return result;

        message commit{};
        result = receive_message(control_.receive, commit, deadline_);
        if (result) return result;
        if (commit.action != step::commit) return process_error_state;
        message confirmed{};
        confirmed.action = step::committed;
        result = send_message(control_.send, confirmed, deadline_);
        if (result) return result;
        return run(start.count);
    }

private:
    i64 import(const message& start) {
        (void)files_.set_deadline(deadline_);
        u32 send = 0;
        if (!files_.init() || sdk::ipc_handles(send, files_receive_) || !send || !files_receive_)
            return static_cast<i64>(file::status::io);
        for (u32 index = 0; index < start.count; ++index) {
            const auto& imported = start.ranges[index];
            if (!imported.source_handle || imported.reserved || !valid_region(imported.file_offset, imported.bytes))
                return process_error_invalid;
            u32 lease = index;
            for (u32 prior = 0; prior < index; ++prior) {
                if (start.ranges[prior].source_handle == imported.source_handle) {
                    lease = regions_[prior].lease;
                    break;
                }
            }
            if (lease == index) {
                i64 result = pins_[lease].retain(imported.source_handle);
                if (!result) result = files_.close(imported.source_handle);
                if (result) return result;
            }
            if (imported.file_offset + imported.bytes > pins_[lease].size()) return process_error_invalid;
            regions_[index].file_offset = imported.file_offset;
            regions_[index].bytes = imported.bytes;
            regions_[index].lease = lease;
        }
        return 0;
    }

    i64 reject_start(i64 error, u32 index = 0) {
        message failure{};
        failure.action = step::offer;
        failure.index = index;
        failure.error = error;
        (void)send_message(control_.send, failure, deadline_);
        return error;
    }

    i64 track(backing& item) {
        ipc_v1_wait_set_add add{};
        add.wait_set_handle = wait_set_;
        add.source_handle = item.endpoint;
        add.source_kind = static_cast<u32>(ipc_v1_wait_source::endpoint);
        const i64 result = ipc_v1::wait_set_add(add);
        if (!result) item.source_id = add.source_id_out;
        return result;
    }

    i64 share(u32 index, u64 handle) const {
        message offer{};
        offer.action = step::offer;
        offer.index = index;
        offer.endpoint = handle;
        i64 result = send_message(control_.send, offer, deadline_);
        if (result) return result;
        message accepted{};
        result = receive_message(control_.receive, accepted, deadline_);
        if (result) return result;
        if (accepted.action != step::accept || accepted.index != index) return process_error_state;
        message transferred{};
        transferred.action = step::transferred;
        transferred.index = index;
        transferred.error = ipc_v1::endpoint_delegate(handle, control_.parent,
            index == stats_index ? stats_badge : pager_badge, call_right, transferred.endpoint);
        result = send_message(control_.send, transferred, deadline_);
        return result ? result : transferred.error;
    }

    i64 run(u32 live) {
        resident_cache cache;
        while (live) {
            ipc_v1_wait_event events[max_ranges + 1]{};
            ipc_v1_wait_set_wait wait{};
            wait.handle = wait_set_;
            wait.deadline_ns = ipc_v1_deadline_infinite;
            wait.events = reinterpret_cast<u64>(events);
            wait.capacity = max_ranges + 1;
            const i64 result = ipc_v1::wait_set_wait(wait);
            if (result) return result;
            for (u32 n = 0; n < wait.count_out; ++n) {
                const auto& event = events[n];
                if (event.source_id == observations_.source_id) {
                    if (event.kind == static_cast<u32>(ipc_v1_wait_event_kind::endpoint_ready))
                        reply_stats(cache);
                    else if (event.kind == static_cast<u32>(ipc_v1_wait_event_kind::closed))
                        return process_error_state;
                    continue;
                }
                for (u32 index = 0; index < max_ranges; ++index) {
                    auto& item = regions_[index];
                    if (!item.endpoint || item.source_id != event.source_id) continue;
                    if (event.kind == static_cast<u32>(ipc_v1_wait_event_kind::closed)) {
                        const i64 finished = retire(item, cache);
                        if (finished) return finished;
                        --live;
                    } else if (event.kind == static_cast<u32>(ipc_v1_wait_event_kind::endpoint_ready)) {
                        answer_fault(item, index + 1, cache);
                    }
                    break;
                }
            }
        }
        return 0;
    }

    i64 retire(backing& item, resident_cache& cache) {
        ipc_v1_wait_set_remove remove{};
        remove.wait_set_handle = wait_set_;
        remove.source_id = item.source_id;
        const i64 result = ipc_v1::wait_set_remove(remove);
        if (result) return result;
        item.endpoint = 0;
        for (const auto& remaining : regions_)
            if (remaining.endpoint && remaining.lease == item.lease) return 0;
        cache.retire(item.lease);
        const i64 current = now();
        if (current < 0) return current;
        (void)files_.set_deadline(static_cast<u64>(current) + fault_timeout_ns);
        return pins_[item.lease].close();
    }

    bool files_alive(u64 current) const {
        // A past absolute deadline still validates the live authenticated
        // Files reply route without dequeuing data or sending disk traffic.
        if (!current) return false;
        const i64 state = sdk::syscall(sys_ipc_wait, files_receive_,
            static_cast<u64>(ipc_wait_mode::file_reply_until), current);
        return state == thread_error_timeout;
    }

    void answer_fault(const backing& item, u64 cookie, resident_cache& cache) {
        ipc_v1_page_fault_message fault{};
        u64 token = 0, badge = 0;
        if (ipc_v1::pager_receive(item.endpoint, fault, token, badge, ipc_v1_deadline_poll)) return;
        const i64 current = now();
        if (badge != pager_badge || fault.backing_cookie != cookie || current <= 0 ||
            static_cast<u64>(current) >= fault.deadline_ns ||
            fault.page_index >= rounded(item.bytes) / vm_page_size || !files_alive(static_cast<u64>(current))) {
            (void)ipc_v1::pager_fail(token);
            return;
        }
        const u64 relative = fault.page_index * vm_page_size;
        const u64 offset = item.file_offset + relative;
        const u64 remaining = item.bytes - relative;
        const u32 bytes = remaining < vm_page_size ? static_cast<u32>(remaining) : vm_page_size;
        u32 longer;
        const u32 hit = cache.find(item.lease, offset, bytes, &longer);
        u64 supply = reinterpret_cast<u64>(scratch);
        if (hit == max_pages) {
            ++cache.usage.misses;
            if (longer != max_pages) {
                // A shorter key needs its own zero-padded page. Copy only its
                // authorized prefix before pressure can evict the source.
                __builtin_memcpy(scratch, reinterpret_cast<const void*>(cache.address(longer)), bytes);
            } else {
                (void)files_.set_deadline(fault.deadline_ns);
                const i64 valid = pins_[item.lease].read_page(offset, scratch);
                if (valid < bytes) {
                    (void)ipc_v1::pager_fail(token);
                    return;
                }
            }
            for (u32 at = bytes; at < vm_page_size; ++at) scratch[at] = 0;
        } else {
            ++cache.usage.hits;
            supply = cache.address(hit);
        }
        i64 supplied = ipc_v1::pager_supply(token, supply);
        if (supplied == static_cast<i64>(ipc_v1_error::resources)) {
            if (hit != max_pages) __builtin_memcpy(scratch, reinterpret_cast<const void*>(supply), vm_page_size);
            // A cold fault can need both a data page and several page tables.
            // Reclaim only existing cache pages, keeping the original deadline.
            for (u32 released = 0; released < max_pages &&
                supplied == static_cast<i64>(ipc_v1_error::resources); ++released) {
                if (check_deadline(fault.deadline_ns) || !cache.relieve_pressure() ||
                    check_deadline(fault.deadline_ns)) break;
                supplied = ipc_v1::pager_supply(token, reinterpret_cast<u64>(scratch));
            }
        }
        if (supplied) (void)ipc_v1::pager_fail(token);
        else if (hit == max_pages) cache.add(item.lease, offset, bytes);
    }

    void reply_stats(const resident_cache& cache) const {
        // Accept the transport's maximum so a malformed request is consumed
        // and answered instead of keeping the wait source perpetually ready.
        u8 payload[ipc_v1_max_message_bytes];
        ipc_v1_receive receive{};
        receive.handle = observations_.endpoint;
        receive.deadline_ns = ipc_v1_deadline_poll;
        receive.buffer = reinterpret_cast<u64>(payload);
        receive.capacity = sizeof(payload);
        if (ipc_v1::receive(receive)) return;
        const auto& usage = cache.usage;
        const stats_reply snapshot{protocol_version, usage.resident_pages,
            usage.hits, usage.misses, usage.fills, usage.evictions};
        ipc_v1_reply response{};
        response.reply_token = receive.reply_token_out;
        if (receive.badge_out == stats_badge && receive.label_out == stats_label &&
            receive.message_length_out == 0) {
            response.label = stats_label;
            response.buffer = reinterpret_cast<u64>(&snapshot);
            response.length = sizeof(snapshot);
        }
        (void)ipc_v1::reply(response);
    }

    channels control_{};
    u32 files_receive_ = 0;
    u64 deadline_ = 0, wait_set_ = 0;
    file::client files_{};
    file::retained_page_source pins_[max_ranges] = {
        file::retained_page_source(files_), file::retained_page_source(files_),
        file::retained_page_source(files_), file::retained_page_source(files_)};
    backing regions_[max_ranges]{};
    backing observations_{};
};
}

extern "C" int xos_user_main(const xos::startup_info*) {
    provider worker;
    return static_cast<int>(worker.serve());
}
