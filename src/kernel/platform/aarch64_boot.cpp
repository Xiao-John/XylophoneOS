// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#include <xos/format.hpp>
#include <xos/memory.hpp>
#include <xos/task.hpp>
#include <xos/pci.hpp>
#include "../arch/aarch64/bootstrap.hpp"

namespace xos {
const u8* boot_payload;
u64 boot_payload_size;
}

namespace xos::platform {
namespace {
[[noreturn]] void fail(const char* reason) {
    format::text("[boot] result=failed reason=");
    format::text(reason);
    format::text("\r\n");
    arch::halt();
}
}
[[noreturn]] void continue_boot(const boot_info& info, const memory_region* regions) {
    if (!arch::bootstrap_verified(info)) fail("arm_bootstrap");
    format::text("[arm] el=1 mmu=on wx=verified regions=");
    format::decimal(info.region_count);
    format::text(" identity=off\r\n");
    if (!arch::protection_probes()) fail("arm_protection");
    if (!arch::map_boot_ram(info, regions)) fail("arm_ram_map");
    memory_init(info, regions);
    const auto stats = memory_status();
    if (!stats.free_pages) fail("arm_allocator");
    format::text("[mem] event=initialized pages=");
    format::decimal(stats.total_pages);
    format::text(" free_pages=");
    format::decimal(stats.free_pages);
    format::text(" high=");
    format::hex(stats.high_address);
    format::text("\r\n");
    u64 physical = 0;
    if (allocate_user_page(&physical) != memory_result::none ||
        *static_cast<volatile u64*>(physical_pointer(physical)) != 0 ||
        retain_user_page(physical) != memory_result::none || user_page_references(physical) != 2 ||
        release_user_page(physical) != memory_result::none ||
        release_user_page(physical) != memory_result::none ||
        release_user_page(physical) != memory_result::invalid ||
        memory_status().free_pages != stats.free_pages) fail("arm_page_lifetime");
    if (!memory_self_check()) fail("arm_vm");
    if (!pci::initialize_resources(info, regions)) fail("platform_pci");
    if (!tasks_init()) fail("tasks_init");
    interrupts_init();
    format::text("[boot] result=ready stage=E04\r\n");
    tasks_start();
}
}
