// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/file_page_cache.hpp>
#include "../vm2/file_pager_fixture.hpp"

namespace {
using namespace pager_fixture;
namespace cache = xos::file_page_cache;

constexpr u64 spacing = 16 * page_bytes;
constexpr u64 lease_bytes = 2 * page_bytes + 73;
constexpr u8 first_mask = 0x53;
constexpr u8 second_mask = 0xd7;

u8 nibble(char value) {
    if (value >= '0' && value <= '9') return static_cast<u8>(value - '0');
    if (value >= 'a' && value <= 'f') return static_cast<u8>(value - 'a' + 10);
    fail("helper_sha256");
}

execution::image_receipt image(const char* sha256, const char* size) {
    const u64 bytes = parse(size);
    need(sdk::length(sha256) == 64 && bytes <= 0xffffffffu, "helper_receipt");
    execution::image_receipt result{};
    for (u32 i = 0; i < 32; ++i) {
        result.digest[i] = static_cast<u8>((nibble(sha256[2 * i]) << 4) | nibble(sha256[2 * i + 1]));
    }
    result.size = static_cast<u32>(bytes);
    return result;
}

u32 open(file::client& files, const char* path, u32 flags = file::read_only) {
    u32 handle = 0, size = 0, version = 0;
    expect(files.open(path, flags, handle, size, version), 0, "open_source");
    need(handle != 0, "valid_source_handle");
    return handle;
}

struct usage {
    u64 owned, fragments, reserved, committed;
};

usage take_usage() {
    vm_capacity_info capacity{};
    thread_stats threads{};
    expect(sdk::vm_capacity(capacity), 0, "vm_capacity");
    expect(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&threads)), 0, "thread_stats");
    return {threads.process_user_pages, capacity.other_used, capacity.other_reserved_bytes,
            capacity.other_committed_bytes};
}

void check_usage(usage baseline, u64 ranges, u64 reserved_pages, u64 resident_pages, const char* check) {
    const auto current = take_usage();
    need(current.owned == baseline.owned + resident_pages && current.fragments == baseline.fragments + ranges &&
         current.reserved == baseline.reserved + reserved_pages * page_bytes &&
         current.committed == baseline.committed + resident_pages * page_bytes, check);
}

void check_stats(cache::mapping& mappings, const char* stage, cache::stats expected) {
    cache::stats observed{};
    expect(mappings.sample(observed, now() + long_timeout), 0, "read_provider_stats");
    const u64 values[]{observed.hits, observed.misses, observed.fills, observed.evictions, observed.resident_pages};
    char line[160];
    char* end = line;
    for (const char* cursor = "F22_CACHE_STATS "; *cursor; ++cursor) *end++ = *cursor;
    while (*stage) *end++ = *stage++;
    for (const u64 value : values) { *end++ = ' '; number(end, value); }
    *end++ = '\n';
    *end = 0;
    sdk::print(line);
    need(observed.hits == expected.hits && observed.misses == expected.misses && observed.fills == expected.fills &&
         observed.evictions == expected.evictions && observed.resident_pages == expected.resident_pages,
         "exact_cache_counters");
}

void check_page(const cache::range& range, u64 page, u8 mask) {
    const auto* data = reinterpret_cast<const volatile u8*>(range.address + page * page_bytes);
    for (u64 i = 0; i < page_bytes; ++i) {
        const u64 offset = page * page_bytes + i;
        const u8 wanted = offset < range.bytes ? static_cast<u8>(expected_byte(range.file_offset + offset) ^ mask) : 0;
        if (data[i] != wanted) fail("wrong_page_byte", static_cast<i64>(range.file_offset + offset));
    }
}

void start(cache::mapping& mappings, file::client& files, const execution::image_receipt& helper,
           const cache::range* ranges, u32 count, u64 reserved_pages, usage baseline) {
    expect(mappings.start(files, helper, ranges, count, now() + long_timeout), 0, "start_pinned_provider");
    for (u32 i = 0; i < count; ++i) need(mappings.address(i) == ranges[i].address, "exact_address");
    check_usage(baseline, count, reserved_pages, 0, "zero_initial_residency");
    check_stats(mappings, "mapped", {});
    need(mappings.provider_pid() != 0 && mappings.provider_pid() != sdk::pid(), "independent_provider");
}

int keys(file::client& files, const execution::image_receipt& helper, const char* const* argv) {
    const u32 first = open(files, argv[4]);
    const u32 second = open(files, argv[5]);
    const cache::range ranges[]{
        {address, page_bytes, lease_bytes, first},
        {address + spacing, page_bytes, lease_bytes, first},
        {address + 2 * spacing, page_bytes, 37, first},
        {address + 3 * spacing, page_bytes, lease_bytes, second},
    };
    const usage before = take_usage();
    cache::mapping mappings;
    const u64 occupied = ranges[1].address;
    expect(sdk::vm_reserve(occupied, 3 * page_bytes, page_bytes, true), static_cast<i64>(occupied),
           "reserve_second_region_for_rollback");
    expect(mappings.start(files, helper, ranges, 2, now() + long_timeout), vm_error_collision,
           "second_range_conflict");
    need(mappings.address(0) == 0 && mappings.address(1) == 0 && mappings.provider_pid() == 0,
         "second_range_failure_retracts_first");
    check_usage(before, 0, 0, 0, "failed_start_releases_all_other_vmas");
    expect(sdk::vm_change(vm_operation::unmap, occupied, 3 * page_bytes), 0, "remove_rollback_reservation");
    receipt("F22_CACHE_ROLLBACK", sdk::pid(), 1);
    start(mappings, files, helper, ranges, 4, 10, before);
    expect(files.close(first), 0, "close_original_first_source");
    expect(files.close(second), 0, "close_original_second_source");
    receipt("F22_CACHE_MAPPED", mappings.provider_pid(), 4);
    gate(files, argv[6]);

    u32 handle{}, size{}, version{};
    expect(files.stat(argv[4], size, version), 0, "replacement_visible");
    need(size == 16, "replacement_size");
    expect(files.open(argv[8], file::write_only | file::open_truncate, handle, size, version),
           static_cast<i64>(file::status::busy), "original_stays_immutable");
    check_page(ranges[0], 0, first_mask);
    check_usage(before, 4, 10, 1, "resident_first_page");
    check_stats(mappings, "first", {0, 1, 1, 0, 1});
    check_page(ranges[1], 0, first_mask);
    check_usage(before, 4, 10, 2, "shared_cache_private_leafs");
    check_stats(mappings, "shared_key", {1, 1, 1, 0, 1});
    check_page(ranges[2], 0, first_mask);
    check_stats(mappings, "short_slice", {1, 2, 2, 0, 2});
    check_page(ranges[3], 0, second_mask);
    check_stats(mappings, "second_inode", {1, 3, 3, 0, 3});
    check_page(ranges[0], 2, first_mask);
    check_usage(before, 4, 10, 5, "resident_real_eof_tail");
    check_stats(mappings, "eof_tail", {1, 4, 4, 0, 4});

    expect(mappings.unmap(0), 0, "drop_one_region");
    expect(sdk::vm_reserve(address, 3 * page_bytes, page_bytes, true), static_cast<i64>(address), "reuse_address");
    expect(sdk::vm_change(vm_operation::unmap, address, 3 * page_bytes), 0, "release_test_reservation");
    check_page(ranges[1], 0, first_mask);
    check_usage(before, 3, 7, 3, "other_regions_survive_unmap");
    check_stats(mappings, "after_unmap", {1, 4, 4, 0, 4});
    expect(mappings.unmap(3), 0, "release_independent_lease");
    receipt("F22_CACHE_RETIRED", mappings.provider_pid(), 2);
    gate(files, argv[7]);
    check_usage(before, 2, 4, 2, "remaining_lease_keeps_both_aliases");
    check_stats(mappings, "after_lease_retire", {1, 4, 4, 0, 3});
    expect(mappings.close(), 0, "close_remaining_lease");
    check_usage(before, 0, 0, 0, "all_region_vm_resources_reclaimed");
    handle = open(files, argv[8], file::write_only | file::open_truncate);
    expect(files.close(handle), 0, "truncate_after_final_pin_close");
    receipt("F22_CACHE_DONE", sdk::pid(), 4);
    return 0;
}

int fifo(file::client& files, const execution::image_receipt& helper, const char* const* argv) {
    const u32 handle = open(files, argv[4]);
    constexpr u64 range_pages = cache::max_pages + 1;
    static_assert(range_pages < spacing / page_bytes);
    const cache::range ranges[]{
        {address, page_bytes, range_pages * page_bytes, handle},
        {address + spacing, page_bytes, range_pages * page_bytes, handle},
    };
    const usage before = take_usage();
    cache::mapping mappings;
    start(mappings, files, helper, ranges, 2, 2 * range_pages, before);
    expect(files.close(handle), 0, "close_original_fifo_source");
    receipt("F22_CACHE_MAPPED", mappings.provider_pid(), 2);
    gate(files, argv[6]);

    for (u64 i = 0; i < range_pages; ++i) check_page(ranges[0], i, first_mask);
    check_usage(before, 2, 2 * range_pages, range_pages, "independent_consumer_residency");
    check_stats(mappings, "overflow", {0, range_pages, range_pages, 1, cache::max_pages});
    check_page(ranges[1], range_pages - 1, first_mask);
    check_stats(mappings, "latest_hit", {1, range_pages, range_pages, 1, cache::max_pages});
    check_page(ranges[1], 0, first_mask);
    check_page(ranges[0], 0, first_mask);
    check_usage(before, 2, 2 * range_pages, range_pages + 2, "evicted_cache_bytes_do_not_revoke_private_pages");
    check_stats(mappings, "evicted_refill", {1, range_pages + 1, range_pages + 1, 2, cache::max_pages});
    expect(mappings.close(), 0, "close_fifo");
    check_usage(before, 0, 0, 0, "fifo_vm_resources_reclaimed");
    receipt("F22_CACHE_DONE", sdk::pid(), 2);
    return 0;
}

int lost_provider(file::client& files, const execution::image_receipt& helper, const char* const* argv) {
    const u32 handle = open(files, argv[4]);
    const cache::range range{address, page_bytes, lease_bytes, handle};
    const usage before = take_usage();
    cache::mapping mappings;
    start(mappings, files, helper, &range, 1, 3, before);
    expect(files.close(handle), 0, "close_original_lost_source");
    receipt("F22_CACHE_MAPPED", mappings.provider_pid(), 1);
    gate(files, argv[6]);

    check_page(range, 0, first_mask);
    check_stats(mappings, "warm", {0, 1, 1, 0, 1});
    check_usage(before, 1, 3, 1, "warm_single_page");
    receipt("F22_CACHE_WARM", sdk::pid(), 1);
    gate(files, argv[7]);
    check_page(range, 0, first_mask);
    check_usage(before, 1, 3, 1, "warm_page_remains_after_provider_exit");
    receipt("F22_CACHE_SURVIVED", sdk::pid(), 1);
    (void)*reinterpret_cast<const volatile u8*>(address + page_bytes);
    fail("cold_page_executed_after_helper_kill");
}

int rejected(file::client& files, execution::image_receipt helper, const char* const* argv, bool bad_identity) {
    const u32 handle = open(files, argv[4]);
    const cache::range range{address, page_bytes, lease_bytes, handle};
    const usage before = take_usage();
    cache::mapping mappings;
    if (bad_identity) helper.digest[0] ^= 1;
    expect(mappings.start(files, helper, &range, 1, now() + long_timeout), process_error_denied,
           bad_identity ? "wrong_helper_digest" : "no_child_construction_authority");
    need(mappings.address(0) == 0 && mappings.provider_pid() == 0, "no_partial_start_state");
    expect(files.close(handle), 0, "close_rejected_source");
    check_usage(before, 0, 0, 0, "rejected_session_keeps_vm_state");
    receipt("F22_CACHE_REJECTED", sdk::pid(), bad_identity ? 1 : 2);
    return 0;
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace pager_fixture;
    expect(startup->argc, 9, "probe_arguments");
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    const auto helper = image(argv[2], argv[3]);
    file::client files;
    need(files.init(), "client_files");
    if (sdk::equal(argv[1], "keys")) return keys(files, helper, argv);
    if (sdk::equal(argv[1], "fifo")) return fifo(files, helper, argv);
    if (sdk::equal(argv[1], "lost_provider")) return lost_provider(files, helper, argv);
    if (sdk::equal(argv[1], "wrong_helper")) return rejected(files, helper, argv, true);
    if (sdk::equal(argv[1], "no_create")) return rejected(files, helper, argv, false);
    fail("probe_mode");
}
