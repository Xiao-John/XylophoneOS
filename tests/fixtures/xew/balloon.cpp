// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/device.hpp>
#include <xos/vm.hpp>

extern "C" int xos_user_main(const xos::startup_info*) {
    using namespace xos;
    device_output out{};
    if (device::invoke(device_operation::memory_claim, 0, nullptr, 0, &out) != device_denied ||
        device::invoke(device_operation::lend_extent, 1, nullptr, 0, &out) != device_denied ||
        device::invoke(device_operation::return_extent, 1, nullptr, 0) != device_denied) return 1;
    constexpr u64 base = vm_arena_begin, size = 512 * vm_page_size;
    if (sdk::vm_reserve(base, size, vm_page_size, true) != base ||
        sdk::vm_change(vm_operation::commit, base, size, vm_protection::read_write)) return 2;
    auto* words = reinterpret_cast<volatile u64*>(base);
    for (u64 i = 0; i < size / 8; ++i) {
        if (words[i]) return 3;
        words[i] = i + 1;
    }
    for (u64 i = 0; i < size / 8; ++i) if (words[i] != i + 1) return 4;
    if (sdk::vm_change(vm_operation::unmap, base, size)) return 5;
    sdk::print("memory pass\n");
    return 0;
}
