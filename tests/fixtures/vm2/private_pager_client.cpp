// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include "private_pager_fixture.hpp"

namespace {
using namespace private_pager_fixture;

struct usage { thread_stats stats; vm_capacity_info capacity; };
usage sample() {
    usage result{};
    expect(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&result.stats)), 0, "private_thread_stats");
    expect(sdk::vm_capacity(result.capacity), 0, "private_vm_capacity");
    return result;
}

void check_usage(const usage& before, bool mapped, u64 pages) {
    const auto current = sample();
    need(current.stats.process_user_pages == before.stats.process_user_pages + pages &&
         current.capacity.other_used == before.capacity.other_used + static_cast<u32>(mapped) &&
         current.capacity.other_reserved_bytes == before.capacity.other_reserved_bytes + (mapped ? mapping_bytes : 0) &&
         current.capacity.other_committed_bytes == before.capacity.other_committed_bytes + pages * page_bytes,
         "private_exact_logical_residency");
}

enum class content { original, cpu_a, cpu_b, pipe };
constexpr u64 pipe_offset = 2 * page_bytes - 4;
void read_page(u64 begin, u64 page, content expected = content::original) {
    const auto* bytes = reinterpret_cast<const volatile u8*>(begin);
    for (u64 i = page * page_bytes; i < (page + 1) * page_bytes; ++i) {
        u8 value = i < file_bytes ? expected_byte(i) : 0;
        if (expected == content::cpu_a && i == final_page * page_bytes + first_changed) value = first_value;
        if (expected == content::cpu_b && i == final_page * page_bytes + second_changed) value = second_value;
        if (expected == content::pipe && i >= pipe_offset && i - pipe_offset < sizeof(payload)) value = payload[i - pipe_offset];
        if (bytes[i] != value) fail("private_page_content", static_cast<i64>(i));
    }
}

void check_disk(file::client& files, const char* path) {
    u32 handle = 0, size = 0, version = 0;
    expect(files.open(path, file::read_only, handle, size, version), 0, "private_check_original_file");
    need(size == file_bytes, "private_original_file_extent");
    u8 bytes[128];
    for (u32 offset = 0; offset < size;) {
        const u32 remaining = size - offset;
        const u32 request = remaining < sizeof(bytes) ? remaining : sizeof(bytes);
        expect(files.read_at(handle, bytes, request, offset), request, "private_original_file_read");
        for (u32 i = 0; i < request; ++i) need(bytes[i] == expected_byte(offset + i), "private_original_file_unchanged");
        offset += request;
    }
    expect(files.close(handle), 0, "private_close_original_read");
    receipt("F22_PRIVATE_FILE_UNCHANGED", sdk::pid(), size);
}

u64 heap_break() {
    const i64 result = sdk::syscall(sys_heap_break);
    need(result > 0, "private_heap_break");
    return static_cast<u64>(result);
}

void fill_to_one(u64 ballast) {
    // A near-exhaustion batch can use one additional page for its page table.
    // The pre-committed ballast leaf makes an exact one-page remainder possible.
    u64 end = heap_break();
    for (u32 step = 0; step < 512; ++step) {
        const u32 free = sample().stats.free_pages;
        if (free <= 1) {
            if (!free) expect(sdk::vm_change(vm_operation::decommit, ballast, page_bytes), 0, "private_release_ballast");
            expect(sample().stats.free_pages, 1, "private_exact_one_free_page");
            return;
        }
        u32 batch = free > 257 ? 256u : free - 1;
        for (;;) {
            const u64 next = end + u64{batch} * page_bytes;
            const i64 resized = sdk::syscall(sys_heap_break, next);
            if (resized == static_cast<i64>(next)) { end = next; break; }
            expect(resized, process_error_resources, "private_heap_pressure_failure");
            need(batch > 1 && heap_break() == end, "private_pressure_batch_progress");
            batch /= 2;
        }
    }
    fail("private_heap_pressure_bound");
}

pipe_handles warm_copyout_first(u64 begin) {
    read_page(begin, 1);
    pipe_handles pipe{};
    expect(sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&pipe)), 0, "private_open_pipe");
    expect(sdk::syscall(sys_pipe_write, pipe.write_token, reinterpret_cast<u64>(payload), sizeof(payload)),
           sizeof(payload), "private_seed_pipe");
    const auto before = sample().stats;
    expect(sdk::syscall(sys_pipe_read, pipe.read_token, begin + pipe_offset, sizeof(payload)),
           process_error_invalid, "private_cold_syscall_buffer_stays_rejected");
    const auto after = sample().stats;
    need(after.free_pages == before.free_pages && after.process_user_pages == before.process_user_pages,
         "private_cold_preflight_keeps_pages");
    read_page(begin, 1);
    receipt("F22_PRIVATE_COLD_COPYOUT", sdk::pid(), 1);
    return pipe;
}

void do_copyout(u64 begin, const pipe_handles& pipe, bool pressure) {
    if (pressure) {
        const u64 ballast = begin + 9 * page_bytes;
        const u64 original_heap = heap_break();
        const auto initial = sample().stats;
        expect(sdk::vm_reserve(ballast, page_bytes, page_bytes, true), static_cast<i64>(ballast), "private_reserve_ballast");
        expect(sdk::vm_change(vm_operation::commit, ballast, page_bytes, vm_protection::read_write), 0, "private_commit_ballast");
        fill_to_one(ballast);
        const auto before = sample().stats;
        expect(sdk::syscall(sys_pipe_read, pipe.read_token, begin + pipe_offset, sizeof(payload)),
               process_error_resources, "private_second_split_out_of_memory");
        const auto after = sample().stats;
        need(after.free_pages == 1 && before.free_pages == 1 && after.process_user_pages == before.process_user_pages,
             "private_copyout_restores_staged_replacement");
        read_page(begin, 1);
        read_page(begin, 2);
        receipt("F22_PRIVATE_COPYOUT_ROLLBACK", before.free_pages, after.free_pages);
        expect(sdk::syscall(sys_heap_break, original_heap), static_cast<i64>(original_heap), "private_restore_heap");
        expect(sdk::vm_change(vm_operation::unmap, ballast, page_bytes), 0, "private_unmap_ballast");
        const auto restored = sample().stats;
        need(restored.free_pages == initial.free_pages && restored.process_user_pages == initial.process_user_pages,
             "private_restore_pressure_headroom");
    }
    expect(sdk::syscall(sys_pipe_read, pipe.read_token, begin + pipe_offset, sizeof(payload)),
           sizeof(payload), "private_retry_full_pipe_copyout");
    read_page(begin, 1, content::pipe);
    read_page(begin, 2, content::pipe);
    expect(sdk::syscall(sys_pipe_close, pipe.read_token), 0, "private_close_pipe_reader");
    expect(sdk::syscall(sys_pipe_close, pipe.write_token), 0, "private_close_pipe_writer");
    receipt("F22_PRIVATE_COPYOUT_DONE", sdk::pid(), sizeof(payload));
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace private_pager_fixture;
    expect(startup->argc, 8, "private_client_arguments");
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    const test_mode test = parse_mode(argv[1]);
    const bool first = sdk::equal(argv[2], "a");
    need(first || sdk::equal(argv[2], "b"), "private_client_role");
    const auto& path = routes[first ? 0 : 1];
    const u64 begin = path.begin;
    const u64 warm = begin + final_page * page_bytes;
    const bool observer = sdk::equal(argv[7], "probe");
    if (observer) expect(diagnostic(0xfff9), 0, "private_enable_cow_counter");

    ipc_channel control{};
    const u64 endpoint = connect_peer(path, control, parse(argv[3]), parse(argv[4]));
    const u64 anchor = begin + 8 * page_bytes;
    expect(sdk::vm_reserve(anchor, page_bytes, page_bytes, true), static_cast<i64>(anchor), "private_reserve_table_anchor");
    expect(sdk::vm_change(vm_operation::commit, anchor, page_bytes, vm_protection::read_write), 0, "private_commit_table_anchor");
    const auto before = sample();
    const i64 result = test == test_mode::readonly
        ? sdk::vm_map_pager_shared(begin, mapping_bytes, endpoint, cookie, long_timeout)
        : sdk::vm_map_pager_private(begin, mapping_bytes, endpoint, cookie, long_timeout);
    expect(result, static_cast<i64>(begin), "private_map_requested_mode");
    check_usage(before, true, 0);
    file::client files;
    need(files.init(), "private_client_files");
    receipt(path.mapped, sdk::pid(), 0);

    need(receive(control) == 1, "private_begin_warm_phase");
    content bytes = content::original;
    pipe_handles pipe{};
    const bool cold_writer = first && (test == test_mode::cold || test == test_mode::cold_copy);
    if (cold_writer) {
        // The first access to this page is a store, with no preceding load.
        const i64 previous = observer ? diagnostic(0xfff8) : 0;
        *reinterpret_cast<volatile u8*>(warm + first_changed) = first_value;
        if (observer) expect(diagnostic(0xfff8), previous + (test == test_mode::cold ? 1 : 0), "private_cold_cow_count");
        bytes = content::cpu_a;
        receipt("F22_PRIVATE_COLD_STORED", sdk::pid(), first_changed);
    }
    if (first && crosses_pages(test)) pipe = warm_copyout_first(begin);
    if (!first && crosses_pages(test)) read_page(begin, 1);
    read_page(begin, final_page, bytes);
    const u64 pages = crosses_pages(test) ? 2 : 1;
    check_usage(before, true, pages);
    receipt(path.warm, sdk::pid(), pages);
    send(control, 2);

    need(receive(control) == 3, "private_begin_mutation_phase");
    if (first && test == test_mode::split) {
        const i64 previous = observer ? diagnostic(0xfff8) : 0;
        *reinterpret_cast<volatile u8*>(warm + first_changed) = first_value;
        if (observer) expect(diagnostic(0xfff8), previous + 1, "private_warm_cow_count");
        bytes = content::cpu_a;
        receipt("F22_PRIVATE_FIRST_SPLIT", sdk::pid(), first_changed);
    } else if (first && crosses_pages(test)) {
        do_copyout(begin, pipe, test == test_mode::pressure);
        bytes = content::pipe;
    }
    if (crosses_pages(test)) read_page(begin, 1, bytes);
    read_page(begin, final_page, bytes);
    check_usage(before, true, pages);
    receipt(first ? "F22_PRIVATE_MUTATION_A" : "F22_PRIVATE_MUTATION_B", sdk::pid(), pages);
    send(control, 4);
    need(receive(control) == 5, "private_finish_pair_controls");
    send(control, 6);

    wait_gate(files, argv[5], path.action_gate);
    if (test == test_mode::readonly && first) {
        read_page(begin, final_page);
        receipt("F22_PRIVATE_READONLY_WRITE", sdk::pid(), warm);
        *reinterpret_cast<volatile u8*>(warm) = 0;
        fail("private_op10_became_writable");
    }
    if (test == test_mode::split && !first) {
        read_page(begin, final_page);
        *reinterpret_cast<volatile u8*>(warm + second_changed) = second_value;
        read_page(begin, final_page, content::cpu_b);
        check_usage(before, true, 1);
        check_disk(files, argv[6]);
        receipt("F22_PRIVATE_OFFLINE_WARM_WRITE", sdk::pid(), second_changed);
        *reinterpret_cast<volatile u8*>(begin) = second_value;
        fail("private_offline_cold_store_resumed");
    }
    if (crosses_pages(test)) read_page(begin, 1, bytes);
    read_page(begin, final_page, bytes);
    check_usage(before, true, pages);
    if (first && test != test_mode::readonly) check_disk(files, argv[6]);
    expect(sdk::vm_unmap_pager(begin, mapping_bytes), 0, "private_unmap_whole_region");
    check_usage(before, false, 0);
    expect(sdk::vm_change(vm_operation::unmap, anchor, page_bytes), 0, "private_release_table_anchor");
    receipt(path.unmapped, sdk::pid(), 0);
    wait_gate(files, argv[5], 'z');
    return 0;
}
