// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/vm.hpp>
#include <xos/thread_core.hpp>
extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    constexpr u64 base = vm_arena_begin, size = 160ull << 20, step = 32 * vm_page_size;
    if (sdk::vm_reserve(base, size, vm_page_size, true) != base) return 1;
    for (u64 i = 0; i < size; i += step) {
        if (sdk::vm_change(vm_operation::commit, base + i, step, vm_protection::read_write)) return 2;
        auto* page = reinterpret_cast<volatile u64*>(base + i);
        for (u64 j = 0; j < step / 8; j += 512) page[j] = base + i + j;
    }
    sdk::print("touch done\n");
    thread::sleep_until(thread::clock() + 3'000'000'000);
    return 0;
}
