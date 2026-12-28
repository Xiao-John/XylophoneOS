// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/thread_core.hpp>
#include <xos/vm.hpp>

namespace {
using namespace xos;
constexpr u32 count = 8;
u64 ids[count], pid;
u32 ready, go;
thread_local volatile u64 local = 17;
bool fault;

u64 worker(void* argument) {
    auto* id = static_cast<u64*>(argument);
    if (sdk::pid() != pid || thread::self() != *id || local != 17) return 1;
    local = *id;
    __atomic_fetch_add(&ready, 1u, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&go, __ATOMIC_ACQUIRE)) thread::wait(&go, 0);
    if (fault && id == ids) __builtin_trap();
    u64 value = 1;
    for (u64 i = 0; i < 200'000'000; ++i) {
        value ^= value << 13;
        value ^= value >> 7;
        value ^= value << 17;
    }
    return local == *id ? value : 0;
}

bool change_pages() {
    constexpr u64 base = vm_arena_begin, bytes = 128 * vm_page_size;
    using op = vm_operation;
    using prot = vm_protection;
    if (sdk::vm_reserve(base, bytes, vm_page_size, true) != base ||
        sdk::vm_change(op::commit, base, bytes, prot::read_write)) return false;
    auto* data = reinterpret_cast<volatile u64*>(base);
    data[0] = 123;
    return !sdk::vm_change(op::protect, base, bytes, prot::read) && data[0] == 123 &&
        !sdk::vm_change(op::unmap, base, bytes);
}
}

extern "C" int xos_user_main(const xos::startup_info* start) {
    using namespace xos;
    const char* mode = start->argc > 1 ? reinterpret_cast<const char* const*>(start->argv)[1] : "";
    fault = sdk::equal(mode, "fault");
    pid = sdk::pid();
    if (thread::configure_extended(16)) return 1;
    for (auto& id : ids)
        if (thread::create(id, worker, &id, thread_stack_min)) return 2;
    const u64 deadline = thread::clock() + 3'000'000'000;
    for (;;) {
        thread_stats stats{};
        if (sdk::syscall(sys_thread_stats, reinterpret_cast<u64>(&stats))) return 8;
        if (stats.waiting == count && __atomic_load_n(&ready, __ATOMIC_ACQUIRE) == count) break;
        if (thread::clock() >= deadline) return 3;
        sdk::yield();
    }
    process_cpu_time before{}, after{};
    if (sdk::cpu_time(before)) return 4;
    const u64 begin = thread::clock();
    __atomic_store_n(&go, 1u, __ATOMIC_RELEASE);
    if (thread::wake(&go, count) != count || thread::wake(&go, count) != 0) return 9;
    if (sdk::equal(mode, "exit")) return 37;
    if (sdk::equal(mode, "stress"))
        for (u32 i = 0; i < 12; ++i) if (!change_pages()) return 5;
    for (auto id : ids) {
        u64 value = 0;
        if (thread::join(id, value) || value != 14273687594642628126ull) return 6;
    }
    const u64 end = thread::clock();
    if (sdk::cpu_time(after) || local != 17) return 7;
    sdk::print("XEW_THREADS ");
    sdk::decimal(pid);
    sdk::print(" 8 ");
    sdk::decimal(after.user_ns - before.user_ns);
    sdk::print(" ");
    sdk::decimal(end - begin);
    sdk::print("\n");
    return 0;
}
