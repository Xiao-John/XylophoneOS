// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Built outside the system tree against a copied SDK. No kernel test ABI.
#include <xos/device.hpp>
#include <xos/execution_domain_abi.hpp>
#include <xos/file_client.hpp>
#include <xos/thread_core.hpp>
#include <xos/vm.hpp>

namespace {
using namespace xos;
alignas(64) thread_local volatile u64 local_value = 0x1122334455667788ull;
thread_local volatile u64 local_zero[555];
volatile u64 constructor_value;
u32 word;
u64 worker_tid;
file::client files;

struct lifetime {
    lifetime() { constructor_value = 42; }
    ~lifetime() { sdk::print("ARM_SDK_FINI\n"); }
} instance;

[[noreturn]] void fail(const char* step, i64 status) {
    sdk::print("ARM_SDK_FAIL ");
    sdk::print(step);
    sdk::print(" status=");
    sdk::signed_decimal(status);
    sdk::print("\n");
    sdk::exit(1);
}
void expect(i64 status, i64 wanted, const char* step) {
    if (status != wanted) fail(step, status);
}
void require(bool valid, const char* step) { if (!valid) fail(step, 0); }
bool tls_initialized() {
    return !(reinterpret_cast<u64>(&local_value) & 63) && local_value == 0x1122334455667788ull &&
           !local_zero[0] && !local_zero[554];
}

u64 worker(void* address) {
    if (address != &word || !worker_tid || thread::self() != worker_tid || !tls_initialized()) return 1;
    local_value = 22;
    local_zero[554] = 44;
    const i64 waited = thread::wait(&word, 0, thread::clock() + 2'000'000'000ull);
    if (waited || __atomic_load_n(&word, __ATOMIC_ACQUIRE) != 1) return 2;
    if (local_value != 22 || local_zero[554] != 44) return 3;
    return 0xfedcba9876543210ull;
}

void check_threads() {
    require(tls_initialized(), "main_tls");
    local_value = 11;
    local_zero[554] = 33;
    expect(thread::configure_extended(8), 0, "thread_profile");
    expect(thread::create(worker_tid, worker, &word, thread_stack_min), 0, "create");
    const u64 deadline = thread::clock() + 1'000'000'000;
    for (;;) {
        thread_stats stats{};
        expect(sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&stats)), 0, "stats");
        if (stats.waiting == 1) break;
        if (thread::clock() >= deadline) fail("worker_not_waiting", stats.waiting);
        sdk::yield();
    }
    u64 value = 0;
    __atomic_store_n(&word, 1u, __ATOMIC_RELEASE);
    expect(thread::wake(&word), 1, "wake");
    expect(thread::join_until(worker_tid, value, thread::clock() + 1'000'000'000), 0, "join");
    require(value == 0xfedcba9876543210ull, "worker_result");
    require(local_value == 11 && local_zero[554] == 33, "main_tls_isolated");
    expect(thread::wait(&word, 1, thread::clock() + 2 * thread_tick_ns), thread_error_timeout, "timeout");
    process_cpu_time time{};
    expect(sdk::cpu_time(time), 0, "cpu_time");
    require(time.resolution_ns && time.user_ns && time.system_ns, "cpu_counters");
    sdk::print("ARM_THREADS_PASS tls=isolated wait=woken timeout=expired join=64bit\n");
}

void check_time() {
    const i64 first = sdk::syscall(sys_clock_realtime);
    require(first >= 0, "utc_epoch");
    expect(sdk::syscall(sys_clock_realtime, 1), process_error_invalid, "utc_argument");
    const u64 start = thread::clock();
    expect(sdk::syscall(sys_sleep_until, start + 2 * thread_tick_ns), 0, "sleep");
    const i64 now = sdk::syscall(sys_clock_realtime);
    require(now >= first && static_cast<u64>(now - first) >= 2 * thread_tick_ns &&
            thread::clock() >= start + 2 * thread_tick_ns, "clock_progress");
    sdk::print("ARM_CLOCK_PASS realtime_ns=");
    sdk::decimal(static_cast<u64>(first));
    sdk::print("\n");
}

void check_vm() {
    constexpr u64 base = vm_arena_begin, page = vm_page_size;
    auto* code = reinterpret_cast<volatile u32*>(base);
    auto* data = reinterpret_cast<volatile u64*>(base + page);
    using op = vm_operation;
    using prot = vm_protection;
    vm_capacity_info before{}, after{};
    expect(sdk::vm_capacity(before), 0, "capacity");
    expect(sdk::vm_reserve(base, 3 * page, page, true), base, "reserve");
    expect(sdk::vm_reserve(base, page, page, true), vm_error_collision, "collision");
    expect(sdk::vm_change(op::commit, base, page, prot::read_write), 0, "commit");
    require(!code[0], "zero");
    code[0] = 0x52800540; // mov w0, #42
    code[1] = 0xd65f03c0; // ret
    expect(sdk::vm_change(op::protect, base, page, static_cast<prot>(7)), vm_error_denied, "wx");
    expect(sdk::vm_change(op::protect, base, page, prot::read_execute), 0, "rx");
    require(reinterpret_cast<int (*)()>(base)() == 42, "execute");
    expect(sdk::vm_change(op::protect, base, page, prot::read_write), 0, "rw");
    code[0] = 0x52800560; // mov w0, #43
    expect(sdk::vm_change(op::protect, base, page, prot::read_execute), 0, "rx_again");
    require(reinterpret_cast<int (*)()>(base)() == 43, "icache");
    expect(sdk::vm_change(op::demand_zero, base + page, 2 * page, prot::read_write), 0, "demand");
    require(data[0] == 0, "lazy_zero");
    data[0] = 123;
    data[page / 8] = 456;
    expect(sdk::vm_change(op::protect, base + page, page), 0, "hide");
    expect(sdk::vm_change(op::protect, base + page, page, prot::read_write), 0, "show");
    require(data[0] == 123 && data[page / 8] == 456, "restore");
    expect(sdk::vm_change(op::decommit, base + page, page), 0, "decommit");
    expect(sdk::vm_change(op::commit, base + page, page, prot::read_write), 0, "recommit");
    require(data[0] == 0 && data[page / 8] == 456, "zero_recommit");
    expect(sdk::vm_change(op::unmap, base, 3 * page), 0, "unmap");
    expect(sdk::vm_capacity(after), 0, "capacity_after");
    require(before.anonymous_reserved_bytes == after.anonymous_reserved_bytes &&
            before.anonymous_committed_bytes == after.anonymous_committed_bytes, "vm_reclaim");
    sdk::print("ARM_VM_PASS wx=denied rx=42,43 demand=zero reclaim=stable\n");
}
}

extern "C" int xos_user_main(const xos::startup_info* start) {
    using namespace xos;
    require(start && start->magic == startup_magic && start->argc == 2, "startup");
    const auto* mode = reinterpret_cast<const char* const*>(start->argv)[1];
    if (sdk::equal(mode, "bad_svc")) {
        sdk::print("ARM_SVC_NEGATIVE\n");
        asm volatile("mov x8, #6\n svc #1" ::: "x0", "x8", "memory", "cc");
        fail("unexpected_svc_return", 0);
    }
    require(sdk::equal(mode, "virt") || sdk::equal(mode, "apple_vz"), "arguments");
    expect(sdk::syscall(sys_execution_domain), static_cast<i64>(execution_domain::result::unsupported),
           "foreign_execution_domain");
    require(constructor_value == 42 && sdk::target_elf_machine() == 183, "crt");
    device_output output{};
    expect(device::bootstrap_claim(output), device_denied, "bootstrap_grant");
    require(!output.address && !output.token, "empty_grant");
    expect(sdk::syscall(sys_block_info, reinterpret_cast<u64>(&worker_tid)), block_error_denied, "block");
    sdk::print("ARM_DEVICE_PASS bootstrap=denied block=denied\n");
    check_time();
    check_vm();
    check_threads();
    require(files.init(), "files_init");
    const char contents[] = "hello from native AArch64\n";
    expect(files.replace("/arm/proof.txt", contents, sizeof(contents) - 1), 0, "replace");
    expect(files.sync(), 0, "sync");
    sdk::print("ARM_SDK_PASS files=sync\n");
    return 0;
}
