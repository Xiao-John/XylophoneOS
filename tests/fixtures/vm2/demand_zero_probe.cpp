// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/file_client.hpp>
#include <xos/thread_core.hpp>
#include <xos/vm.hpp>

namespace {
using namespace xos;
namespace sdk = xos::sdk;

constexpr u64 base = vm_arena_begin;
constexpr u64 page = vm_page_size;
constexpr u64 sentinel = 0x7263505a2b196ed7ull;
constexpr u8 payload[]{19, 22, 37, 42, 58, 82, 95, 117, 129, 141, 150, 173, 199};

struct exec_marker { u64 magic; u32 version, size; };
[[gnu::section(".xos.exec"), gnu::used]]
const exec_marker exec_metadata{exec_image_abi_magic, 3, sizeof(exec_marker)};

[[noreturn]] void fail(const char* check, i64 value) {
    sdk::print("F22_DEMAND_FAIL ");
    sdk::print(check);
    sdk::print(" result=");
    sdk::signed_decimal(value);
    sdk::print("\n");
    sdk::exit(1);
}

void expect(i64 observed, i64 expected, const char* check) {
    if (observed != expected) fail(check, observed);
}

void need(bool good, const char* check) {
    if (!good) fail(check, 0);
}

thread_stats sample() {
    thread_stats stats{};
    expect(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&stats)), 0, "thread_stats");
    need(stats.header.version == thread_abi_version && stats.header.size == sizeof(stats), "thread_stats_layout");
    return stats;
}

void same_pages(const thread_stats& before, const char* check) {
    const auto after = sample();
    need(before.process_user_pages == after.process_user_pages && before.free_pages == after.free_pages, check);
}

process_budget_snapshot budget() {
    process_budget_snapshot info{};
    expect(sdk::query_process_budget(sdk::pid(), info), 0, "budget_query");
    need(info.pid == sdk::pid(), "budget_pid");
    return info;
}

volatile u8* bytes(u64 address) { return reinterpret_cast<volatile u8*>(address); }
volatile u64& word(u64 address) { return *reinterpret_cast<volatile u64*>(address); }

void reserve(u64 address, u64 count) {
    expect(sdk::vm_reserve(address, count * page, page, true), static_cast<i64>(address), "reserve");
}

i64 vm(vm_operation operation, u64 address, u64 count, vm_protection access = vm_protection::none) {
    return sdk::vm_change(operation, address, count * page, access);
}

void activate(u64 address, u64 count, vm_protection access = vm_protection::read_write) {
    expect(vm(vm_operation::demand_zero, address, count, access), 0, "demand_zero");
}

pipe_handles open_pipe() {
    pipe_handles pipe{};
    expect(sdk::syscall(sys_pipe_create, reinterpret_cast<u64>(&pipe)), 0, "pipe_create");
    return pipe;
}

void close_pipe(pipe_handles pipe) {
    expect(sdk::syscall(sys_pipe_close, pipe.read_token), 0, "pipe_close_read");
    expect(sdk::syscall(sys_pipe_close, pipe.write_token), 0, "pipe_close_write");
}

i64 pipe_read(pipe_handles pipe, u64 address, u64 size) {
    return sdk::syscall(sys_pipe_read, pipe.read_token, address, size);
}

i64 pipe_write(pipe_handles pipe, u64 address, u64 size) {
    return sdk::syscall(sys_pipe_write, pipe.write_token, address, size);
}

void write_payload(pipe_handles pipe) {
    expect(pipe_write(pipe, reinterpret_cast<u64>(payload), sizeof(payload)), sizeof(payload), "pipe_write_payload");
}

void check_payload(const volatile u8* output) {
    for (u32 i = 0; i < sizeof(payload); ++i) {
        if (output[i] != payload[i]) fail("pipe_payload", i);
    }
}

void read_payload(pipe_handles pipe) {
    u8 output[sizeof(payload)]{};
    expect(pipe_read(pipe, reinterpret_cast<u64>(output), sizeof(output)), sizeof(output), "pipe_read_payload");
    check_payload(output);
}

void basic() {
    const auto initial = sample();

    reserve(base, 2);
    activate(base, 2, vm_protection::read);
    expect(vm(vm_operation::commit, base, 2, vm_protection::read_write), vm_error_invalid, "commit_cannot_upgrade_absent_lazy_pages");
    same_pages(initial, "rejected_commit_keeps_both_pages_absent");
    need(word(base) == 0, "commit_parity_first_page_starts_zero");
    const auto one_resident = sample();
    expect(one_resident.process_user_pages, initial.process_user_pages + 1, "commit_parity_one_resident");
    expect(vm(vm_operation::commit, base, 2, vm_protection::read_write), vm_error_invalid, "commit_cannot_upgrade_mixed_lazy_pages");
    same_pages(one_resident, "rejected_commit_keeps_one_page_resident");
    expect(vm(vm_operation::commit, base, 2, vm_protection::read), 0, "commit_keeps_lazy_read_only_permission");
    expect(sample().process_user_pages, initial.process_user_pages + 2, "commit_counts_both_resident_pages");
    vm_capacity_info mapped{};
    expect(sdk::vm_capacity(mapped), 0, "commit_capacity");
    need(mapped.anonymous_committed_bytes == 2 * page &&
         word(base) == 0 && word(base + page) == 0, "commit_preserves_zero_contents_and_bytes");
    expect(vm(vm_operation::unmap, base, 2), 0, "commit_parity_unmap");
    same_pages(initial, "commit_parity_reclaims_data_and_tables");

    const auto pipe = open_pipe();
    // F23 charges the live pipe object to the kernel allocator. Compare
    // activation with that object present, then require full recovery on close.
    const auto pipe_open = sample();
    expect(pipe_open.process_user_pages, initial.process_user_pages, "pipe_not_user_memory");
    reserve(base, 9);
    expect(vm(vm_operation::demand_zero, base + 9 * page, 1, vm_protection::read), vm_error_unmapped, "activate_without_reservation");
    expect(vm(vm_operation::demand_zero, base, 1), vm_error_invalid, "activate_without_rights");
    expect(vm(vm_operation::demand_zero, base, 1, vm_protection::read_execute), vm_error_denied, "activate_executable");
    activate(base, 1, vm_protection::read);
    activate(base + page, 6);
    activate(base + 8 * page, 1);
    expect(vm(vm_operation::demand_zero, base, 1, vm_protection::read), vm_error_busy, "activate_already_lazy");
    same_pages(pipe_open, "activation_has_no_resident_pages");

    need(word(base) == 0, "read_only_first_access_zero");
    need(word(base + page) == 0, "read_write_first_access_zero");
    word(base + page) = sentinel;
    expect(sample().process_user_pages, initial.process_user_pages + 2, "cpu_charges_two_pages");
    sdk::print("F22_DEMAND_CPU_OK\n");

    constexpr u64 source = base + 3 * page - 5;
    u8 output[sizeof(payload)]{};
    const auto before_copyin = sample();
    expect(pipe_write(pipe, source, sizeof(output)), sizeof(output), "lazy_copyin_to_pipe");
    expect(pipe_read(pipe, reinterpret_cast<u64>(output), sizeof(output)), sizeof(output), "read_zero_pipe");
    for (const u8 value : output) expect(value, 0, "copyin_synthesizes_zero");
    same_pages(before_copyin, "lazy_copyin_allocates_no_pages");

    // Page 2 materializes on its first write. Page 3 stays absent.
    for (u32 i = 0; i < 5; ++i) bytes(source)[i] = payload[i];
    const auto mixed_copyin = sample();
    expect(mixed_copyin.process_user_pages, before_copyin.process_user_pages + 1, "first_write_charges_one_page");
    expect(pipe_write(pipe, source, sizeof(output)), sizeof(output), "mixed_copyin_to_pipe");
    expect(pipe_read(pipe, reinterpret_cast<u64>(output), sizeof(output)), sizeof(output), "read_mixed_pipe");
    for (u32 i = 0; i < sizeof(output); ++i) expect(output[i], i < 5 ? payload[i] : 0, "mixed_copyin_value");
    same_pages(mixed_copyin, "mixed_copyin_remains_nonresident");
    sdk::print("F22_DEMAND_COPYIN_OK\n");

    constexpr u64 destination = base + 5 * page - 5;
    write_payload(pipe);
    const auto before_copyout = sample();
    expect(pipe_read(pipe, destination, sizeof(payload)), sizeof(payload), "lazy_copyout_from_pipe");
    expect(sample().process_user_pages, before_copyout.process_user_pages + 2, "copyout_charges_both_pages");
    check_payload(bytes(destination));
    expect(*bytes(destination - 1), 0, "copyout_zero_before_range");
    expect(*bytes(destination + sizeof(payload)), 0, "copyout_zero_after_range");
    sdk::print("F22_DEMAND_COPYOUT_OK\n");

    constexpr u64 partial = base + 7 * page - 4;
    for (u32 i = 0; i < 4; ++i) bytes(partial)[i] = 0x65;
    expect(pipe_write(pipe, partial, sizeof(payload)), process_error_invalid, "copyin_rejects_reserved_tail");
    expect(pipe_read(pipe, reinterpret_cast<u64>(output), sizeof(output)), process_error_would_block, "invalid_copyin_leaves_pipe_empty");
    write_payload(pipe);
    const auto before_invalid = sample();
    expect(pipe_read(pipe, partial, sizeof(payload)), process_error_invalid, "copyout_rejects_reserved_tail");
    same_pages(before_invalid, "copyout_bad_tail_keeps_counters");
    for (u32 i = 0; i < 4; ++i) expect(bytes(partial)[i], 0x65, "copyout_bad_tail_keeps_prefix");
    read_payload(pipe);
    sdk::print("F22_DEMAND_BAD_TAIL_OK\n");

    const u64 hidden = base + page;
    expect(vm(vm_operation::protect, hidden, 3, vm_protection::read_execute), vm_error_denied, "protect_lazy_executable");
    expect(vm(vm_operation::protect, hidden, 3), 0, "protect_none");
    same_pages(before_invalid, "protect_none_keeps_resident_pages");
    expect(pipe_write(pipe, source, sizeof(payload)), process_error_invalid, "copyin_rejects_hidden_lazy_range");
    expect(vm(vm_operation::protect, hidden, 3, vm_protection::read_write), 0, "restore_protection");
    need(word(hidden) == sentinel, "protect_none_preserves_content");
    same_pages(before_invalid, "restore_preserves_residents_and_holes");
    expect(vm(vm_operation::decommit, hidden, 1), 0, "decommit");
    expect(sample().process_user_pages, before_invalid.process_user_pages - 1, "decommit_returns_page");
    activate(hidden, 1);
    need(word(hidden) == 0, "reactivation_starts_zero");
    expect(vm(vm_operation::unmap, base, 9), 0, "unmap_with_absent_and_resident_pages");
    reserve(base, 9);
    expect(vm(vm_operation::unmap, base, 9), 0, "unmap_allows_exact_address_reuse");
    close_pipe(pipe);
    same_pages(initial, "all_pages_and_tables_reclaimed");
    sdk::print("F22_DEMAND_LIFECYCLE_OK\n");
}

i64 now();
void commit_and_wait(i64 child) {
    if (child < 0) fail("fork_prepare", child);
    file::client files;
    need(files.init(), "fork_files_init");
    i64 cloned = static_cast<i64>(file::status::would_block);
    const i64 end = now() + 2'000'000'000;
    while (cloned == static_cast<i64>(file::status::would_block) && now() < end) {
        cloned = files.clone_session(static_cast<u64>(child));
        if (cloned == static_cast<i64>(file::status::would_block)) sdk::yield();
    }
    expect(cloned, 0, "fork_clone_files");
    expect(sdk::syscall(sys_process_fork_commit, static_cast<u64>(child)), 0, "fork_commit");
    process_status completion{};
    expect(sdk::wait(static_cast<u64>(child), completion), 0, "fork_wait");
    need(completion.outcome == process_outcome::exited && completion.code == 0, "fork_child_success");
}

// Xsh installs a root budget before launch. Exercise narrowing in a real
// child and require the inherited domain and the new domain to coexist.
void tree_budget() {
    const auto parent = budget();
    need(parent.domain_id && parent.owner_pid == sdk::pid(), "root_budget");
    const i64 child = sdk::syscall(sys_process_fork_prepare);
    if (child) {
        commit_and_wait(child);
        need(budget().domain_id == parent.domain_id, "root_preserved");
        sdk::print("F22_DEMAND_BUDGET_ROLLBACK_OK\n");
        return;
    }
    reserve(base, 2);
    activate(base, 2);
    const auto pipe = open_pipe();
    const auto inherited = budget();
    const auto owned = inherited.attributed;
    need(inherited.domain_id == parent.domain_id && inherited.owner_pid == parent.pid, "budget_inherited");
    const u64 limit = owned.pages + 1;
    expect(sdk::set_process_budget(sdk::pid(), {1, limit, 1, owned.ipc_objects, owned.names, owned.pipes}), 0, "budget_set");
    const auto before = sample();
    const auto capped = budget();
    need(capped.domain_id && capped.domain_id != parent.domain_id && capped.owner_pid == sdk::pid() &&
         capped.usage.pages == owned.pages && before.free_pages > 32, "budget_pressure_with_free_memory");
    process_budget_snapshot ancestor{};
    expect(sdk::query_process_budget(sdk::pid(), ancestor, parent.domain_id), 0, "budget_ancestor_query");
    need(ancestor.domain_id == parent.domain_id && ancestor.owner_pid == parent.pid, "budget_retains_root");

    constexpr u64 destination = base + page - 5;
    write_payload(pipe);
    expect(pipe_read(pipe, destination, sizeof(payload)), process_error_resources, "budget_rejects_two_page_copyout");
    same_pages(before, "budget_rollback_returns_pages_and_tables");
    need(budget().usage.pages == capped.usage.pages, "budget_rollback_returns_credit");
    read_payload(pipe);

    // Leave one page unmaterialized after the successful one-page retry.
    write_payload(pipe);
    expect(pipe_read(pipe, base + 127, sizeof(payload)), sizeof(payload), "one_page_copyout_reuses_credit");
    check_payload(bytes(base + 127));
    expect(*bytes(base + 126), 0, "one_page_retry_zero_prefix");
    need(budget().usage.pages == limit, "retry_charges_one_credit");
    expect(vm(vm_operation::unmap, base, 2), 0, "unmap_budgeted_range");
    need(budget().usage.pages == owned.pages, "unmap_returns_budget_credit");
    close_pipe(pipe);
    sdk::exit(0);
}

i64 now() {
    const auto result = sdk::syscall(sys_clock_monotonic);
    if (result <= 0) fail("clock", result);
    return result;
}

extern "C" [[noreturn]] void demand_wait_worker(u32* target) {
    const i64 result = thread::wait(target, 0);
    const i64 begun = sdk::syscall(sys_thread_begin_exit);
    (void)sdk::syscall(sys_thread_exit, static_cast<u64>(begun < 0 ? begun : result));
    __builtin_trap();
}

extern "C" void demand_wait_enter();
#if defined(__aarch64__)
__asm__(".text\n.globl demand_wait_enter\ndemand_wait_enter:\n"
        "mov x29, xzr\nbl demand_wait_worker\nbrk #1\n");
#else
__asm__(".text\n.globl demand_wait_enter\ndemand_wait_enter:\n"
        "cld\nxor %ebp,%ebp\nand $-16,%rsp\ncall demand_wait_worker\nud2\n");
#endif

void pinned_wait_word() {
    expect(thread::enable(), 0, "wait_thread_profile");
    const auto initial = sample();
    reserve(base, 1);
    activate(base, 1);
    auto* target = reinterpret_cast<u32*>(base);
    expect(thread::wake(target), 0, "untouched_word_has_no_waiter");
    same_pages(initial, "wake_does_not_materialize");
    expect(thread::wait(target, 1, static_cast<u64>(now() + 1'000'000'000)),
           thread_value_changed, "compare_untouched_zero");
    same_pages(initial, "changed_value_does_not_materialize");

    thread_prepare_request prepare{{thread_abi_version, sizeof(prepare), 0}, thread_stack_min, 16, 0};
    thread_reservation worker{};
    expect(sdk::syscall(sys_thread_prepare, reinterpret_cast<u64>(&prepare), reinterpret_cast<u64>(&worker)),
           0, "wait_worker_prepare");
    const auto before_wait = sample();
    thread_start_request start{{thread_abi_version, sizeof(start), 0}, worker.tid,
        reinterpret_cast<u64>(&demand_wait_enter), base, worker.stack_top, worker.tls_begin};
    expect(sdk::syscall(sys_thread_start, reinterpret_cast<u64>(&start)), 0, "wait_worker_start");

    // A ready worker does not prove pinning. Wait for the kernel's blocked
    // thread count before testing the page from the same process.
    const i64 deadline = now() + 2'000'000'000;
    auto blocked = sample();
    while (!blocked.waiting && now() < deadline) {
        sdk::yield();
        blocked = sample();
    }
    expect(blocked.waiting, 1, "worker_blocked_in_wait_word");
    expect(blocked.process_user_pages, before_wait.process_user_pages + 1, "wait_materializes_before_blocking");
    expect(vm(vm_operation::decommit, base, 1), vm_error_busy, "wait_pin_blocks_decommit");
    expect(vm(vm_operation::protect, base, 1, vm_protection::read), vm_error_busy, "wait_pin_blocks_write_revoke");
    expect(thread::wake(target), 1, "wake_exact_waiter");
    u64 result = ~u64{0};
    expect(thread::join(worker.tid, result), 0, "wait_worker_join");
    need(result == 0, "wait_worker_returned_wake");
    expect(vm(vm_operation::decommit, base, 1), 0, "wake_releases_page_pin");
    expect(vm(vm_operation::unmap, base, 1), 0, "unmap_wait_word");
    same_pages(initial, "wait_word_reclaims_data_and_worker_pages");
    sdk::print("F22_DEMAND_WAIT_WORD_OK\n");
}

void fork_isolation() {
    reserve(base, 2);
    activate(base, 2);
    word(base) = sentinel;
    const auto before = sample();
    const i64 child = sdk::syscall(sys_process_fork_prepare);
    if (!child) {
        expect(sample().process_user_pages, before.process_user_pages, "fork_does_not_materialize_lazy_page");
        need(word(base) == sentinel && word(base + page) == 0, "child_inherits_resident_and_lazy_pages");
        word(base) = 0x321;
        word(base + page) = 0xabcdef;
        expect(sample().process_user_pages, before.process_user_pages + 1, "child_lazy_fault_charges_own_page");
        sdk::exit(0);
    }
    commit_and_wait(child);
    expect(sample().process_user_pages, before.process_user_pages, "child_fault_leaves_parent_nonresident");
    need(word(base) == sentinel && word(base + page) == 0, "fork_private_writes_stay_isolated");
    expect(vm(vm_operation::unmap, base, 2), 0, "fork_unmap");
    sdk::print("F22_DEMAND_FORK_OK\n");
}

[[noreturn]] void write_readonly() {
    reserve(base, 1);
    activate(base, 1, vm_protection::read);
    sdk::print("F22_DEMAND_FAULT_READ_ONLY\n");
    *bytes(base) = 1;
    fail("write_read_only_did_not_fault", 0);
}

[[noreturn]] void execute_nx() {
    reserve(base, 1);
    activate(base, 1);
    // A return instruction detects accidental execute permission.
#if defined(__aarch64__)
    *reinterpret_cast<volatile u32*>(base) = 0xd65f03c0;
#else
    *bytes(base) = 0xc3;
#endif
    sdk::print("F22_DEMAND_FAULT_NX\n");
    reinterpret_cast<void (*)()>(base)();
    fail("execute_nx_did_not_fault", 0);
}

[[noreturn]] void read_decommitted() {
    reserve(base, 1);
    activate(base, 1);
    word(base) = sentinel;
    expect(vm(vm_operation::decommit, base, 1), 0, "fault_case_decommit");
    sdk::print("F22_DEMAND_FAULT_DECOMMIT\n");
    fail("read_decommit_did_not_fault", *bytes(base));
}
}

extern "C" int xos_user_main(const xos::startup_info* startup) {
    expect(startup->argc, 2, "arguments");
    const auto argv = reinterpret_cast<const char* const*>(startup->argv);
    const char* mode = argv[1];
    if (sdk::equal(mode, "basic")) basic();
    else if (sdk::equal(mode, "budget")) tree_budget();
    else if (sdk::equal(mode, "wait_word")) pinned_wait_word();
    else if (sdk::equal(mode, "fork")) fork_isolation();
    else if (sdk::equal(mode, "fault_read_only")) write_readonly();
    else if (sdk::equal(mode, "fault_nx")) execute_nx();
    else if (sdk::equal(mode, "fault_decommit")) read_decommitted();
    else fail("mode", 0);
    return 0;
}
