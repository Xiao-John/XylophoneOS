// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/thread_abi.hpp>
#include <xos/vm.hpp>

namespace {
using namespace xos;
namespace sdk = xos::sdk;

constexpr u64 base = vm_arena_begin;
constexpr u64 page = vm_page_size;
constexpr u64 sentinel = 0x4af0249713cb58e1ull;
constexpr u64 ns_per_ms = 1'000'000;

[[noreturn]] void fail(const char* check, i64 value) {
    sdk::print("F21_VM_FAIL ");
    sdk::print(check);
    sdk::print(" result=");
    sdk::signed_decimal(value);
    sdk::print("\n");
    sdk::exit(1);
}

void expect(i64 observed, i64 expected, const char* check) {
    if (observed != expected) fail(check, observed);
}

thread_stats sample() {
    thread_stats stats{};
    expect(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&stats)), 0, "thread_stats");
    expect(stats.header.version, thread_abi_version, "thread_stats_version");
    expect(stats.header.size, sizeof(stats), "thread_stats_size");
    return stats;
}

process_budget_snapshot budget() {
    process_budget_snapshot result{};
    expect(sdk::query_process_budget(sdk::pid(), result), 0, "budget_query");
    expect(result.pid, sdk::pid(), "budget_pid");
    return result;
}

void add_text(char*& output, const char* text) {
    while (*text) *output++ = *text++;
}

void add_number(char*& output, u64 number) {
    char reversed[20];
    u32 size = 0;
    do {
        reversed[size++] = static_cast<char>('0' + number % 10);
        number /= 10;
    } while (number);
    while (size) *output++ = reversed[--size];
}

void report(const char* stage, const thread_stats& stats, u64 domain = 0) {
    char line[128];
    char* end = line;
    add_text(end, "F21_VM ");
    add_text(end, stage);
    add_text(end, " pid=");
    add_number(end, sdk::pid());
    add_text(end, " free=");
    add_number(end, stats.free_pages);
    add_text(end, " owned=");
    add_number(end, stats.process_user_pages);
    add_text(end, " domain=");
    add_number(end, domain);
    add_text(end, "\n");
    *end = 0;
    sdk::print(line);
}

void sleep_ms(u64 millis) {
    const i64 now = sdk::syscall(sys_clock_monotonic);
    if (now <= 0) fail("clock", now);
    expect(sdk::syscall(sys_sleep_until, static_cast<u64>(now) + millis * ns_per_ms), 0, "sleep");
}

volatile u64& word(u64 address) {
    return *reinterpret_cast<volatile u64*>(address);
}

void reserve(u64 address, u64 pages) {
    expect(sdk::vm_reserve(address, pages * page, page, true), address, "reserve");
}

i64 commit(u64 address, u64 pages) {
    return sdk::vm_change(vm_operation::commit, address, pages * page, vm_protection::read_write);
}

void unmap(u64 address, u64 pages) {
    expect(sdk::vm_change(vm_operation::unmap, address, pages * page), 0, "unmap");
}

u64 heap_break() {
    const i64 value = sdk::syscall(sys_heap_break);
    if (value < 0) fail("heap_break", value);
    return static_cast<u64>(value);
}

void set_heap(u64 end) {
    expect(sdk::syscall(sys_heap_break, end), end, "set_heap");
}

void fill_heap(u32 target) {
    // A fixed batch keeps each successful heap operation bounded. Reduce the
    // batch near exhaustion to account for an additional page-table page.
    constexpr u32 max_batch = 256;
    u64 end = heap_break();
    for (u32 step = 0; step < 512; ++step) {
        const u32 free = sample().free_pages;
        if (free <= target) return;
        const u32 available = free - target;
        u32 batch = available < max_batch ? available : max_batch;
        for (;;) {
            const u64 requested = end + u64{batch} * page;
            const i64 result = sdk::syscall(sys_heap_break, requested);
            if (result == static_cast<i64>(requested)) {
                end = requested;
                break;
            }
            expect(result, process_error_resources, "heap_failure");
            expect(heap_break(), end, "heap_rollback");
            if (batch == 1) {
                // At a leaf-table boundary, a prestarted peer with an existing
                // heap table can take the last page without allocating a table.
                if (!target && free == 1) {
                    for (u32 wait = 0; wait < 20; ++wait) {
                        sleep_ms(20);
                        if (!sample().free_pages) return;
                    }
                }
                fail("heap_pressure_target", free);
            }
            batch /= 2;
        }
    }
    fail("heap_pressure_bound", sample().free_pages);
}

void expect_same_pages(const thread_stats& before, const thread_stats& after) {
    expect(after.free_pages, before.free_pages, "rollback_physical_pages");
    expect(after.process_user_pages, before.process_user_pages, "rollback_owned_pages");
}

void tree_budget_case() {
    reserve(base, 4);
    expect(commit(base, 1), 0, "budget_sentinel_commit");
    word(base) = sentinel;
    const auto initial = budget();
    expect(initial.domain_id, 0, "budget_initial_domain");
    const u64 cap = initial.attributed.pages + 2;
    expect(sdk::set_process_budget(sdk::pid(), {1, cap, 1, 0, 0, 0}), 0, "budget_set");
    const auto before = sample();
    const auto constrained = budget();
    expect(constrained.domain_id > 0, true, "budget_domain");
    expect(constrained.usage.pages, initial.attributed.pages, "budget_usage_before");
    report("budget_before", before, constrained.domain_id);

    expect(commit(base + page, 3), vm_error_resources, "budget_denied");
    const auto after = sample();
    expect_same_pages(before, after);
    expect(word(base) == sentinel, true, "budget_rollback_sentinel");
    expect(budget().usage.pages, constrained.usage.pages, "budget_rollback_credit");
    report("budget_rollback", after, constrained.domain_id);

    expect(commit(base + page, 2), 0, "budget_retry");
    expect(budget().usage.pages, cap, "budget_retry_charge");
    expect(word(base + page), 0, "budget_retry_zero");
    const auto recovered = sample();
    expect(recovered.process_user_pages, before.process_user_pages + 2, "budget_retry_owned");
    report("budget_recovered", recovered, constrained.domain_id);
    unmap(base, 4);
    expect(budget().usage.pages + 1, constrained.usage.pages, "budget_cleanup_credit");
}

void physical_case() {
    constexpr u64 commit_pages = 4095;
    constexpr u32 free_target = 512;
    constexpr u64 length = 1 + commit_pages;
    expect(budget().domain_id, 0, "physical_no_tree_domain");
    const auto initial = sample();
    expect(initial.free_pages > commit_pages, true, "physical_profile_usable");
    const u64 heap = heap_break();
    reserve(base, length);
    expect(commit(base, 1), 0, "physical_sentinel_commit");
    word(base) = sentinel;
    fill_heap(free_target);
    const auto before = sample();
    expect(before.free_pages > free_target / 2 && before.free_pages <= free_target, true, "physical_pressure");
    report("physical_before", before);
    // Keep the pressure in place while the independent process takes a sample.
    sleep_ms(80);

    expect(commit(base + page, commit_pages), vm_error_resources, "physical_denied");
    const auto after = sample();
    expect_same_pages(before, after);
    expect(word(base) == sentinel, true, "physical_rollback_sentinel");
    report("physical_rollback", after);

    set_heap(heap);
    expect(commit(base + page, commit_pages), 0, "physical_retry");
    expect(word(base) == sentinel, true, "physical_retry_sentinel");
    const u64 last = base + commit_pages * page;
    expect(word(base + page), 0, "physical_retry_first_zero");
    expect(word(last), 0, "physical_retry_last_zero");
    word(last) = sentinel;
    const auto recovered = sample();
    expect(recovered.process_user_pages, initial.process_user_pages + length, "physical_retry_owned");
    report("physical_recovered", recovered);
    unmap(base, length);
    expect_same_pages(initial, sample());
}

void release_case(vm_operation operation) {
    constexpr u64 release_pages = 64;
    const u64 heap = heap_break();
    const auto initial = sample();
    reserve(base, 1 + release_pages);
    expect(commit(base, 1 + release_pages), 0, "release_seed");
    word(base) = sentinel;
    word(base + page) = sentinel;
    fill_heap(0);
    const auto full = sample();
    expect(full.free_pages, 0, "release_zero_free");
    report("release_full", full);
    // Let the separately loaded witness observe the pressure while this
    // address space and its anonymous mapping are both still live.
    sleep_ms(80);
    expect(sample().free_pages, 0, "release_still_full");
    expect(sdk::vm_change(operation, base + page, release_pages * page), 0, "release_at_zero");
    const auto released = sample();
    expect(released.free_pages, release_pages, "release_physical_return");
    expect(released.process_user_pages + release_pages, full.process_user_pages, "release_owned_return");
    expect(word(base) == sentinel, true, "release_sentinel");
    report("release_recovered", released);

    set_heap(heap);
    if (operation == vm_operation::unmap) reserve(base + page, release_pages);
    expect(commit(base + page, release_pages), 0, "release_recommit");
    expect(word(base + page), 0, "release_recommit_zero");
    unmap(base, 1 + release_pages);
    expect(sample().process_user_pages, initial.process_user_pages, "release_final_owned");
}

[[noreturn]] void witness(bool last_page) {
    const u64 spare = heap_break() + 2 * page;
    if (last_page) set_heap(spare - page);
    sleep_ms(80);
    report("peer_ready", sample());
    bool pressure_reported = false;
    for (u32 poll = 0; poll < 6000; ++poll) {
        const auto stats = sample();
        if (last_page && !pressure_reported && stats.free_pages <= 1) {
            if (stats.free_pages == 1) {
                const i64 result = sdk::syscall(sys_heap_break, spare);
                if (result != process_error_resources) expect(result, spare, "peer_last_page");
            }
            const auto after = sample();
            if (!after.free_pages) {
                report("peer_zero", after);
                pressure_reported = true;
            }
        }
        if (!last_page && !pressure_reported && stats.free_pages && stats.free_pages <= 512) {
            report("peer_pressure", stats);
            pressure_reported = true;
        }
        sleep_ms(20);
    }
    fail("peer_deadline", 0);
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    using namespace xos;
    namespace sdk = xos::sdk;
    expect(startup->argc, 2, "arguments");
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    const char* mode = argv[1];
    if (sdk::equal(mode, "budget")) tree_budget_case();
    else if (sdk::equal(mode, "physical")) physical_case();
    else if (sdk::equal(mode, "decommit")) release_case(vm_operation::decommit);
    else if (sdk::equal(mode, "unmap")) release_case(vm_operation::unmap);
    else if (sdk::equal(mode, "peer")) witness(false);
    else if (sdk::equal(mode, "release_peer")) witness(true);
    else fail("mode", 0);
    report("pass", sample());
    return 0;
}
